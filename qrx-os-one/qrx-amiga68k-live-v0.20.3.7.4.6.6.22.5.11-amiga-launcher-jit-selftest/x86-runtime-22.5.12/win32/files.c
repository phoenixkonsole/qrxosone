/* QRX OS One 22.5.12 - qrx-win32: files for Windows programs.
 *
 * Drive model: C: (and D:, reported as a CD-ROM drive for CD checks) is the
 * directory of the program; the current directory starts there.  Windows paths
 * ("C:\GTA\data\x.dat", "\data\x.dat", "data\x.dat", forward slashes too) are
 * mapped below that root, and every path component is looked up without regard
 * to case, as on Windows (Linux host file systems are case-sensitive).
 *
 * kernel32: CreateFile/ReadFile/WriteFile/SetFilePointer/GetFileSize/
 * FindFirstFile/directories/drives; msvcrt: FILE streams (fopen...), low-level
 * _open/_read/..., _findfirst, _stat, _getcwd.  Console handles and the _iob
 * streams keep their existing meaning (stdout/stderr). */
#define _DEFAULT_SOURCE
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdio.h>
#include <ctype.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/time.h>
#include "qrxwin.h"
#if !defined(__AROS__) && !defined(__m68k64__)
#include <fcntl.h>
#include <sys/file.h>
#define QW_FILE_LOCKS 1
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/select.h>
#include <sys/ioctl.h>
#define QRX_UPIPE 1               /* host: back Win32 named pipes with AF_UNIX sockets */
#endif

#define FN(name) static uint32_t name(qwin *w, uint32_t *a)
#define C (&w->cpu)
#define RD32(x) x86_rd32(C, (x))
#define WR32(x, v) x86_wr32(C, (x), (v))
#define UNUSED (void)w; (void)a

#define QF_MAX 512
#define QF_HBASE 0x00006000u                  /* kernel32 file / find handles */
enum { QF_FREE, QF_FILE, QF_FIND, QF_PIPE };
typedef struct qfile {
    int type;
    FILE *f;
    int text, eof;                            /* msvcrt stream state */
    uint32_t gfile;                           /* guest FILE * (fopen) */
    int fd;                                   /* msvcrt low-level descriptor (_open), -1 if none;
                                                 QF_PIPE: the socket fd (listen fd on a server) */
    int fd2;                                  /* QF_PIPE server: the accepted connection, -1 until connected */
    int pserver;                              /* QF_PIPE: 1 if this end created (and owns) the socket path */
    /* FindFirstFile */
    DIR *d;
    char dir[1024], pat[256];
    int wide;
    char host[1100];                          /* CreateFile: its host path (rename, delete on close) */
    int del_on_close;
} qfile;
static qfile g_f[QF_MAX];
static char g_root[1024];                     /* host directory of drive C: */
static char g_cwd[512];                       /* current directory relative to the root ("" = root) */
static int g_init;

/* A program a setup installed (the registry's App Paths name it, e.g. C:\Program Files\Final
 * Reality\FR.exe) and whose folder here ends the same way: drive C: is the folder that setup ran
 * in, so the program sees its Windows path, current directory and data where it was installed.
 * Programs build paths as folder + "\" + name; with the folder as the root that gave
 * "C:\\NAME", which Final Reality's archive reader cannot find. */
static void adopt_install(qwin *w)
{
    char key[400], val[600], dirpart[600], base[256];
    const char *sl = strrchr(w->exe_path, '/'), *b;
    char *last;
    size_t i, rl, dl;
    if (!sl) sl = strrchr(w->exe_path, ':');
    snprintf(base, sizeof(base), "%s", sl ? sl + 1 : w->exe_path);
    for (i = 0; base[i]; i++) base[i] = (char)tolower((unsigned char)base[i]);
    snprintf(key, sizeof(key), "hklm\\software\\microsoft\\windows\\currentversion\\app paths\\%s", base);
    if (!qw_reg_get_str(key, "", val, sizeof(val))) return;
    if (!(isalpha((unsigned char)val[0]) && val[1] == ':' && val[2] == '\\')) return;
    last = strrchr(val, '\\');
    b = last + 1;
    if (strlen(b) != strlen(base)) return;
    for (i = 0; b[i]; i++) if (tolower((unsigned char)b[i]) != base[i]) return;
    dl = (size_t)(last - (val + 3));
    if (!dl || dl >= sizeof(dirpart)) return;                  /* installed in the root: nothing to do */
    memcpy(dirpart, val + 3, dl); dirpart[dl] = 0;
    for (i = 0; i < dl; i++) if (dirpart[i] == '\\') dirpart[i] = '/';
    rl = strlen(g_root);
    if (rl <= dl + 1) return;
    for (i = 0; i < dl; i++) if (tolower((unsigned char)g_root[rl - dl + i]) != tolower((unsigned char)dirpart[i])) return;
    if (g_root[rl - dl - 1] != '/' && g_root[rl - dl - 1] != ':') return;
    g_root[rl - dl - (g_root[rl - dl - 1] == '/' ? 1 : 0)] = 0;
    snprintf(g_cwd, sizeof(g_cwd), "%s", dirpart);
    snprintf(w->exe_win, sizeof(w->exe_win), "%s", val);
    if (w->verbose) qw_log(w, "installed program: %s, drive C: is %s", val, g_root);
}

/* A program below a folder that only exists on drive C: (users\<name>, Program Files,
 * ProgramData) was installed there: drive C: is the folder above it. QRX_WIN_DRIVE_C names the
 * drive's folder outright. */
static void adopt_layout(qwin *w)
{
    static const char *tops[] = { "/users/", "/program files/", "/program files (x86)/", "/programdata/", NULL };
    const char *env = getenv("QRX_WIN_DRIVE_C");
    char low[sizeof(g_root)], *best = NULL;
    size_t i, rl = strlen(g_root), dl;
    int k;
    if (env && *env) {
#if !defined(__AROS__) && !defined(__m68k64__)
        /* both absolute: the program is usually started as "./game.exe" from its own folder */
        static char envabs[4096];
        char rootabs[4096];
        if (realpath(env, envabs)) env = envabs;
        if (realpath(g_root, rootabs) && strlen(rootabs) < sizeof(g_root)) { snprintf(g_root, sizeof(g_root), "%s", rootabs); rl = strlen(g_root); }
#endif
        dl = strlen(env);
        while (dl > 1 && env[dl - 1] == '/') dl--;
        if (dl < rl && !strncmp(g_root, env, dl) && g_root[dl] == '/') {
            snprintf(g_cwd, sizeof(g_cwd), "%s", g_root + dl + 1);     /* the program is below the drive: its folder is the cwd */
            g_root[dl] = 0;
        } else {
            /* drive C: is this folder outright; the program (a setup run from elsewhere) is not below it */
            const char *base = strrchr(w->exe_path, '/'); base = base ? base + 1 : w->exe_path;
            char fixed[sizeof(g_root)];
            snprintf(fixed, sizeof fixed, "%.*s", (int)dl, env);
            snprintf(g_root, sizeof(g_root), "%s", fixed); g_cwd[0] = 0;
            snprintf(w->exe_win, sizeof(w->exe_win), "C:\\%s", base);   /* it appears at the drive's top */
        }
    } else {
        if (rl + 3 > sizeof(low)) return;
        low[0] = '/';                                   /* "/" + root + "/": a relative root matches at its start too */
        for (i = 0; i <= rl; i++) low[i + 1] = (char)tolower((unsigned char)g_root[i]);
        strcat(low, "/");
        for (k = 0; tops[k]; k++) { char *p = strstr(low, tops[k]); if (p && (!best || p < best)) best = p; }
        if (!best) return;
        /* low[i + 1] is g_root[i]: the slash before the folder is g_root[dl - 1] */
        dl = (size_t)(best - low);
        if (g_root[0] == '/' && dl <= 1) return;        /* /users/...: the host's own root, not a drive */
        snprintf(g_cwd, sizeof(g_cwd), "%s", g_root + dl);
        if (dl == 0) strcpy(g_root, "."); else g_root[dl - 1] = 0;
    }
    {   char win[600];
        const char *sl = strrchr(w->exe_path, '/');
        snprintf(win, sizeof(win), "C:\\%s\\%s", g_cwd, sl ? sl + 1 : w->exe_path);
        for (i = 0; win[i]; i++) if (win[i] == '/') win[i] = '\\';
        snprintf(w->exe_win, sizeof(w->exe_win), "%s", win);
    }
    if (w->verbose) qw_log(w, "program below a drive-C: folder: %s, drive C: is %s", w->exe_win, g_root);
}

/* A running program and its DLLs are in use, as under Windows: they hold a shared lock for the
   life of the process, and deleting, renaming or opening them for writing fails while any
   process holds it. InstallShield's _ISDEL.EXE otherwise removed the setup engine and its
   _WUTL951.DLL while the engine still ran (3DMark2000 crashed on its last page). */
void qw_file_hold(const char *host)
{
#ifdef QW_FILE_LOCKS
    int fd = open(host, O_RDONLY | O_CLOEXEC);   /* not inherited: a child (NSIS Un.exe) deletes it */
    if (fd >= 0 && flock(fd, LOCK_SH | LOCK_NB) != 0) close(fd);   /* the descriptor stays open */
#else
    (void)host;
#endif
}
int qw_file_in_use(const char *host)
{
#ifdef QW_FILE_LOCKS
    int fd = open(host, O_RDONLY), busy;
    if (fd < 0) return 0;
    busy = flock(fd, LOCK_EX | LOCK_NB) != 0;
    close(fd);                                                     /* also drops the test lock */
    return busy;
#else
    (void)host;
    return 0;
#endif
}

/* Drive C: is this host folder and the program runs from cwd below it (a starter that unpacks
   the real program elsewhere sets this before the program is loaded). */
void qw_fs_force_root(const char *root, const char *cwd)
{
#if !defined(__AROS__) && !defined(__m68k64__)
    {   /* absolute, so that the programs it starts (other processes) find the same drive */
        char abs[4096];
        if (realpath(root, abs)) root = abs;
        snprintf(g_root, sizeof(g_root), "%s", root);
    }
#else
    snprintf(g_root, sizeof(g_root), "%s", root);
#endif
    snprintf(g_cwd, sizeof(g_cwd), "%s", cwd);
    g_init = 1;
}
static void init_root(qwin *w)
{
    const char *sl;
    if (g_init) return;
    g_init = 1;
    sl = strrchr(w->exe_path, '/');
    if (!sl) sl = strrchr(w->exe_path, ':');
    if (sl) {
        size_t L = (size_t)(sl - w->exe_path) + (*sl == ':' ? 1 : 0);
        if (L >= sizeof(g_root)) L = sizeof(g_root) - 1;
        memcpy(g_root, w->exe_path, L); g_root[L] = 0;
    } else if (!getcwd(g_root, sizeof(g_root))) g_root[0] = 0;
    if (!w->exe_win[0]) adopt_install(w);
    if (!w->exe_win[0]) adopt_layout(w);
    if (!w->exe_host[0]) {            /* remember where the image really is, before the program can chdir */
#if !defined(__AROS__) && !defined(__m68k64__)
        char abs[4096];               /* realpath needs PATH_MAX */
        if (realpath(w->exe_path, abs) && strlen(abs) < sizeof(w->exe_host)) snprintf(w->exe_host, sizeof(w->exe_host), "%s", abs);
        else snprintf(w->exe_host, sizeof(w->exe_host), "%s", w->exe_path);
#else
        snprintf(w->exe_host, sizeof(w->exe_host), "%s", w->exe_path);
#endif
    }
}

/* two Windows paths equal, ignoring case and \\ vs / */
static int same_win_path(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        char x = *a == '/' ? '\\' : (char)tolower((unsigned char)*a);
        char y = *b == '/' ? '\\' : (char)tolower((unsigned char)*b);
        if (x != y) return 0;
    }
    return *a == *b;
}

static int ieq(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    return *a == *b;
}

/* Levels above the program's folder that the last path climbed: games often keep their data
 * in ..\\data, and the program's folder is the root of the Windows paths here. */
static int g_above;

/* Windows path -> path relative to the root ("a/b/c"), with . and .. resolved */
static void win_rel(const char *in, char *out, size_t max)
{
    char tmp[1024], *comp[64];
    int n = 0, i;
    size_t k = 0;
    const char *p = in;
    g_above = 0;
    /* Strip a Win32 extended-length / device prefix "\\?\" or "\\.\" before
       normalizing (NSIS and others open files as \\?\C:\dir\file). Without this
       the leading "\\?\" survived as a literal "?" path component and the file
       was never found (Machinarium demo: black window). "\\?\UNC\server\share"
       collapses to "\\server\share" (keep one separator so the share name
       becomes the first path component). */
    if ((p[0] == '\\' || p[0] == '/') && (p[1] == '\\' || p[1] == '/') &&
        (p[2] == '?' || p[2] == '.') && (p[3] == '\\' || p[3] == '/')) {
        p += 4;
        if (!strncasecmp(p, "UNC", 3) && (p[3] == '\\' || p[3] == '/')) p += 3; /* -> \server\share */
    }
    if (isalpha((unsigned char)p[0]) && p[1] == ':') p += 2;                     /* drive letter */
    if (p[0] == '\\' || p[0] == '/') snprintf(tmp, sizeof(tmp), "%s", p + 1);
    else snprintf(tmp, sizeof(tmp), "%s%s%s", g_cwd, g_cwd[0] ? "/" : "", p);
    for (i = 0; tmp[i]; i++) if (tmp[i] == '\\') tmp[i] = '/';
    {
        char *s = tmp, *t;
        while (s && *s) {
            t = strchr(s, '/');
            if (t) *t = 0;
            if (!*s || !strcmp(s, ".")) {}
            else if (!strcmp(s, "..")) { if (n) n--; else g_above++; }
            else if (n < 64) comp[n++] = s;
            s = t ? t + 1 : NULL;
        }
    }
    out[0] = 0;
    for (i = 0; i < n; i++) {
        size_t L = strlen(comp[i]);
        if (k + L + 2 >= max) break;
        if (i) out[k++] = '/';
        memcpy(out + k, comp[i], L); k += L; out[k] = 0;
    }
}

/* host path for a root-relative path; each component matched case-insensitively.
 * Components that do not exist are kept as written (for files being created). */
/* does dir/rest exist, each component of rest in any case? */
static int ci_exists(const char *dir, const char *rest)
{
    char part[256], next[1200];
    const char *t = strchr(rest, '/');
    size_t L = t ? (size_t)(t - rest) : strlen(rest);
    struct stat st;
    DIR *d;
    struct dirent *e;
    int ok = 0;
    if (!L) return 1;
    if (L >= sizeof(part)) return 0;
    memcpy(part, rest, L); part[L] = 0;
    rest += L;
    while (*rest == '/') rest++;
    snprintf(next, sizeof(next), "%s%s%s", dir, dir[0] && dir[strlen(dir) - 1] != ':' ? "/" : "", part);
    if (stat(next, &st) == 0) return *rest ? ci_exists(next, rest) : 1;
    if (!(d = opendir(dir))) return 0;
    while (!ok && (e = readdir(d))) {
        if (!ieq(e->d_name, part)) continue;
        snprintf(next, sizeof(next), "%s%s%s", dir, dir[0] && dir[strlen(dir) - 1] != ':' ? "/" : "", e->d_name);
        ok = *rest ? ci_exists(next, rest) : 1;
    }
    closedir(d);
    return ok;
}
static void host_path(const char *rel, char *out, size_t max)
{
    char cur[1200], part[256];
    const char *s = rel;
#ifdef __AROS__
    /* AROS: the current directory is "" ("./x" is not a path there, and "." no directory name) */
    snprintf(cur, sizeof(cur), "%s", g_root[0] && strcmp(g_root, ".") ? g_root : "");
#else
    snprintf(cur, sizeof(cur), "%s", g_root[0] ? g_root : ".");
#endif
    {
        int up;
        for (up = 0; up < g_above; up++) {
            char *b = strrchr(cur, '/');
            if (b) *b = 0;
            else if ((b = strchr(cur, ':')) != NULL) b[1] = 0;
        }
    }
    while (*s) {
        const char *t = strchr(s, '/');
        size_t L = t ? (size_t)(t - s) : strlen(s);
        size_t cl = strlen(cur);
        struct stat st;
        if (L >= sizeof(part)) L = sizeof(part) - 1;
        memcpy(part, s, L); part[L] = 0;
        snprintf(cur + cl, sizeof(cur) - cl, "%s%s", (cl && cur[cl - 1] != '/' && cur[cl - 1] != ':') ? "/" : "", part);
        if (stat(cur, &st) != 0) {                   /* try a case-insensitive match */
            DIR *d;
            struct dirent *e;
            cur[cl] = 0;
#ifdef __AROS__
            d = opendir(cur);
#else
            d = opendir(cl ? cur : ".");
#endif
            if (d) {
                /* Several spellings of one folder (an archive unpacked on a host that tells case
                   apart: NFS II has "FEData" and "Fedata"): take the one the rest is under. */
                char first[256] = "";
                const char *rest = s + L;
                while (*rest == '/') rest++;
                while ((e = readdir(d))) {
                    if (!ieq(e->d_name, part)) continue;
                    if (!first[0]) snprintf(first, sizeof(first), "%s", e->d_name);
                    if (!*rest) break;
                    {
                        char probe[1200];
#ifdef __AROS__
                        snprintf(probe, sizeof(probe), "%s%s%s", cur, (cl && cur[cl - 1] != '/' && cur[cl - 1] != ':') ? "/" : "", e->d_name);
#else
                        snprintf(probe, sizeof(probe), "%s/%s", cl ? cur : ".", e->d_name);
#endif
                        if (ci_exists(probe, rest)) { snprintf(first, sizeof(first), "%s", e->d_name); break; }
                    }
                }
                if (first[0]) snprintf(part, sizeof(part), "%s", first);
                closedir(d);
            }
            snprintf(cur + cl, sizeof(cur) - cl, "%s%s", (cl && cur[cl - 1] != '/' && cur[cl - 1] != ':') ? "/" : "", part);
        }
        s += L;
        while (*s == '/') s++;
    }
    snprintf(out, max, "%s", cur);
}

static void map_path(qwin *w, const char *win, char *host, size_t max)
{
    char rel[1024];
    init_root(w);
    /* The running image re-opened by its own module path (an installer reads the archive appended
       to itself): when drive C: is a fixed folder the image does not live under, that path maps
       into the empty C: tree. Send it to the real host file. */
    if (w->exe_win[0] && w->exe_host[0] && same_win_path(win, w->exe_win)) { snprintf(host, max, "%s", w->exe_host); return; }
    win_rel(win, rel, sizeof(rel));
#ifdef __AROS__
    /* C:\ is the program's folder, but C:\WINDOWS is one place for all of them: what an
       installer puts there has to reach the game it installed. */
    if (!g_above && !strncasecmp(rel, "windows", 7) && (rel[7] == 0 || rel[7] == '/') &&
        ((isalpha((unsigned char)win[0]) && win[1] == ':') || win[0] == '\\' || win[0] == '/')) {
        char keep[sizeof(g_root)];
        static int made;
        if (!made) { made = 1; mkdir("SYS:WINDOWS", 0777); mkdir("SYS:WINDOWS/SYSTEM", 0777); }
        memcpy(keep, g_root, sizeof(keep));
        strcpy(g_root, "SYS:");
        host_path(rel, host, max);
        memcpy(g_root, keep, sizeof(keep));
        return;
    }
#else
    /* Host builds: C:\WINDOWS lies below the program's folder. It exists on every Windows, and
       installers (InstallShield 3 puts uninst.exe there) fail when it is missing. */
    if (!g_above && !strncasecmp(rel, "windows", 7) && (rel[7] == 0 || rel[7] == '/')) {
        static int made;
        if (!made) {
            char d[1200];
            made = 1;
            host_path("WINDOWS", d, sizeof(d)); mkdir(d, 0777);
            host_path("WINDOWS/SYSTEM", d, sizeof(d)); mkdir(d, 0777);
        }
    }
#endif
    /* C:\\Program Files exists on every Windows too: Spoon Installer tests for administrator
       rights by creating a file in it (Uberpong) */
    if (!g_above && !strncasecmp(rel, "program files/", 14)) {
        static int made_pf;
        if (!made_pf) { char d[1200]; made_pf = 1; host_path("Program Files", d, sizeof(d)); mkdir(d, 0777); }
    }
    /* An installer running elsewhere stored C:\\GAMES\\X, and C:\\ here is GAMES\\X itself:
       drop what the program's own folder already says. */
    if (!g_above && ((isalpha((unsigned char)win[0]) && win[1] == ':') || win[0] == '\\')) {
        size_t rl = strlen(g_root), k;
        for (k = strlen(rel); k > 0; k--) {
            if (rel[k] != 0 && rel[k] != '/') continue;
            if (k < rl && (g_root[rl - k - 1] == '/' || g_root[rl - k - 1] == ':') && !strncasecmp(g_root + rl - k, rel, k)) {
                memmove(rel, rel + k + (rel[k] == '/'), strlen(rel + k + (rel[k] == '/')) + 1);
                break;
            }
        }
    }
    host_path(rel, host, max);
}

/* For CreateProcess: a child sees the same drive C: as the program that started it. */
void qw_fs_map(qwin *w, const char *win, char *host, size_t max) { map_path(w, win, host, max); }
void qw_fs_rel(qwin *w, const char *win, char *rel, size_t max) { init_root(w); win_rel(win, rel, max); }
void qw_fs_state(qwin *w, char *root, size_t rmax, char *cwd, size_t cmax)
{
    init_root(w);
    snprintf(root, rmax, "%s", g_root);
    snprintf(cwd, cmax, "%s", g_cwd);
}
void qw_fs_inherit(const char *root, const char *cwd)
{
    snprintf(g_root, sizeof(g_root), "%s", root);
    snprintf(g_cwd, sizeof(g_cwd), "%s", cwd);
    g_init = 1;
}

void qw_map_path_host(qwin *w, const char *win, char *host, size_t max) { map_path(w, win, host, max); }

/* Read an MS-SHLLINK (.lnk) file from the host: its target (as a Windows path), arguments and working
 * folder. StringData comes after the 76-byte header and the optional ID list and LinkInfo, in the order
 * Name, RelativePath (the target here), WorkingDir, Arguments, IconLocation; each a 2-byte length then
 * the characters, ANSI or (flag 0x80) UTF-16. Returns 1 on success. */
int qw_lnk_read(const char *host, char *target, char *args, char *workdir, size_t sz)
{
    FILE *f = fopen(host, "rb");
    unsigned char hdr[76];
    unsigned int flags;
    int k;
    const int bit[5] = { 0x04, 0x08, 0x10, 0x20, 0x40 };
    char *dst[5];
    if (target) target[0] = 0; if (args) args[0] = 0; if (workdir) workdir[0] = 0;
    if (!f) return 0;
    if (fread(hdr, 1, 76, f) != 76 || hdr[0] != 0x4C) { fclose(f); return 0; }
    flags = (unsigned)hdr[20] | ((unsigned)hdr[21] << 8) | ((unsigned)hdr[22] << 16) | ((unsigned)hdr[23] << 24);
    if (flags & 1u) { unsigned char n2[2]; unsigned n; if (fread(n2, 1, 2, f) != 2) { fclose(f); return 0; } n = n2[0] | (n2[1] << 8); fseek(f, (long)n, SEEK_CUR); }   /* LinkTargetIDList */
    if (flags & 2u) { unsigned char n4[4]; unsigned n; if (fread(n4, 1, 4, f) != 4) { fclose(f); return 0; } n = n4[0] | (n4[1] << 8) | (n4[2] << 16) | ((unsigned)n4[3] << 24); if (n >= 4) fseek(f, (long)n - 4, SEEK_CUR); }   /* LinkInfo */
    dst[0] = NULL; dst[1] = target; dst[2] = workdir; dst[3] = args; dst[4] = NULL;
    for (k = 0; k < 5; k++) if (flags & (unsigned)bit[k]) {
        unsigned char n2[2]; unsigned n, i; size_t L = 0; char *out = dst[k];
        if (fread(n2, 1, 2, f) != 2) break;
        n = n2[0] | (n2[1] << 8);
        for (i = 0; i < n; i++) {
            int c;
            if (flags & 0x80u) { unsigned char ch[2]; if (fread(ch, 1, 2, f) != 2) break; c = ch[0] | (ch[1] << 8); }
            else { c = fgetc(f); if (c < 0) break; }
            if (out && L + 1 < sz) out[L++] = (char)c;
        }
        if (out) out[L] = 0;
    }
    fclose(f);
    return target ? target[0] != 0 : 1;
}

static void rd_path(qwin *w, uint32_t p, int wide, char *out, int max)
{
    if (wide) { wchar16 t[600]; qw_rd_wstr(w, p, t, 600); w2a(out, t, max); }
    else qw_rd_str(w, p, out, max);
}

static int slot_new(int type)
{
    int i;
    for (i = 0; i < QF_MAX; i++) if (g_f[i].type == QF_FREE) { memset(&g_f[i], 0, sizeof(g_f[i])); g_f[i].type = type; g_f[i].fd = -1; g_f[i].fd2 = -1; return i; }
    return -1;
}
static qfile *by_handle(uint32_t h, int type)
{
    uint32_t i = (h - QF_HBASE) / 4u;
    if (h < QF_HBASE || (h & 3) || i >= QF_MAX || g_f[i].type != type) return NULL;
    return &g_f[i];
}
static uint32_t handle_of(int i) { return QF_HBASE + (uint32_t)i * 4u; }

/* --------------------------------------------------------------- shared with kernel.c */
FILE *qw_stream_host(qwin *w, uint32_t gfile)
{
    int i;
    (void)w;
    if (!gfile) return NULL;
    for (i = 0; i < QF_MAX; i++) if (g_f[i].type == QF_FILE && g_f[i].gfile == gfile) return g_f[i].f;
    return NULL;
}
#ifdef QRX_UPIPE
static void pipe_pending_drop(qwin *w, uint32_t h);
static void lis_release(const char *path, int fd);
static void pipe_event(qwin *w, uint32_t ev, int set);
#endif
int qw_file_close(qwin *w, uint32_t h)
{
    qfile *f = by_handle(h, QF_FILE);
    (void)w;
    if (f) {
        if (f->f) fclose(f->f);
        if (f->del_on_close && f->host[0]) remove(f->host);
        f->type = QF_FREE; f->host[0] = 0; f->del_on_close = 0;
        return 1;
    }
    f = by_handle(h, QF_FIND);
    if (f) { if (f->d) closedir(f->d); f->type = QF_FREE; return 1; }
    f = by_handle(h, QF_PIPE);
    if (f) {
#ifdef QRX_UPIPE
        pipe_pending_drop(w, h);
        if (f->fd2 >= 0) close(f->fd2);
        if (f->pserver && f->host[0]) lis_release(f->host, f->fd);
        else if (f->fd >= 0) close(f->fd);
#endif
        f->type = QF_FREE; f->host[0] = 0; f->fd = f->fd2 = -1; f->pserver = 0;
        return 1;
    }
    return 0;
}

/* the host path behind a file handle; rename it (to a host path) or delete it when it closes */
const char *qw_file_host(uint32_t h) { qfile *f = by_handle(h, QF_FILE); return f && f->host[0] ? f->host : NULL; }
int qw_file_rename(uint32_t h, const char *host, int replace)
{
    qfile *f = by_handle(h, QF_FILE);
    struct stat st;
    if (!f || !f->host[0]) return 6;                                  /* ERROR_INVALID_HANDLE */
    if (!replace && !stat(host, &st)) return 183;                     /* ERROR_ALREADY_EXISTS */
    if (rename(f->host, host)) return 5;
    snprintf(f->host, sizeof(f->host), "%s", host);
    return 0;
}
int qw_file_delete_on_close(uint32_t h, int on) { qfile *f = by_handle(h, QF_FILE); if (!f) return 0; f->del_on_close = on; return 1; }

/* --------------------------------------------------------------- kernel32 files */
#define INVALID_HANDLE 0xFFFFFFFFu

/* ------------------------------------------------------------- named pipes
   Win32 named pipes (\\.\pipe\NAME) are a system-wide namespace: a server
   process creates one with CreateNamedPipe and a client reaches the same
   NAME with CreateFile. ReactOS' msi.dll uses them for MSI custom actions
   (it runs "msiexec -Embedding <id>" and talks over \\.\pipe\msica_%x_%d).
   Here parent and child are separate host processes, so we back each pipe
   with an AF_UNIX stream socket at a path derived only from NAME, which both
   processes compute identically. Host only; on AROS the stubs below fail the
   call exactly as before (no pipe), so nothing regresses there. */
#ifdef QRX_UPIPE
/* "\\.\pipe\msica_1a2b_3" (any case, / or \ separators) -> a bound socket path
   both processes agree on. Returns 1 on a pipe name, 0 otherwise. */
static int pipe_sock_path(const char *win, char *out, size_t max)
{
    const char *p = win, *name;
    char san[256];
    size_t i = 0;
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !tmp[0]) tmp = "/tmp";
    if ((p[0] != '\\' && p[0] != '/') || (p[1] != '\\' && p[1] != '/')) return 0;
    p += 2;
    if ((p[0] != '.' && p[0] != '?') || (p[1] != '\\' && p[1] != '/')) return 0;
    p += 2;
    if (strncasecmp(p, "pipe", 4) || (p[4] != '\\' && p[4] != '/')) return 0;
    name = p + 5;
    while (name[i] && i < sizeof(san) - 1) {
        unsigned char c = (unsigned char)name[i];
        san[i] = (isalnum(c) || c == '.' || c == '-' || c == '_') ? (char)c : '_';
        i++;
    }
    san[i] = 0;
    snprintf(out, max, "%s/qrxnp.%s", tmp, san);
    return 1;
}
static int pipe_set_path(qfile *pf, const char *path)
{
    snprintf(pf->host, sizeof(pf->host), "%s", path);
    return 1;
}
/* Every instance of one pipe name (CreateNamedPipe again with the same name, as rpcrt4's ncalrpc
   does for each new client) shares one listening socket; each instance accepts one connection. */
static struct { char path[1100]; int fd, refs; } g_lis[32];
static int lis_get(const char *path)
{
    int i;
    for (i = 0; i < 32; i++) if (g_lis[i].refs > 0 && !strcmp(g_lis[i].path, path)) { g_lis[i].refs++; return g_lis[i].fd; }
    return -1;
}
static void lis_add(const char *path, int fd)
{
    int i;
    for (i = 0; i < 32; i++) if (g_lis[i].refs <= 0) { snprintf(g_lis[i].path, sizeof(g_lis[i].path), "%s", path); g_lis[i].fd = fd; g_lis[i].refs = 1; return; }
}
static void lis_release(const char *path, int fd)
{
    int i;
    for (i = 0; i < 32; i++) if (g_lis[i].refs > 0 && !strcmp(g_lis[i].path, path)) {
        if (--g_lis[i].refs <= 0) { close(g_lis[i].fd); unlink(path); }
        return;
    }
    close(fd); unlink(path);                         /* not shared (should not happen) */
}
static void set_nonblock(int fd) { int fl = fcntl(fd, F_GETFL, 0); if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK); }
/* the server instance takes the next waiting client: 1 connected, 0 none yet, -1 error */
static int pipe_try_accept(qfile *pp)
{
    int c;
    if (pp->fd2 >= 0) return 1;
    if (pp->fd < 0) return -1;
    c = accept(pp->fd, NULL, NULL);
    if (c < 0) return (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? 0 : -1;
    set_nonblock(c);
    pp->fd2 = c;
    if (getenv("QRX_PIPE_DEBUG")) fprintf(stderr, "qrx-win32: pipe %s: client accepted\n", pp->host);
    return 1;
}
static int pipe_data_fd(qfile *pp) { return pp->pserver ? pp->fd2 : pp->fd; }
/* Read from a pipe without stopping the other guest threads: waits for data (and, on a server
   instance, for its client). full: until n bytes or the end; else what is there once something is.
   Returns the bytes read, or -1 when the pipe is broken before any. */
static int pipe_read_coop(qwin *w, qfile *pp, uint32_t gbuf, uint32_t n, int full)
{
    uint32_t got = 0;
    uint8_t buf[4096];
    while (got < n) {
        int fd;
        ssize_t r;
        if (pp->pserver && pipe_try_accept(pp) <= 0) { if (w->exiting) break; qw_thread_block(w, 2); continue; }
        fd = pipe_data_fd(pp);
        if (fd < 0) break;
        r = recv(fd, buf, n - got < sizeof(buf) ? n - got : (uint32_t)sizeof(buf), MSG_DONTWAIT);
        if (r > 0) { x86_write_mem(C, gbuf + got, buf, (uint32_t)r); got += (uint32_t)r; if (!full) { if (got && recv(fd, buf, 1, MSG_PEEK | MSG_DONTWAIT) <= 0) break; } continue; }
        if (r == 0) break;                           /* the other end closed */
        if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) break;
        if (got && !full) break;
        if (w->exiting) break;
        qw_thread_block(w, 2);
    }
    if (getenv("QRX_PIPE_DEBUG")) qw_log(w, "pipe %s read %u/%u%s", pp->host, got, n, full ? " (full)" : "");
    return got ? (int)got : (n ? -1 : 0);
}
static int pipe_write_coop(qwin *w, qfile *pp, uint32_t gbuf, uint32_t n)
{
    uint32_t done = 0;
    uint8_t buf[4096];
    while (done < n) {
        int fd;
        ssize_t r;
        uint32_t k = n - done < sizeof(buf) ? n - done : (uint32_t)sizeof(buf);
        if (pp->pserver && pipe_try_accept(pp) <= 0) { if (w->exiting) return -1; qw_thread_block(w, 2); continue; }
        fd = pipe_data_fd(pp);
        if (fd < 0) return -1;
        x86_read_mem(C, gbuf + done, buf, k);
#ifdef MSG_NOSIGNAL
        r = send(fd, buf, k, MSG_NOSIGNAL | MSG_DONTWAIT);
#else
        r = send(fd, buf, k, MSG_DONTWAIT);
#endif
        if (r > 0) { done += (uint32_t)r; continue; }
        if (r < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) { if (w->exiting) return -1; qw_thread_block(w, 2); continue; }
        return done ? (int)done : -1;
    }
    if (getenv("QRX_PIPE_DEBUG")) qw_log(w, "pipe %s wrote %u", pp->host, done);
    return (int)done;
}
/* event of an overlapped/NT I/O: set (or reset) through kernel32's own SetEvent */
static void pipe_event(qwin *w, uint32_t ev, int set)
{
    const qhle *e;
    uint32_t args[1];
    if (!ev) return;
    args[0] = ev;
    if ((e = qw_find_hle("kernel32", set ? "SetEvent" : "ResetEvent"))) e->fn(w, args);
}
/* FSCTL_PIPE_LISTEN in flight (rpcrt4's ncalrpc server waits for its clients this way):
   completed from qw_pipe_poll, which every blocking wait calls */
static struct { uint32_t h, ev, iosb; int used; } g_pl[32];
static void pipe_pending_drop(qwin *w, uint32_t h)
{
    int i;
    (void)w;
    for (i = 0; i < 32; i++) if (g_pl[i].used && g_pl[i].h == h) g_pl[i].used = 0;
}
#endif
void qw_pipe_poll(qwin *w)
{
#ifdef QRX_UPIPE
    int i;
    for (i = 0; i < 32; i++) {
        qfile *pp;
        int c;
        if (!g_pl[i].used) continue;
        if (!(pp = by_handle(g_pl[i].h, QF_PIPE))) { g_pl[i].used = 0; continue; }
        if (!(c = pipe_try_accept(pp))) continue;
        g_pl[i].used = 0;
        if (getenv("QRX_PIPE_DEBUG")) qw_log(w, "pipe %s: listen of %08x done (%d), event %08x", pp->host, g_pl[i].h, c, g_pl[i].ev);
        if (g_pl[i].iosb) { WR32(g_pl[i].iosb, c > 0 ? 0u : 0xC000014Bu); WR32(g_pl[i].iosb + 4, 0); }
        pipe_event(w, g_pl[i].ev, 1);
    }
#else
    (void)w;
#endif
}
/* NtReadFile(h, event, apc, apcctx, iosb, buf, len, offset, key): pipes only, done before it
   returns (the waiting is cooperative); other handles go to ReadFile */
FN(nt_NtReadFile) {
#ifdef QRX_UPIPE
    qfile *pp = by_handle(a[0], QF_PIPE);
    if (pp) {
        int got;
        pipe_event(w, a[1], 0);
        got = pipe_read_coop(w, pp, a[5], a[6], 1);
        if (a[4]) { WR32(a[4], got >= 0 ? 0u : 0xC000014Bu); WR32(a[4] + 4, got > 0 ? (uint32_t)got : 0); }
        pipe_event(w, a[1], 1);
        return got >= 0 ? 0u : 0xC000014Bu;           /* STATUS_PIPE_BROKEN */
    }
#endif
    {
        const qhle *e = qw_find_hle("kernel32", "ReadFile");
        uint32_t args[5], n = qw_alloc(w, 4), ok;
        args[0] = a[0]; args[1] = a[5]; args[2] = a[6]; args[3] = n; args[4] = 0;
        ok = e ? e->fn(w, args) : 0;
        if (a[4]) { WR32(a[4], ok ? 0u : 0xC0000001u); WR32(a[4] + 4, ok ? RD32(n) : 0); }
        qw_free(w, n);
        pipe_event(w, a[1], 1);
        return ok ? (RD32(a[4] + 4) || !a[6] ? 0u : 0xC0000011u) : 0xC0000001u;   /* STATUS_END_OF_FILE */
    }
}
FN(nt_NtWriteFile) {
#ifdef QRX_UPIPE
    qfile *pp = by_handle(a[0], QF_PIPE);
    if (pp) {
        int done;
        pipe_event(w, a[1], 0);
        done = pipe_write_coop(w, pp, a[5], a[6]);
        if (a[4]) { WR32(a[4], done >= 0 ? 0u : 0xC000014Bu); WR32(a[4] + 4, done > 0 ? (uint32_t)done : 0); }
        pipe_event(w, a[1], 1);
        return done >= 0 ? 0u : 0xC000014Bu;
    }
#endif
    {
        const qhle *e = qw_find_hle("kernel32", "WriteFile");
        uint32_t args[5], n = qw_alloc(w, 4), ok;
        args[0] = a[0]; args[1] = a[5]; args[2] = a[6]; args[3] = n; args[4] = 0;
        ok = e ? e->fn(w, args) : 0;
        if (a[4]) { WR32(a[4], ok ? 0u : 0xC0000001u); WR32(a[4] + 4, ok ? RD32(n) : 0); }
        qw_free(w, n);
        pipe_event(w, a[1], 1);
        return ok ? 0u : 0xC0000001u;
    }
}
/* NtFsControlFile(h, event, apc, apcctx, iosb, code, in, inlen, out, outlen) */
FN(nt_NtFsControlFile) {
#ifdef QRX_UPIPE
    qfile *pp = by_handle(a[0], QF_PIPE);
    if (!pp) return 0xC0000008u;                       /* STATUS_INVALID_HANDLE */
    if (a[5] == 0x110008u) {                           /* FSCTL_PIPE_LISTEN */
        int c, i;
        if (!pp->pserver) return 0xC0000010u;
        pipe_event(w, a[1], 0);
        c = pipe_try_accept(pp);
        if (c != 0) {
            if (a[4]) { WR32(a[4], c > 0 ? 0u : 0xC000014Bu); WR32(a[4] + 4, 0); }
            pipe_event(w, a[1], 1);
            return c > 0 ? 0u : 0xC000014Bu;
        }
        for (i = 0; i < 32 && g_pl[i].used; i++) ;
        if (i == 32) return 0xC000009Au;               /* STATUS_INSUFFICIENT_RESOURCES */
        g_pl[i].used = 1; g_pl[i].h = a[0]; g_pl[i].ev = a[1]; g_pl[i].iosb = a[4];
        if (getenv("QRX_PIPE_DEBUG")) qw_log(w, "pipe %s: listen of %08x pending, event %08x", pp->host, a[0], a[1]);
        if (a[4]) WR32(a[4], 0x103u);
        return 0x103u;                                 /* STATUS_PENDING */
    }
    if (a[5] == 0x110004u) {                           /* FSCTL_PIPE_DISCONNECT */
        if (pp->fd2 >= 0) { close(pp->fd2); pp->fd2 = -1; }
        if (a[4]) { WR32(a[4], 0); WR32(a[4] + 4, 0); }
        return 0;
    }
    if (w->verbose) qw_log(w, "NtFsControlFile: code %08x not done", a[5]);
#else
    (void)w; (void)a;
#endif
    return 0xC0000010u;                                /* STATUS_INVALID_DEVICE_REQUEST */
}
/* NtCancelIoFile(h, iosb) / NtCancelIoFileEx(h, iosb_of_request, iosb) */
static uint32_t cancel_io(qwin *w, uint32_t h, uint32_t only)
{
#ifdef QRX_UPIPE
    int i;
    for (i = 0; i < 32; i++) if (g_pl[i].used && g_pl[i].h == h && (!only || g_pl[i].iosb == only)) {
        g_pl[i].used = 0;
        if (g_pl[i].iosb) { WR32(g_pl[i].iosb, 0xC0000120u); WR32(g_pl[i].iosb + 4, 0); }   /* STATUS_CANCELLED */
        pipe_event(w, g_pl[i].ev, 1);
    }
#else
    (void)w; (void)h; (void)only;
#endif
    return 0;
}
FN(nt_NtCancelIoFile) { if (a[1]) { WR32(a[1], 0); WR32(a[1] + 4, 0); } return cancel_io(w, a[0], 0); }
FN(nt_NtCancelIoFileEx) { if (a[2]) { WR32(a[2], 0); WR32(a[2] + 4, 0); } return cancel_io(w, a[0], a[1]); }
FN(k_CancelIo) { cancel_io(w, a[0], 0); return 1; }

/* Open the client end of \\.\pipe\NAME. Returns a QF_PIPE handle, or
   INVALID_HANDLE (with last_error set) if no server is listening. */
static uint32_t pipe_open_client(qwin *w, const char *win)
{
#ifdef QRX_UPIPE
    char path[1100];
    struct sockaddr_un sa;
    int fd, i;
    if (!pipe_sock_path(win, path, sizeof(path))) { w->last_error = 2; return INVALID_HANDLE; }
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) { w->last_error = 2; return INVALID_HANDLE; }
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", path);
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        close(fd);
        w->last_error = (errno == ENOENT) ? 2 : 231;     /* 2 FILE_NOT_FOUND / 231 PIPE_BUSY */
        if (w->verbose) qw_log(w, "CreateFile(%s): no pipe server", win);
        return INVALID_HANDLE;
    }
    if ((i = slot_new(QF_PIPE)) < 0) { close(fd); w->last_error = 4; return INVALID_HANDLE; }
    set_nonblock(fd);
    g_f[i].fd = fd; g_f[i].fd2 = -1; g_f[i].pserver = 0;
    w->last_error = 0;
    if (w->verbose) qw_log(w, "CreateFile(%s): connected to pipe %s", win, path);
    return handle_of(i);
#else
    (void)win; w->last_error = 2; return INVALID_HANDLE;
#endif
}

static uint32_t create_file(qwin *w, uint32_t *a, int wide)
{
    char win[600], host[1200];
    uint32_t access = a[1], disp = a[4];
    const char *mode;
    struct stat st;
    int exists, i;
    FILE *fp;
    rd_path(w, a[0], wide, win, sizeof(win));
    if (!strncasecmp(win, "\\\\.\\pipe\\", 9) || !strncasecmp(win, "\\\\?\\pipe\\", 9)) return pipe_open_client(w, win);
    if (!strncmp(win, "\\\\.\\", 4) || ieq(win, "CON") || ieq(win, "NUL")) { w->last_error = 2; return INVALID_HANDLE; }
    map_path(w, win, host, sizeof(host));
    exists = stat(host, &st) == 0;
    if (exists && S_ISDIR(st.st_mode)) {
        if (!(a[5] & 0x02000000u)) { w->last_error = 5; return INVALID_HANDLE; }
        /* FILE_FLAG_BACKUP_SEMANTICS: a handle to the directory itself */
        if ((i = slot_new(QF_FILE)) < 0 || !(g_f[i].f = fopen("/dev/null", "rb"))) { if (i >= 0) g_f[i].type = QF_FREE; w->last_error = 4; return INVALID_HANDLE; }
        snprintf(g_f[i].host, sizeof(g_f[i].host), "%s", host);
        g_f[i].del_on_close = 0;
        w->last_error = 0;
        return handle_of(i);
    }
    switch (disp) {
    case 1: if (exists) { w->last_error = 80; return INVALID_HANDLE; } mode = "w+b"; break;     /* CREATE_NEW */
    case 2: mode = "w+b"; break;                                                               /* CREATE_ALWAYS */
    case 3: if (!exists) { w->last_error = 2; if (w->verbose) qw_log(w, "CreateFile(%s -> %s): not found", win, host); return INVALID_HANDLE; }   /* OPEN_EXISTING */
            mode = (access & 0x40000000u) ? "r+b" : "rb"; break;
    case 4: mode = exists ? ((access & 0x40000000u) ? "r+b" : "rb") : "w+b"; break;            /* OPEN_ALWAYS */
    case 5: if (!exists) { w->last_error = 2; return INVALID_HANDLE; } mode = "w+b"; break;     /* TRUNCATE_EXISTING */
    default: w->last_error = 87; return INVALID_HANDLE;
    }
    if (exists && (mode[0] == 'w' || mode[1] == '+') && qw_file_in_use(host)) {
        w->last_error = 32;                                        /* ERROR_SHARING_VIOLATION */
        if (w->verbose) qw_log(w, "CreateFile(%s): in use", win);
        return INVALID_HANDLE;
    }
    fp = fopen(host, mode);
    if (!fp && !strcmp(mode, "r+b")) fp = fopen(host, "rb");     /* read-only media: still readable */
    if (!fp) { w->last_error = exists ? 5 : 3; if (w->verbose) qw_log(w, "CreateFile(%s -> %s): failed", win, host); return INVALID_HANDLE; }
    i = slot_new(QF_FILE);
    if (i < 0) { fclose(fp); w->last_error = 4; return INVALID_HANDLE; }
    g_f[i].f = fp;
    snprintf(g_f[i].host, sizeof(g_f[i].host), "%s", host);
    g_f[i].del_on_close = (a[5] & 0x04000000u) != 0;                  /* FILE_FLAG_DELETE_ON_CLOSE */
    w->last_error = (disp == 2 || disp == 4) && exists ? 183 : 0;
    if (w->verbose) qw_log(w, "CreateFile(%s) -> %s", win, host);
    return handle_of(i);
}
FN(f_CreateFileA) { return create_file(w, a, 0); }
FN(f_CreateFileW) { return create_file(w, a, 1); }
FN(f_ReadFile) {
    qfile *f = by_handle(a[0], QF_FILE);
    uint32_t n = 0, chunk;
    uint8_t buf[4096];
#ifdef QRX_UPIPE
    {
        qfile *pp = by_handle(a[0], QF_PIPE);
        if (pp) {
            int got = pipe_read_coop(w, pp, a[1], a[2], 0);
            (void)buf; (void)chunk;
            if (a[3]) WR32(a[3], got > 0 ? (uint32_t)got : 0);
            if (a[4]) { WR32(a[4], got >= 0 ? 0u : 0xC000014Bu); WR32(a[4] + 4, got > 0 ? (uint32_t)got : 0); }
            if (got < 0) { w->last_error = 109; return 0; }    /* ERROR_BROKEN_PIPE */
            return 1;
        }
    }
#endif
    if (!f) { if (a[3]) WR32(a[3], 0); return 0; }
    /* an OVERLAPPED gives the position (Offset +8, OffsetHigh +12); stdio wants a seek between writing and reading anyway */
    if (a[4]) fseek(f->f, (long)((uint64_t)RD32(a[4] + 8) | (uint64_t)RD32(a[4] + 12) << 32), SEEK_SET); else fseek(f->f, 0, SEEK_CUR);
    while (n < a[2]) {
        size_t got;
        chunk = a[2] - n < sizeof(buf) ? a[2] - n : (uint32_t)sizeof(buf);
        got = fread(buf, 1, chunk, f->f);
        if (got) x86_write_mem(C, a[1] + n, buf, (uint32_t)got);
        n += (uint32_t)got;
        if (got < chunk) break;
    }
    if (a[3]) WR32(a[3], n);
    return 1;
}
FN(f_WriteFile) {
    qfile *f = by_handle(a[0], QF_FILE);
    uint32_t i;
#ifdef QRX_UPIPE
    {
        qfile *pp = by_handle(a[0], QF_PIPE);
        if (pp) {
            int done = pipe_write_coop(w, pp, a[1], a[2]);
            if (a[3]) WR32(a[3], done > 0 ? (uint32_t)done : 0);
            if (done < 0 || (uint32_t)done < a[2]) { w->last_error = 232; return 0; }   /* ERROR_NO_DATA: closing */
            return 1;
        }
    }
#endif
    if (!f) {                                  /* console handles from GetStdHandle */
        for (i = 0; i < a[2]; i++) fputc(x86_rd8(C, a[1] + i), a[0] == 0x10 + 0xF4 ? stderr : stdout);
        if (a[3]) WR32(a[3], a[2]);
        return 1;
    }
    if (a[4]) fseek(f->f, (long)((uint64_t)RD32(a[4] + 8) | (uint64_t)RD32(a[4] + 12) << 32), SEEK_SET); else fseek(f->f, 0, SEEK_CUR);
    for (i = 0; i < a[2]; ) {                   /* in blocks */
        uint8_t buf[4096];
        uint32_t k = a[2] - i < sizeof(buf) ? a[2] - i : (uint32_t)sizeof(buf);
        x86_read_mem(C, a[1] + i, buf, k);
        if (fwrite(buf, 1, k, f->f) != k) { w->last_error = 112; if (a[3]) WR32(a[3], i); return 0; }   /* ERROR_DISK_FULL */
        i += k;
    }
    if (a[3]) WR32(a[3], a[2]);
    return 1;
}

/* ---- named pipe server side ----
   CreateNamedPipe(name, openMode, pipeMode, maxInst, outBuf, inBuf, timeout, sec) */
static uint32_t pipe_create_server(qwin *w, const char *win)
{
#ifdef QRX_UPIPE
    char path[1100];
    struct sockaddr_un sa;
    int fd, i;
    if (!pipe_sock_path(win, path, sizeof(path))) { w->last_error = 87; return INVALID_HANDLE; }
    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) { w->last_error = 5; return INVALID_HANDLE; }
    {   int shared = lis_get(path);
        if (shared >= 0) { close(fd); fd = shared; goto have_fd; }   /* another instance of the same name */
    }
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", path);
    unlink(path);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(fd, 16) != 0) {
        close(fd); w->last_error = 5;
        if (w->verbose) qw_log(w, "CreateNamedPipe(%s): bind/listen failed", win);
        return INVALID_HANDLE;
    }
    set_nonblock(fd);
    lis_add(path, fd);
have_fd:
    if ((i = slot_new(QF_PIPE)) < 0) { lis_release(path, fd); w->last_error = 4; return INVALID_HANDLE; }
    g_f[i].fd = fd; g_f[i].fd2 = -1; g_f[i].pserver = 1;
    pipe_set_path(&g_f[i], path);
    w->last_error = 0;
    if (w->verbose) qw_log(w, "CreateNamedPipe(%s) -> %s", win, path);
    return handle_of(i);
#else
    (void)win; w->last_error = 1;  /* ERROR_INVALID_FUNCTION: no pipe support */
    return INVALID_HANDLE;
#endif
}
FN(f_CreateNamedPipeW) { char win[600]; rd_path(w, a[0], 1, win, sizeof(win)); return pipe_create_server(w, win); }
FN(f_CreateNamedPipeA) { char win[600]; rd_path(w, a[0], 0, win, sizeof(win)); return pipe_create_server(w, win); }
FN(f_ConnectNamedPipe) {
#ifdef QRX_UPIPE
    qfile *pp = by_handle(a[0], QF_PIPE);
    if (!pp || !pp->pserver || pp->fd < 0) { w->last_error = 6; return 0; }
    if (pp->fd2 >= 0) { w->last_error = 535; return 0; }   /* ERROR_PIPE_CONNECTED: already up */
    for (;;) {                                         /* the other guest threads go on meanwhile */
        int c = pipe_try_accept(pp);
        if (c > 0) break;
        if (c < 0 || w->exiting) { w->last_error = 5; return 0; }
        qw_thread_block(w, 2);
    }
    if (a[1]) { pipe_event(w, RD32(a[1] + 16), 1); WR32(a[1], 0); WR32(a[1] + 4, 0); }   /* OVERLAPPED: done */
    w->last_error = 0;
    return 1;
#else
    (void)a; w->last_error = 6; return 0;
#endif
}
FN(f_DisconnectNamedPipe) {
#ifdef QRX_UPIPE
    qfile *pp = by_handle(a[0], QF_PIPE);
    if (!pp) { w->last_error = 6; return 0; }
    if (pp->fd2 >= 0) { close(pp->fd2); pp->fd2 = -1; }
    return 1;
#else
    (void)a; return 0;
#endif
}
FN(f_WaitNamedPipeW) {
#ifdef QRX_UPIPE
    char win[600], path[1100];
    rd_path(w, a[0], 1, win, sizeof(win));
    if (pipe_sock_path(win, path, sizeof(path)) && access(path, F_OK) == 0) return 1;
    w->last_error = 2; return 0;                            /* ERROR_FILE_NOT_FOUND */
#else
    (void)a; w->last_error = 2; return 0;
#endif
}
FN(f_WaitNamedPipeA) {
#ifdef QRX_UPIPE
    char win[600], path[1100];
    rd_path(w, a[0], 0, win, sizeof(win));
    if (pipe_sock_path(win, path, sizeof(path)) && access(path, F_OK) == 0) return 1;
    w->last_error = 2; return 0;
#else
    (void)a; w->last_error = 2; return 0;
#endif
}
/* PeekNamedPipe(h, buf, bufSize, *read, *avail, *left) */
FN(f_PeekNamedPipe) {
#ifdef QRX_UPIPE
    qfile *pp = by_handle(a[0], QF_PIPE);
    int pfd, avail = 0;
    uint8_t buf[4096];
    ssize_t got = 0;
    if (!pp) { w->last_error = 6; return 0; }
    pfd = pp->fd2 >= 0 ? pp->fd2 : pp->fd;
    if (pfd >= 0) {
        uint32_t want = a[2] && a[2] < sizeof(buf) ? a[2] : (a[1] ? (uint32_t)sizeof(buf) : 0);
        if (a[1] && want) got = recv(pfd, buf, want, MSG_PEEK | MSG_DONTWAIT);
        if (got > 0 && a[1]) x86_write_mem(C, a[1], buf, (uint32_t)got);
#ifdef FIONREAD
        if (ioctl(pfd, FIONREAD, &avail) != 0) avail = (int)(got > 0 ? got : 0);
#else
        avail = (int)(got > 0 ? got : 0);
#endif
    }
    if (a[3]) WR32(a[3], got > 0 ? (uint32_t)got : 0);
    if (a[4]) WR32(a[4], (uint32_t)(avail > 0 ? avail : 0));
    if (a[5]) WR32(a[5], (uint32_t)(avail > 0 ? avail : 0));
    return 1;
#else
    (void)a; w->last_error = 6; return 0;
#endif
}
FN(f_SetNamedPipeHandleState) { (void)a; return 1; }   /* mode/blocking changes: accept, no-op */

FN(f_SetFilePointer) {
    qfile *f = by_handle(a[0], QF_FILE);
    int64_t off = (int32_t)a[1];
    if (!f) return INVALID_HANDLE;
    if (a[2]) off = (int64_t)(((uint64_t)RD32(a[2]) << 32) | a[1]);
    if (fseek(f->f, (long)off, a[3] == 1 ? SEEK_CUR : a[3] == 2 ? SEEK_END : SEEK_SET)) { w->last_error = 131; return INVALID_HANDLE; }
    off = ftell(f->f);
    if (a[2]) WR32(a[2], (uint32_t)((uint64_t)off >> 32));
    return (uint32_t)off;
}
FN(f_GetFileSize) {
    qfile *f = by_handle(a[0], QF_FILE);
    long cur, end;
    if (!f) return INVALID_HANDLE;
    cur = ftell(f->f); fseek(f->f, 0, SEEK_END); end = ftell(f->f); fseek(f->f, cur, SEEK_SET);
    if (a[1]) WR32(a[1], 0);
    return (uint32_t)end;
}
FN(f_GetFileType) { UNUSED; return by_handle(a[0], QF_FILE) ? 1u : 2u; }             /* DISK / CHAR (console) */
FN(f_FlushFileBuffers) { qfile *f = by_handle(a[0], QF_FILE); UNUSED; if (f) fflush(f->f); return 1; }
FN(f_SetEndOfFile) { qfile *f = by_handle(a[0], QF_FILE); UNUSED; if (f) { fflush(f->f); if (ftruncate(fileno(f->f), ftell(f->f))) return 0; } return f != NULL; }
/* Unix seconds -> Win32 FILETIME (100ns since 1601) split over two guest DWORDs. */
#define UNIX_TO_FILETIME 116444736000000000ull
static void wr_filetime(qwin *w, uint32_t p, time_t secs) {
    uint64_t ft = (uint64_t)secs * 10000000ull + UNIX_TO_FILETIME;
    WR32(p, (uint32_t)ft); WR32(p + 4, (uint32_t)(ft >> 32));
}
/* GetFileTime(hFile, creation, lastAccess, lastWrite): fill from fstat. Inno Setup
   compares these against its payload ("existing file is newer") and needs real times. */
FN(f_GetFileTime) {
    qfile *f = by_handle(a[0], QF_FILE);
    struct stat st;
    if (!f || !f->f || fstat(fileno(f->f), &st) != 0) {
        if (a[1]) { WR32(a[1], 0); WR32(a[1] + 4, 0); }
        if (a[2]) { WR32(a[2], 0); WR32(a[2] + 4, 0); }
        if (a[3]) { WR32(a[3], 0); WR32(a[3] + 4, 0); }
        return f != NULL;
    }
    if (a[1]) wr_filetime(w, a[1], st.st_ctime);          /* no POSIX creation time: use ctime */
    if (a[2]) wr_filetime(w, a[2], st.st_atime);
    if (a[3]) wr_filetime(w, a[3], st.st_mtime);
    return 1;
}
/* SetFileTime(hFile, creation, lastAccess, lastWrite): apply access/write times with
   futimens (creation time cannot be set on POSIX). Inno Setup 1.3 sets file times
   after extracting. */
FN(f_SetFileTime) {
    qfile *f = by_handle(a[0], QF_FILE);
    if (!f || !f->f) return 0;
#if !defined(__AROS__) && !defined(__m68k64__)
    {
        struct timespec ts[2];
        ts[0].tv_nsec = UTIME_OMIT; ts[1].tv_nsec = UTIME_OMIT;   /* leave unchanged unless given */
        if (a[2]) { uint64_t ft = (uint64_t)RD32(a[2]) | ((uint64_t)RD32(a[2] + 4) << 32); ts[0].tv_sec = (time_t)((ft - UNIX_TO_FILETIME) / 10000000ull); ts[0].tv_nsec = 0; }
        if (a[3]) { uint64_t ft = (uint64_t)RD32(a[3]) | ((uint64_t)RD32(a[3] + 4) << 32); ts[1].tv_sec = (time_t)((ft - UNIX_TO_FILETIME) / 10000000ull); ts[1].tv_nsec = 0; }
        fflush(f->f);
        if (futimens(fileno(f->f), ts) != 0) { w->last_error = 5; return 0; }
    }
#else
    (void)w;
#endif
    return 1;
}

static uint32_t file_attrs(qwin *w, uint32_t p, int wide)
{
    char win[600], host[1200];
    struct stat st;
    rd_path(w, p, wide, win, sizeof(win));
    map_path(w, win, host, sizeof(host));
    if (stat(host, &st)) {
        w->last_error = 2;
        if (w->verbose) qw_log(w, "GetFileAttributes(%s -> %s): not found", win, host);
        return INVALID_HANDLE;
    }
    return S_ISDIR(st.st_mode) ? 0x10u : 0x80u;               /* DIRECTORY / NORMAL */
}
FN(f_GetFileAttributesA) { return file_attrs(w, a[0], 0); }
/* SearchPathA(path, file, ext, buflen, buf, filepart): find a file by the Windows
   search order. With lpPath given, that directory; with lpPath==NULL: the program's
   directory / current directory (drive C:), then the loader's own search (C:\WINDOWS\
   SYSTEM32, QRX_REACTOS_DIR, ...) so a program that probes for a system DLL such as
   d3dx9_39.dll (Iconoclasts) finds the one LoadLibrary would use. */
FN(f_SearchPathA) {
    char pathpart[600], name[300], ext[32], host[1200], full[340], winpath[420], combo[760];
    struct stat st;
    uint32_t n, i;
    int found = 0;
    qw_rd_str(w, a[1], name, sizeof(name));
    ext[0] = 0;
    if (a[2] && !strchr(name, '.')) qw_rd_str(w, a[2], ext, sizeof(ext));
    snprintf(full, sizeof(full), "%s%s", name, ext);
    if (a[0]) {                                              /* an explicit directory was given */
        qw_rd_str(w, a[0], pathpart, sizeof(pathpart));
        snprintf(combo, sizeof(combo), "%s\\%s", pathpart, full);
        map_path(w, combo, host, sizeof(host));
        if (stat(host, &st) == 0) { snprintf(winpath, sizeof(winpath), "%s\\%s", pathpart, full); found = 1; }
    }
    if (!found) {                                            /* program dir / current dir (drive C:) */
        map_path(w, full, host, sizeof(host));
        if (stat(host, &st) == 0) { snprintf(winpath, sizeof(winpath), "C:\\%s", full); found = 1; }
    }
    if (!found && !a[0]) {                                   /* loader search: SYSTEM32, QRX_REACTOS_DIR, ... */
        if (qw_find_dll_file(w, full, host, sizeof(host))) { snprintf(winpath, sizeof(winpath), "C:\\WINDOWS\\SYSTEM32\\%s", full); found = 1; }
    }
    if (!found) { w->last_error = 2; return 0; }             /* ERROR_FILE_NOT_FOUND */
    n = (uint32_t)strlen(winpath);
    if (n + 1 > a[3]) return n + 1;                          /* buffer too small: needed size incl NUL */
    for (i = 0; i <= n; i++) x86_wr8(C, a[4] + i, (uint8_t)winpath[i]);
    if (a[5]) {                                              /* lpFilePart -> last path component */
        const char *bs = strrchr(winpath, '\\');
        WR32(a[5], a[4] + (bs ? (uint32_t)(bs - winpath) + 1u : 0u));
    }
    return n;                                                /* chars written, excl NUL */
}
FN(f_GetFileAttributesW) { return file_attrs(w, a[0], 1); }
FN(f_SetFileAttributesA) { UNUSED; return 1; }
static uint32_t del_file(qwin *w, uint32_t p, int wide)
{
    char win[600], host[1200];
    rd_path(w, p, wide, win, sizeof(win));
    map_path(w, win, host, sizeof(host));
    if (qw_file_in_use(host)) { w->last_error = 5; if (w->verbose) qw_log(w, "DeleteFile(%s): in use", win); return 0; }
    if (remove(host) == 0) return 1;
    w->last_error = errno == ENOENT ? 2u : 5u;
    return 0;
}
FN(f_DeleteFileA) { return del_file(w, a[0], 0); }
FN(f_DeleteFileW) { return del_file(w, a[0], 1); }
static uint32_t mk_dir(qwin *w, uint32_t p, int wide)
{
    char win[600], host[1200];
    rd_path(w, p, wide, win, sizeof(win));
    map_path(w, win, host, sizeof(host));
    if (mkdir(host, 0777) == 0) return 1;
    w->last_error = errno == EEXIST ? 183u : errno == ENOENT ? 3u : 5u;   /* ALREADY_EXISTS, PATH_NOT_FOUND, ACCESS_DENIED */
    return 0;
}
FN(f_CreateDirectoryA) { return mk_dir(w, a[0], 0); }
FN(f_CreateDirectoryW) { return mk_dir(w, a[0], 1); }
FN(f_RemoveDirectoryA) { char win[600], host[1200]; rd_path(w, a[0], 0, win, sizeof(win)); map_path(w, win, host, sizeof(host)); return rmdir(host) == 0; }
FN(f_MoveFileA) {
    char w1[600], w2[600], h1[1200], h2[1200];
    rd_path(w, a[0], 0, w1, sizeof(w1)); rd_path(w, a[1], 0, w2, sizeof(w2));
    map_path(w, w1, h1, sizeof(h1)); map_path(w, w2, h2, sizeof(h2));
    if (qw_file_in_use(h1)) { w->last_error = 5; return 0; }
    return rename(h1, h2) == 0;
}

/* Vista-era file calls: copy, move with flags, attributes with times and size */
static uint64_t ft_of(time_t t) { return ((uint64_t)t + 11644473600ull) * 10000000ull; }
static uint32_t copy_file(qwin *w, uint32_t s, uint32_t d, int wide, int fail_exists)
{
    char w1[600], w2[600], h1[1200], h2[1200], buf[65536];
    FILE *in, *out;
    size_t n;
    struct stat st;
    rd_path(w, s, wide, w1, sizeof(w1)); rd_path(w, d, wide, w2, sizeof(w2));
    map_path(w, w1, h1, sizeof(h1)); map_path(w, w2, h2, sizeof(h2));
    if (fail_exists && !stat(h2, &st)) { w->last_error = 80; return 0; }
    if (!(in = fopen(h1, "rb"))) { w->last_error = 2; return 0; }
    if (!(out = fopen(h2, "wb"))) { fclose(in); w->last_error = 5; return 0; }
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, n, out);
    fclose(in); fclose(out);
    return 1;
}

/* SHFileOperation(SHFILEOPSTRUCT *): FO_MOVE 1, FO_COPY 2, FO_DELETE 3, FO_RENAME 4 on
 * double-NUL source lists; a wildcard in the last component matches in that folder,
 * directories are copied and deleted recursively.  Self-extractors (WinRAR SFX) clean up
 * their temporary folder with it. */
static int sh_rm(const char *h)
{
    struct stat st;
    DIR *d;
    struct dirent *e;
    char sub[1400];
    if (lstat(h, &st)) return -1;
    if (!S_ISDIR(st.st_mode)) return remove(h);
    if ((d = opendir(h))) {
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            snprintf(sub, sizeof(sub), "%s/%s", h, e->d_name); sh_rm(sub);
        }
        closedir(d);
    }
    return rmdir(h);
}
static int sh_cp(const char *s, const char *t)
{
    struct stat st;
    DIR *d;
    struct dirent *e;
    char a[1400], b[1400], buf[65536];
    FILE *in, *out;
    size_t n;
    if (stat(s, &st)) return -1;
    if (S_ISDIR(st.st_mode)) {
        mkdir(t, 0777);
        if (!(d = opendir(s))) return -1;
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            snprintf(a, sizeof(a), "%s/%s", s, e->d_name); snprintf(b, sizeof(b), "%s/%s", t, e->d_name);
            sh_cp(a, b);
        }
        closedir(d);
        return 0;
    }
    if (!(in = fopen(s, "rb"))) return -1;
    if (!(out = fopen(t, "wb"))) { fclose(in); return -1; }
    while ((n = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, n, out);
    fclose(in); fclose(out);
    return 0;
}
static int sh_wild(const char *p, const char *n)
{
    for (; *p; p++, n++) {
        if (*p == '*') { for (;; n++) { if (sh_wild(p + 1, n)) return 1; if (!*n) return 0; } }
        if (!*n) return 0;
        if (*p != '?' && tolower((unsigned char)*p) != tolower((unsigned char)*n)) return 0;
    }
    return !*n;
}
static void sh_one(qwin *w, uint32_t fn, const char *src, const char *to, int *fail)
{
    char h1[1200], h2[1200], t[1400];
    struct stat st;
    const char *b;
    map_path(w, src, h1, sizeof(h1));
    if (fn == 3) { if (sh_rm(h1)) *fail = 1; return; }
    b = strrchr(h1, '/'); b = b ? b + 1 : h1;
    map_path(w, to, h2, sizeof(h2));
    if (fn != 4 && !stat(h2, &st) && S_ISDIR(st.st_mode)) snprintf(t, sizeof(t), "%s/%s", h2, b);
    else snprintf(t, sizeof(t), "%s", h2);
    if (fn == 2) { if (sh_cp(h1, t)) *fail = 1; return; }
    if (rename(h1, t) && (sh_cp(h1, t) || sh_rm(h1))) *fail = 1;
}
static void sh_list(qwin *w, uint32_t p, int wide, char *out, int max, uint32_t *next)
{
    int i = 0;
    uint32_t c;
    for (;; p += wide ? 2 : 1) {
        c = wide ? x86_rd16(C, p) : x86_rd8(C, p);
        if (!c) break;
        if (i < max - 1) out[i++] = (char)(c < 0x80 ? c : '?');
    }
    out[i] = 0;
    *next = p + (wide ? 2 : 1);
}
uint32_t qw_sh_fileop(qwin *w, uint32_t op, int wide)
{
    uint32_t fn = x86_rd32(C, op + 4), from = x86_rd32(C, op + 8), to = x86_rd32(C, op + 12), q, nt;
    char src[600], dst[600], dir[1200], pat[260], hd[1200], one[900];
    int fail = 0;
    DIR *d;
    struct dirent *e;
    char *sl;
    dst[0] = 0;
    if (to) sh_list(w, to, wide, dst, sizeof(dst), &nt);
    for (q = from; from; ) {
        sh_list(w, q, wide, src, sizeof(src), &nt);
        if (!src[0]) break;
        q = nt;
        for (sl = src; *sl; sl++) if (*sl == '/') *sl = '\\';
        sl = strrchr(src, '\\');
        if (sl && strpbrk(sl, "*?")) {
            *sl = 0; snprintf(dir, sizeof(dir), "%s", src); snprintf(pat, sizeof(pat), "%s", sl + 1);
            map_path(w, dir, hd, sizeof(hd));
            if (!(d = opendir(hd))) continue;
            while ((e = readdir(d))) {
                if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || !sh_wild(pat, e->d_name)) continue;
                snprintf(one, sizeof(one), "%s\\%s", dir, e->d_name);
                sh_one(w, fn, one, dst, &fail);
            }
            closedir(d);
        } else sh_one(w, fn, src, dst, &fail);
    }
    if (op) x86_wr32(C, op + 18, 0);       /* fAnyOperationsAborted */
    if (w->verbose) qw_log(w, "SHFileOperation(func %u, %s -> %s) = %d", fn, src, dst, fail);
    return fail ? 0x7C : 0;                /* DE_INVALIDFILES */
}
FN(f_CopyFileA) { return copy_file(w, a[0], a[1], 0, (int)a[2]); }
FN(f_CopyFileW) { return copy_file(w, a[0], a[1], 1, (int)a[2]); }
static uint32_t move_file(qwin *w, uint32_t s, uint32_t d, int wide, uint32_t flags)
{
    char w1[600], w2[600], h1[1200], h2[1200];
    struct stat st;
    rd_path(w, s, wide, w1, sizeof(w1));
    map_path(w, w1, h1, sizeof(h1));
    if (!(flags & 4) && qw_file_in_use(h1)) { w->last_error = 5; return 0; }
    if (!d) { if (flags & 4) return 1; return remove(h1) == 0; }        /* MOVEFILE_DELAY_UNTIL_REBOOT: nothing to do now */
    rd_path(w, d, wide, w2, sizeof(w2));
    map_path(w, w2, h2, sizeof(h2));
    if (!(flags & 1) && !stat(h2, &st)) { w->last_error = 183; return 0; }   /* without REPLACE_EXISTING */
    if (rename(h1, h2) == 0) return 1;
    if (copy_file(w, s, d, wide, 0)) { remove(h1); return 1; }
    w->last_error = 2;
    return 0;
}
FN(f_MoveFileW) { return move_file(w, a[0], a[1], 1, 0); }
FN(f_MoveFileExA) { return move_file(w, a[0], a[1], 0, a[2]); }
FN(f_MoveFileExW) { return move_file(w, a[0], a[1], 1, a[2]); }
/* WIN32_FILE_ATTRIBUTE_DATA: attributes, creation, access, write (FILETIME), size high, size low */
static uint32_t attrs_ex(qwin *w, uint32_t p, int wide, uint32_t out)
{
    char win[600], host[1200];
    struct stat st;
    uint64_t c, m, at;
    rd_path(w, p, wide, win, sizeof(win));
    map_path(w, win, host, sizeof(host));
    if (stat(host, &st)) { w->last_error = 2; return 0; }
    c = ft_of(st.st_ctime); m = ft_of(st.st_mtime); at = ft_of(st.st_atime);
    WR32(out, S_ISDIR(st.st_mode) ? 0x10u : 0x80u);
    WR32(out + 4, (uint32_t)c); WR32(out + 8, (uint32_t)(c >> 32));
    WR32(out + 12, (uint32_t)at); WR32(out + 16, (uint32_t)(at >> 32));
    WR32(out + 20, (uint32_t)m); WR32(out + 24, (uint32_t)(m >> 32));
    WR32(out + 28, (uint32_t)((uint64_t)st.st_size >> 32)); WR32(out + 32, (uint32_t)st.st_size);
    return 1;
}
FN(f_GetFileAttributesExA) { return attrs_ex(w, a[0], 0, a[2]); }
FN(f_GetFileAttributesExW) { return attrs_ex(w, a[0], 1, a[2]); }
FN(f_SetFileAttributesW) { UNUSED; return 1; }
FN(f_RemoveDirectoryW) { char win[600], host[1200]; rd_path(w, a[0], 1, win, sizeof(win)); map_path(w, win, host, sizeof(host)); return rmdir(host) == 0; }

/* current directory and full paths ("C:\" + relative path) */
static int full_of(const char *rel, char *out, int max)
{
    int k = snprintf(out, (size_t)max, "C:\\%s", rel), i;
    for (i = 0; out[i]; i++) if (out[i] == '/') out[i] = '\\';
    return k;
}
static uint32_t put_str(qwin *w, uint32_t dst, uint32_t max, const char *s, int wide)
{
    uint32_t n = (uint32_t)strlen(s), i;
    if (n + 1 > max) return n + 1;                 /* buffer too small: required size */
    for (i = 0; i <= n; i++) { if (wide) x86_wr16(C, dst + i * 2, (uint8_t)s[i]); else x86_wr8(C, dst + i, (uint8_t)s[i]); }
    return n;
}
int qw_fs_cwd_host(qwin *w, char *out, size_t max)
{
    size_t L;
    init_root(w);
    if (!g_cwd[0]) return 0;                     /* the root is the program's folder */
    L = strlen(g_root);
    return snprintf(out, max, "%s%s%s", g_root, L && g_root[L - 1] != ':' && g_root[L - 1] != '/' ? "/" : "", g_cwd) < (int)max;
}
void qw_fs_cwd_win(qwin *w, char *out, int max) { init_root(w); full_of(g_cwd, out, max); }
FN(f_GetCurrentDirectoryA) { char b[600]; init_root(w); full_of(g_cwd, b, sizeof(b)); return put_str(w, a[1], a[0], b, 0); }
FN(f_GetCurrentDirectoryW) { char b[600]; init_root(w); full_of(g_cwd, b, sizeof(b)); return put_str(w, a[1], a[0], b, 1); }
static uint32_t set_cwd(qwin *w, uint32_t p, int wide)
{
    char win[600], rel[1024], host[1200];
    struct stat st;
    init_root(w);
    rd_path(w, p, wide, win, sizeof(win));
    win_rel(win, rel, sizeof(rel));
    /* Through the drive mapping: C:\WINDOWS exists on every Windows (the Microsoft Soccer
       trial's IExpress extractor changes into it), here it is made on first use. */
    map_path(w, win, host, sizeof(host));
    if (stat(host, &st) || !S_ISDIR(st.st_mode)) { w->last_error = 3; return 0; }
    snprintf(g_cwd, sizeof(g_cwd), "%s", rel);
    return 1;
}
FN(f_SetCurrentDirectoryA) { return set_cwd(w, a[0], 0); }
FN(f_SetCurrentDirectoryW) { return set_cwd(w, a[0], 1); }
static uint32_t full_path(qwin *w, uint32_t *a, int wide)
{
    char win[600], rel[1024], b[1100];
    uint32_t r;
    init_root(w);
    rd_path(w, a[0], wide, win, sizeof(win));
    win_rel(win, rel, sizeof(rel));
    full_of(rel, b, sizeof(b));
    r = put_str(w, a[2], a[1], b, wide);
    if (a[3] && r < a[1]) {                           /* lpFilePart */
        const char *sl = strrchr(b, '\\');
        WR32(a[3], a[2] + (uint32_t)((sl ? sl + 1 : b) - b) * (wide ? 2u : 1u));
    }
    return r;
}
FN(f_GetFullPathNameA) { return full_path(w, a, 0); }
FN(f_GetFullPathNameW) { return full_path(w, a, 1); }

/* drives: C: = program directory (fixed), D: = the same directory as a CD-ROM drive */
static int drive_of(qwin *w, uint32_t p, int wide)
{
    char b[8];
    if (!p) return 'C';
    rd_path(w, p, wide, b, sizeof(b));
    return toupper((unsigned char)b[0]);
}
FN(f_GetDriveTypeA) { int d = drive_of(w, a[0], 0); return d == 'C' ? 3u : d == 'D' ? 5u : 1u; }
FN(f_GetDriveTypeW) { int d = drive_of(w, a[0], 1); return d == 'C' ? 3u : d == 'D' ? 5u : 1u; }
FN(f_GetLogicalDrives) { UNUSED; return 0x0Cu; }
FN(f_GetLogicalDriveStringsA) {
    static const char s[] = "C:\\\0D:\\\0";
    uint32_t i;
    UNUSED;
    if (a[0] < sizeof(s)) return sizeof(s);
    for (i = 0; i < sizeof(s); i++) x86_wr8(C, a[1] + i, (uint8_t)s[i]);
    return sizeof(s) - 1;
}
FN(f_GetVolumeInformationA) {
    const char *label = getenv("QRX_CDLABEL");
    int d = drive_of(w, a[0], 0);
    if (!label) label = d == 'D' ? "QRXCD" : "QRX";
    if (a[1] && a[2]) put_str(w, a[1], a[2], label, 0);
    if (a[3]) WR32(a[3], 0x51525831u);
    if (a[4]) WR32(a[4], 255);
    if (a[5]) WR32(a[5], 0);
    if (a[6] && a[7]) put_str(w, a[6], a[7], d == 'D' ? "CDFS" : "FAT", 0);
    return 1;
}
FN(f_GetDiskFreeSpaceA) { UNUSED; if (a[1]) WR32(a[1], 8); if (a[2]) WR32(a[2], 512); if (a[3]) WR32(a[3], 200000); if (a[4]) WR32(a[4], 400000); return 1; }
/* As on Windows 95: C:\WINDOWS\TEMP\, made when asked for (Earthworm Jim's loader copies the game
   there and starts it; GetTempPathW gives the same folder) */
FN(f_GetTempPathA) {
    char h[1200];
    init_root(w);
    map_path(w, "C:\\WINDOWS", h, sizeof(h)); mkdir(h, 0777);
    map_path(w, "C:\\WINDOWS\\TEMP", h, sizeof(h)); mkdir(h, 0777);
    return put_str(w, a[1], a[0], "C:\\WINDOWS\\TEMP\\", 0);
}

/* FindFirstFile / FindNextFile */
static int wild(const char *p, const char *s)
{
    if (!strcmp(p, "*.*") || !strcmp(p, "*")) return 1;
    for (; *p; p++, s++) {
        if (*p == '*') { for (p++; ; s++) { if (wild(p, s)) return 1; if (!*s) return 0; } }
        if (!*s) return *p == '.' && p[1] == '*' && !p[2] ? 1 : 0;
        if (*p != '?' && tolower((unsigned char)*p) != tolower((unsigned char)*s)) return 0;
    }
    return !*s;
}
static int find_next(qwin *w, qfile *f, uint32_t out)
{
    struct dirent *e;
    while ((e = readdir(f->d))) {
        char full[1400];
        struct stat st;
        uint32_t i, n;
        if (!wild(f->pat, e->d_name)) continue;
        snprintf(full, sizeof(full), "%s/%s", f->dir, e->d_name);
        memset(&st, 0, sizeof(st));
        stat(full, &st);
        for (i = 0; i < 44; i += 4) WR32(out + i, 0);
        WR32(out, S_ISDIR(st.st_mode) ? 0x10u : 0x80u);
        {   /* creation, last access, last write: the CRT's _stat (Age of Empires' setup) passes
               them to localtime, which fails on 1601 and the caller crashes */
            uint64_t t[3];
            int k;
            t[0] = ft_of(st.st_ctime); t[1] = ft_of(st.st_atime); t[2] = ft_of(st.st_mtime);
            for (k = 0; k < 3; k++) { WR32(out + 4 + k * 8, (uint32_t)t[k]); WR32(out + 8 + k * 8, (uint32_t)(t[k] >> 32)); }
        }
        WR32(out + 32, (uint32_t)st.st_size);
        n = (uint32_t)strlen(e->d_name);
        if (n > 259) n = 259;
        for (i = 0; i <= n; i++) {
            uint8_t ch = i < n ? (uint8_t)e->d_name[i] : 0;
            if (f->wide) x86_wr16(C, out + 44 + i * 2, ch); else x86_wr8(C, out + 44 + i, ch);
        }
        if (f->wide) x86_wr16(C, out + 44 + 520, 0); else x86_wr8(C, out + 44 + 260, 0);
        return 1;
    }
    return 0;
}
static uint32_t find_first(qwin *w, uint32_t pat, uint32_t out, int wide)
{
    char win[600], rel[1024], host[1200], *sl;
    int i = slot_new(QF_FIND);
    qfile *f;
    if (i < 0) return INVALID_HANDLE;
    f = &g_f[i];
    f->wide = wide;
    init_root(w);
    rd_path(w, pat, wide, win, sizeof(win));
    win_rel(win, rel, sizeof(rel));
    if (!strpbrk(rel, "*?")) {
        /* one file: resolve all of it, so that of two spellings of a folder the one that
           holds the file is taken (NFS II's FEData and Fedata) */
        char *hs;
        host_path(rel, host, sizeof(host));
        hs = strrchr(host, '/');
        sl = strrchr(rel, '/');
        snprintf(f->pat, sizeof(f->pat), "%s", hs ? hs + 1 : (sl ? sl + 1 : rel));
        if (hs) *hs = 0; else if (sl) { *sl = 0; host_path(rel, host, sizeof(host)); } else host_path("", host, sizeof(host));
    } else {
        sl = strrchr(rel, '/');
        snprintf(f->pat, sizeof(f->pat), "%s", sl ? sl + 1 : rel);
        if (sl) *sl = 0; else rel[0] = 0;
        host_path(rel, host, sizeof(host));
    }
    snprintf(f->dir, sizeof(f->dir), "%s", host);
    f->d = opendir(host);
    if (!f->d || !find_next(w, f, out)) { if (f->d) closedir(f->d); f->type = QF_FREE; w->last_error = 2; return INVALID_HANDLE; }
    return handle_of(i);
}
FN(f_FindFirstFileA) { return find_first(w, a[0], a[1], 0); }
FN(f_FindFirstFileW) { return find_first(w, a[0], a[1], 1); }
FN(f_FindNextFileA) { qfile *f = by_handle(a[0], QF_FIND); if (!f || !find_next(w, f, a[1])) { w->last_error = 18; return 0; } return 1; }
FN(f_FindClose) { return qw_file_close(w, a[0]); }

/* --------------------------------------------------------------- msvcrt streams */
/* The guest FILE's _flag (offset 12) follows the stream: _IOREAD 1, _IOWRT 2, _IORW 0x80 from
 * the mode, _IOEOF 0x10 once a read ran out. Programs built with the C runtime's macros test
 * it directly instead of calling feof (Weird Worlds' ini reader). */
static void set_eof(qwin *w, qfile *f, int on)
{
    f->eof = on;
    if (f->gfile) WR32(f->gfile + 12, (x86_rd32(C, f->gfile + 12) & ~0x10u) | (on ? 0x10u : 0));
}
static qfile *stream(uint32_t gfile)
{
    int i;
    if (!gfile) return NULL;
    for (i = 0; i < QF_MAX; i++) if (g_f[i].type == QF_FILE && g_f[i].gfile == gfile) return &g_f[i];
    return NULL;
}
static uint32_t do_fopen(qwin *w, const char *win, const char *mode)
{
    char host[1200], m[8];
    int i, k = 0;
    const char *p;
    FILE *fp;
    map_path(w, win, host, sizeof(host));
    for (p = mode; *p && k < 6; p++) if (*p != 't' && *p != 'b') m[k++] = *p;
    m[k++] = 'b'; m[k] = 0;
    fp = fopen(host, m);
    if (!fp) { if (w->verbose) qw_log(w, "fopen(%s, %s) -> %s: failed", win, mode, host); return 0; }
    i = slot_new(QF_FILE);
    if (i < 0) { fclose(fp); return 0; }
    g_f[i].f = fp;
    g_f[i].text = !strchr(mode, 'b');
    /* The guest FILE: its fields are not used, but MinGW's C runtime locks a stream outside its
     * own _iob table through the CRITICAL_SECTION that follows the 32-byte FILE (_FILEX), so
     * that comes with it, zeroed (no owner). Without it fprintf waited in EnterCriticalSection
     * on whatever the next allocation left there (a window's data in the AROS guest). */
    g_f[i].gfile = qw_alloc(w, 32 + 24);
    if (g_f[i].gfile) {
        uint32_t k; for (k = 0; k < 32 + 24; k += 4) WR32(g_f[i].gfile + k, 0);
        WR32(g_f[i].gfile + 12, strchr(mode, '+') ? 0x80u : mode[0] == 'r' ? 1u : 2u);
    }
    if (w->verbose) qw_log(w, "fopen(%s, %s) -> %s", win, mode, host);
    return g_f[i].gfile;
}
FN(f_fopen) { char n[600], m[16]; qw_rd_str(w, a[0], n, sizeof(n)); qw_rd_str(w, a[1], m, sizeof(m)); return do_fopen(w, n, m); }
FN(f_wfopen) { char n[600], m[16]; rd_path(w, a[0], 1, n, sizeof(n)); rd_path(w, a[1], 1, m, sizeof(m)); return do_fopen(w, n, m); }
FN(f_fclose) {
    qfile *f = stream(a[0]);
    if (!f) return 0;
    fclose(f->f);
    qw_free(w, f->gfile);
    f->type = QF_FREE;
    return 0;
}
FN(f_fread) {
    qfile *f = stream(a[3]);
    uint32_t total = a[1] * a[2], n = 0;
    uint8_t buf[4096];
    if (!f || !a[1]) return 0;
    while (n < total) {
        uint32_t chunk = total - n < sizeof(buf) ? total - n : (uint32_t)sizeof(buf);
        size_t got = fread(buf, 1, chunk, f->f);
        if (got) x86_write_mem(C, a[0] + n, buf, (uint32_t)got);
        n += (uint32_t)got;
        if (got < chunk) { set_eof(w, f, 1); break; }
    }
    return n / a[1];
}
FN(f_fseek) { qfile *f = stream(a[0]); UNUSED; if (!f) return 0xFFFFFFFFu; set_eof(w, f, 0); return fseek(f->f, (long)(int32_t)a[1], a[2] == 1 ? SEEK_CUR : a[2] == 2 ? SEEK_END : SEEK_SET) ? 0xFFFFFFFFu : 0; }
FN(f_ftell) { qfile *f = stream(a[0]); UNUSED; return f ? (uint32_t)ftell(f->f) : 0xFFFFFFFFu; }
FN(f_rewind) { qfile *f = stream(a[0]); UNUSED; if (f) { rewind(f->f); set_eof(w, f, 0); } return 0; }
FN(f_feof) { qfile *f = stream(a[0]); UNUSED; return f ? (uint32_t)(f->eof || feof(f->f)) : 0; }
FN(f_ferror) { qfile *f = stream(a[0]); UNUSED; return f ? (uint32_t)ferror(f->f) : 0; }
FN(f_clearerr) { qfile *f = stream(a[0]); UNUSED; if (f) { clearerr(f->f); set_eof(w, f, 0); } return 0; }
static int s_getc(qwin *w, qfile *f)
{
    int ch = fgetc(f->f);
    if (ch == '\r' && f->text) { int n = fgetc(f->f); if (n == '\n') ch = '\n'; else if (n != EOF) ungetc(n, f->f); }
    if (ch == EOF) set_eof(w, f, 1);
    return ch;
}
FN(f_fgetc) { qfile *f = stream(a[0]); UNUSED; if (!f) return 0xFFFFFFFFu; return (uint32_t)s_getc(w, f); }
FN(f_ungetc) { qfile *f = stream(a[1]); UNUSED; if (!f || (int32_t)a[0] == -1) return 0xFFFFFFFFu; set_eof(w, f, 0); return (uint32_t)ungetc((int)(a[0] & 0xFF), f->f); }
FN(f_fgets) {
    qfile *f = stream(a[2]);
    uint32_t i = 0;
    int ch = 0;
    if (!f || (int32_t)a[1] <= 0) return 0;
    while (i + 1 < a[1]) {
        ch = s_getc(w, f);
        if (ch == EOF) break;
        x86_wr8(C, a[0] + i++, (uint8_t)ch);
        if (ch == '\n') break;
    }
    x86_wr8(C, a[0] + i, 0);
    return (i == 0 && ch == EOF) ? 0 : a[0];
}
FN(f_fputs) { qfile *f = stream(a[1]); char b[4096]; qw_rd_str(w, a[0], b, sizeof(b)); fputs(b, f ? f->f : (a[1] ? stderr : stdout)); return 0; }
FN(f_setvbuf) { UNUSED; return 0; }
FN(f_fileno) { int i; UNUSED; for (i = 0; i < QF_MAX; i++) if (g_f[i].type == QF_FILE && g_f[i].gfile == a[0]) return (uint32_t)(i + 3); return 1; }

/* low-level descriptors: fd = slot + 3 (0..2 are the console) */
static qfile *fdf(uint32_t fd) { uint32_t i = fd - 3; return (fd >= 3 && i < QF_MAX && g_f[i].type == QF_FILE) ? &g_f[i] : NULL; }
static uint32_t do_open(qwin *w, const char *win, uint32_t flags)
{
    char host[1200];
    const char *m;
    struct stat st;
    int i, exists;
    FILE *fp;
    map_path(w, win, host, sizeof(host));
    exists = stat(host, &st) == 0;
    if ((flags & 0x0500u) == 0x0500u && exists) return 0xFFFFFFFFu;            /* O_CREAT|O_EXCL */
    if ((flags & 0x0200u) || (!exists && (flags & 0x0100u))) m = (flags & 3) == 0 ? "w+b" : "w+b";   /* O_TRUNC / create */
    else if (!exists) return 0xFFFFFFFFu;
    else m = (flags & 3) == 0 ? "rb" : "r+b";
    fp = fopen(host, m);
    if (!fp) return 0xFFFFFFFFu;
    if (flags & 8) fseek(fp, 0, SEEK_END);                                     /* O_APPEND */
    i = slot_new(QF_FILE);
    if (i < 0) { fclose(fp); return 0xFFFFFFFFu; }
    g_f[i].f = fp;
    return (uint32_t)(i + 3);
}
FN(f_open) { char n[600]; qw_rd_str(w, a[0], n, sizeof(n)); return do_open(w, n, a[1]); }
FN(f_wopen) { char n[600]; rd_path(w, a[0], 1, n, sizeof(n)); return do_open(w, n, a[1]); }
/* CRT descriptors are file slots + 3 (0-2 are the standard streams), handles QF_HBASE + slot * 4 */
FN(f_open_osfhandle) {
    uint32_t i = (a[0] - QF_HBASE) / 4u;
    (void)w;
    if (a[0] < QF_HBASE || (a[0] & 3u) || i >= QF_MAX || g_f[i].type != QF_FILE) return 0xFFFFFFFFu;
    return i + 3u;
}
FN(f_get_osfhandle) {
    (void)w;
    if (a[0] < 3) return 0xFFFFFFF6u - a[0];              /* STD_INPUT/OUTPUT/ERROR_HANDLE */
    return fdf(a[0]) ? handle_of((int)(a[0] - 3)) : 0xFFFFFFFFu;
}
FN(f_read) {
    qfile *f = fdf(a[0]);
    uint8_t buf[4096];
    uint32_t n = 0;
    if (!f) return 0xFFFFFFFFu;
    while (n < a[2]) {
        uint32_t chunk = a[2] - n < sizeof(buf) ? a[2] - n : (uint32_t)sizeof(buf);
        size_t got = fread(buf, 1, chunk, f->f);
        if (got) x86_write_mem(C, a[1] + n, buf, (uint32_t)got);
        n += (uint32_t)got;
        if (got < chunk) break;
    }
    return n;
}
FN(f_write) {
    qfile *f = fdf(a[0]);
    uint32_t i;
    for (i = 0; i < a[2]; i++) fputc(x86_rd8(C, a[1] + i), f ? f->f : (a[0] == 2 ? stderr : stdout));
    return a[2];
}
FN(f_close) { qfile *f = fdf(a[0]); UNUSED; if (!f) return 0xFFFFFFFFu; fclose(f->f); f->type = QF_FREE; return 0; }
FN(f_lseek) { qfile *f = fdf(a[0]); UNUSED; if (!f) return 0xFFFFFFFFu; if (fseek(f->f, (long)(int32_t)a[1], a[2] == 1 ? SEEK_CUR : a[2] == 2 ? SEEK_END : SEEK_SET)) return 0xFFFFFFFFu; return (uint32_t)ftell(f->f); }
FN(f_commit) { qfile *f = fdf(a[0]); UNUSED; if (!f) return 0xFFFFFFFFu; fflush(f->f); return 0; }
FN(f_chsize) { qfile *f = fdf(a[0]); UNUSED; if (!f) return 0xFFFFFFFFu; fflush(f->f); return ftruncate(fileno(f->f), (off_t)a[1]) == 0 ? 0 : 0xFFFFFFFFu; }
FN(f_chmod) { char n[600], host[1200]; struct stat st; qw_rd_str(w, a[0], n, sizeof(n)); map_path(w, n, host, sizeof(host)); return stat(host, &st) == 0 ? 0 : 0xFFFFFFFFu; }
FN(f_utime) { char n[600], host[1200]; struct stat st; qw_rd_str(w, a[0], n, sizeof(n)); map_path(w, n, host, sizeof(host)); return stat(host, &st) == 0 ? 0 : 0xFFFFFFFFu; }
/* _getdiskfree(drive, struct _diskfree_t {total, avail, sectors per cluster, bytes per sector}): 2 GB, 1 GB free */
FN(f_getdiskfree) { UNUSED; if (!a[1]) return 22; WR32(a[1], 0x80000u); WR32(a[1] + 4, 0x40000u); WR32(a[1] + 8, 8); WR32(a[1] + 12, 512); return 0; }
/* _ftime(struct _timeb {time_t time; unsigned short millitm; short timezone, dstflag}) */
FN(f_ftime) { struct timeval tv; UNUSED; gettimeofday(&tv, NULL); if (a[0]) { WR32(a[0], (uint32_t)tv.tv_sec); x86_wr16(&w->cpu, a[0] + 4, (uint16_t)(tv.tv_usec / 1000)); x86_wr16(&w->cpu, a[0] + 6, 0); x86_wr16(&w->cpu, a[0] + 8, 0); } return 0; }
FN(f_tell) { qfile *f = fdf(a[0]); UNUSED; return f ? (uint32_t)ftell(f->f) : 0xFFFFFFFFu; }
FN(f_eof) { qfile *f = fdf(a[0]); long cur, end; UNUSED; if (!f) return 0xFFFFFFFFu; cur = ftell(f->f); fseek(f->f, 0, SEEK_END); end = ftell(f->f); fseek(f->f, cur, SEEK_SET); return cur >= end; }
FN(f_filelength) { qfile *f = fdf(a[0]); long cur, end; UNUSED; if (!f) return 0xFFFFFFFFu; cur = ftell(f->f); fseek(f->f, 0, SEEK_END); end = ftell(f->f); fseek(f->f, cur, SEEK_SET); return (uint32_t)end; }
FN(f_access) { char n[600], host[1200]; struct stat st; qw_rd_str(w, a[0], n, sizeof(n)); map_path(w, n, host, sizeof(host)); return stat(host, &st) == 0 ? 0 : 0xFFFFFFFFu; }
FN(f_remove) { return del_file(w, a[0], 0) ? 0 : 0xFFFFFFFFu; }
FN(f_rename) { uint32_t b[2]; b[0] = a[0]; b[1] = a[1]; return f_MoveFileA(w, b) ? 0 : 0xFFFFFFFFu; }
FN(f_rmdir) { return f_RemoveDirectoryA(w, a) ? 0 : 0xFFFFFFFFu; }
FN(f_mkdir) { return mk_dir(w, a[0], 0) ? 0 : 0xFFFFFFFFu; }
FN(f_chdir) { return set_cwd(w, a[0], 0) ? 0 : 0xFFFFFFFFu; }
FN(f_getcwd) {
    char b[600];
    init_root(w);
    full_of(g_cwd, b, sizeof(b));
    if (!a[0]) { uint32_t g = qw_alloc(w, (uint32_t)strlen(b) + 1); put_str(w, g, (uint32_t)strlen(b) + 1, b, 0); return g; }
    return put_str(w, a[0], a[1], b, 0) < a[1] ? a[0] : 0;
}
/* struct _stat (32-bit time): dev 0, ino 4, mode 6, nlink 8, uid 10, gid 12, rdev 16, size 20, atime 24, mtime 28, ctime 32 */
FN(f_stat) {
    char n[600], host[1200];
    struct stat st;
    uint32_t i;
    qw_rd_str(w, a[0], n, sizeof(n));
    map_path(w, n, host, sizeof(host));
    if (stat(host, &st)) return 0xFFFFFFFFu;
    for (i = 0; i < 36; i += 4) WR32(a[1] + i, 0);
    x86_wr16(C, a[1] + 6, S_ISDIR(st.st_mode) ? 0x41FFu : 0x81B6u);
    x86_wr16(C, a[1] + 8, 1);
    WR32(a[1] + 20, (uint32_t)st.st_size);
    WR32(a[1] + 24, (uint32_t)st.st_mtime); WR32(a[1] + 28, (uint32_t)st.st_mtime); WR32(a[1] + 32, (uint32_t)st.st_mtime);
    return 0;
}
/* struct _stati64: mode 6, nlink 8, size 24 (64-bit), atime 32, mtime 36, ctime 40 */
static void fill_stati64(qwin *w, uint32_t out, const struct stat *st)
{
    uint32_t i;
    for (i = 0; i < 48; i += 4) WR32(out + i, 0);
    x86_wr16(C, out + 6, S_ISDIR(st->st_mode) ? 0x41FFu : 0x81B6u);
    x86_wr16(C, out + 8, 1);
    WR32(out + 24, (uint32_t)st->st_size);
    WR32(out + 28, (uint32_t)((uint64_t)st->st_size >> 32));
    WR32(out + 32, (uint32_t)st->st_mtime); WR32(out + 36, (uint32_t)st->st_mtime); WR32(out + 40, (uint32_t)st->st_mtime);
}
FN(f_stati64) {
    char n[600], host[1200];
    struct stat st;
    qw_rd_str(w, a[0], n, sizeof(n));
    map_path(w, n, host, sizeof(host));
    if (stat(host, &st)) return 0xFFFFFFFFu;
    fill_stati64(w, a[1], &st);
    return 0;
}
FN(f_fstati64) {
    qfile *f = fdf(a[0]);
    struct stat st;
    if (!f || fstat(fileno(f->f), &st)) return 0xFFFFFFFFu;
    fill_stati64(w, a[1], &st);
    return 0;
}
/* _findfirst: struct _finddata_t: attrib 0, time_create 4, time_access 8, time_write 12, size 16, name 20 */
static int fd_conv(qwin *w, uint32_t tmp, uint32_t out)
{
    uint32_t i;
    WR32(out, RD32(tmp) & 0x10u ? 0x10u : 0x20u);
    WR32(out + 4, 0); WR32(out + 8, 0); WR32(out + 12, 0);
    WR32(out + 16, RD32(tmp + 32));
    for (i = 0; i < 260; i++) { uint8_t ch = x86_rd8(C, tmp + 44 + i); x86_wr8(C, out + 20 + i, ch); if (!ch) break; }
    return 1;
}
FN(f_findfirst) {
    uint32_t tmp = qw_alloc(w, 320), h = find_first(w, a[0], tmp, 0);
    if (h != INVALID_HANDLE) fd_conv(w, tmp, a[1]);
    qw_free(w, tmp);
    return h;
}
FN(f_findnext) {
    uint32_t tmp = qw_alloc(w, 320), r = 0xFFFFFFFFu;
    qfile *f = by_handle(a[0], QF_FIND);
    if (f && find_next(w, f, tmp)) { fd_conv(w, tmp, a[1]); r = 0; }
    qw_free(w, tmp);
    return r;
}
FN(f_findclose) { return qw_file_close(w, a[0]) ? 0 : 0xFFFFFFFFu; }

#define K(n, f, c) { "kernel32", n, c, f }
#define M(n, f) { "msvcrt", n, -1, f }
const qhle qw_files[] = {
    K("CreateFileA", f_CreateFileA, 7), K("CreateFileW", f_CreateFileW, 7), K("ReadFile", f_ReadFile, 5), K("WriteFile", f_WriteFile, 5),
    K("SetFilePointer", f_SetFilePointer, 4), K("GetFileSize", f_GetFileSize, 2), K("GetFileType", f_GetFileType, 1),
    K("FlushFileBuffers", f_FlushFileBuffers, 1), K("SetEndOfFile", f_SetEndOfFile, 1), K("GetFileTime", f_GetFileTime, 4), K("SetFileTime", f_SetFileTime, 4),
    K("SearchPathA", f_SearchPathA, 6),
    K("GetFileAttributesA", f_GetFileAttributesA, 1), K("GetFileAttributesW", f_GetFileAttributesW, 1), K("SetFileAttributesA", f_SetFileAttributesA, 2),
    K("DeleteFileA", f_DeleteFileA, 1), K("DeleteFileW", f_DeleteFileW, 1), K("CreateDirectoryA", f_CreateDirectoryA, 2),
    K("CreateDirectoryW", f_CreateDirectoryW, 2), K("RemoveDirectoryA", f_RemoveDirectoryA, 1), K("MoveFileA", f_MoveFileA, 2),
    K("MoveFileW", f_MoveFileW, 2), K("MoveFileExA", f_MoveFileExA, 3), K("MoveFileExW", f_MoveFileExW, 3),
    K("CopyFileA", f_CopyFileA, 3), K("CopyFileW", f_CopyFileW, 3), K("RemoveDirectoryW", f_RemoveDirectoryW, 1),
    K("GetFileAttributesExA", f_GetFileAttributesExA, 3), K("GetFileAttributesExW", f_GetFileAttributesExW, 3), K("SetFileAttributesW", f_SetFileAttributesW, 2),
    K("GetCurrentDirectoryA", f_GetCurrentDirectoryA, 2), K("GetCurrentDirectoryW", f_GetCurrentDirectoryW, 2),
    K("SetCurrentDirectoryA", f_SetCurrentDirectoryA, 1), K("SetCurrentDirectoryW", f_SetCurrentDirectoryW, 1),
    K("GetFullPathNameA", f_GetFullPathNameA, 4), K("GetFullPathNameW", f_GetFullPathNameW, 4),
    K("GetDriveTypeA", f_GetDriveTypeA, 1), K("GetDriveTypeW", f_GetDriveTypeW, 1), K("GetLogicalDrives", f_GetLogicalDrives, 0),
    K("GetLogicalDriveStringsA", f_GetLogicalDriveStringsA, 2), K("GetVolumeInformationA", f_GetVolumeInformationA, 8),
    K("GetDiskFreeSpaceA", f_GetDiskFreeSpaceA, 5), K("GetTempPathA", f_GetTempPathA, 2),
    K("FindFirstFileA", f_FindFirstFileA, 2), K("FindFirstFileW", f_FindFirstFileW, 2), K("FindNextFileA", f_FindNextFileA, 2),
    K("FindNextFileW", f_FindNextFileA, 2), K("FindClose", f_FindClose, 1),
    K("CreateNamedPipeW", f_CreateNamedPipeW, 8), K("CreateNamedPipeA", f_CreateNamedPipeA, 8),
    K("ConnectNamedPipe", f_ConnectNamedPipe, 2), K("DisconnectNamedPipe", f_DisconnectNamedPipe, 1),
    K("WaitNamedPipeW", f_WaitNamedPipeW, 2), K("WaitNamedPipeA", f_WaitNamedPipeA, 2),
    { "ntdll", "NtReadFile", 9, nt_NtReadFile }, { "ntdll", "NtWriteFile", 9, nt_NtWriteFile }, { "ntdll", "NtFsControlFile", 10, nt_NtFsControlFile },
    { "ntdll", "NtCancelIoFile", 2, nt_NtCancelIoFile }, { "ntdll", "NtCancelIoFileEx", 3, nt_NtCancelIoFileEx }, K("CancelIo", k_CancelIo, 1),
    K("PeekNamedPipe", f_PeekNamedPipe, 6), K("SetNamedPipeHandleState", f_SetNamedPipeHandleState, 4),
    M("fopen", f_fopen), M("_wfopen", f_wfopen), M("fclose", f_fclose), M("fread", f_fread), M("fseek", f_fseek), M("ftell", f_ftell),
    M("rewind", f_rewind), M("feof", f_feof), M("ferror", f_ferror), M("clearerr", f_clearerr), M("fgetc", f_fgetc), M("getc", f_fgetc),
    M("ungetc", f_ungetc), M("fgets", f_fgets), M("fputs", f_fputs), M("setvbuf", f_setvbuf), M("_fileno", f_fileno),
    M("_open", f_open), M("_sopen", f_open), M("_commit", f_commit), M("_chsize", f_chsize), M("_chmod", f_chmod), M("_wchmod", f_chmod), M("_utime", f_utime), M("_getdiskfree", f_getdiskfree), M("_ftime", f_ftime), M("_wsopen", f_wopen), M("_open_osfhandle", f_open_osfhandle), M("_get_osfhandle", f_get_osfhandle), M("_wopen", f_wopen), M("_read", f_read), M("_write", f_write), M("_close", f_close), M("_lseek", f_lseek),
    M("_tell", f_tell), M("_eof", f_eof), M("_filelength", f_filelength), M("_access", f_access), M("remove", f_remove),
    M("_unlink", f_remove), M("rename", f_rename), M("_mkdir", f_mkdir), M("_rmdir", f_rmdir), M("_chdir", f_chdir), M("_getcwd", f_getcwd),
    M("_stati64", f_stati64), M("_fstati64", f_fstati64),
    M("_stat", f_stat), M("_findfirst", f_findfirst), M("_findnext", f_findnext), M("_findclose", f_findclose),
    { NULL, NULL, 0, NULL }
};
