/*
 * QRXMorphOS: dos.library on top of the host's C library.
 *
 * Amiga paths are translated to host paths: "PROGDIR:" is the directory of
 * the executable, an assign or volume name ("SYS:", "T:", ...) maps to a host
 * directory given with qrx_mos_assign(), and anything else is resolved
 * relative to the current directory.  A leading '/' means "parent".  On QRX
 * OS One (AROS) the same rules apply, so MorphOS volume names can be
 * redirected per program while ordinary AROS paths keep working.
 *
 * File handles and locks are guest structures (struct FileHandle, struct
 * FileLock); BPTRs to them are handed to the program and the host state is
 * kept in tables indexed from the structure.
 */
#include "qrx_mos.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#ifdef __AROS__
#include <proto/dos.h>
#include <dos/dostags.h>
#endif

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define MEMF_CLEAR (1u << 16)

#define MODE_READWRITE 1004
#define MODE_OLDFILE 1005
#define MODE_NEWFILE 1006
#define DOSTRUE 0xFFFFFFFFu

#define ERROR_NO_FREE_STORE 103
#define ERROR_BAD_TEMPLATE 114
#define ERROR_BAD_NUMBER 115
#define ERROR_REQUIRED_ARG_MISSING 116
#define ERROR_KEY_NEEDS_ARG 117
#define ERROR_TOO_MANY_ARGS 118
#define ERROR_LINE_TOO_LONG 120
#define ERROR_OBJECT_IN_USE 202
#define ERROR_OBJECT_EXISTS 203
#define ERROR_DIR_NOT_FOUND 204
#define ERROR_OBJECT_NOT_FOUND 205
#define ERROR_ACTION_NOT_KNOWN 209
#define ERROR_INVALID_COMPONENT_NAME 210
#define ERROR_OBJECT_WRONG_TYPE 212
#define ERROR_DIRECTORY_NOT_EMPTY 216
#define ERROR_SEEK_ERROR 219
#define ERROR_DISK_FULL 221
#define ERROR_WRITE_PROTECTED 223
#define ERROR_NO_MORE_ENTRIES 232
#define ERROR_NOT_IMPLEMENTED 236
#define ERROR_BREAK 304

static uint32_t set_err(qrx_mos_t *m, uint32_t e)
{
    m->io_err = e;
    WR32(m->process + 148, e); /* pr_Result2 */
    return e;
}

static uint32_t errno_to_dos(int e)
{
    switch (e) {
    case ENOENT: return ERROR_OBJECT_NOT_FOUND;
    case EEXIST: return ERROR_OBJECT_EXISTS;
    case ENOTDIR: return ERROR_OBJECT_WRONG_TYPE;
    case EISDIR: return ERROR_OBJECT_WRONG_TYPE;
    case ENOTEMPTY: return ERROR_DIRECTORY_NOT_EMPTY;
    case EACCES: case EPERM: case EROFS: return ERROR_WRITE_PROTECTED;
    case ENOMEM: return ERROR_NO_FREE_STORE;
    case EBUSY: return ERROR_OBJECT_IN_USE;
    default: return ERROR_ACTION_NOT_KNOWN;
    }
}

/* ------------------------------------------------------------ path mapping */

static const char *lock_path(qrx_mos_t *m, uint32_t bptr);

static void join(char *out, size_t size, const char *dir, const char *rest)
{
    size_t n;
    if (!dir[0]) {
        if (rest[0])
            snprintf(out, size, "%s", rest);
#ifdef __AROS__
        /* AROS' C library takes Amiga paths: "." would be a file of that
         * name; the current directory by its full name instead */
        else if (!getcwd(out, size))
            snprintf(out, size, "%s", "");
#else
        else
            snprintf(out, size, "%s", ".");
#endif
        return;
    }
    n = strlen(dir);
    if (!rest[0])
        snprintf(out, size, "%s", dir);
    else if (dir[n - 1] == '/' || dir[n - 1] == ':')
        snprintf(out, size, "%s%s", dir, rest);
    else
        snprintf(out, size, "%s/%s", dir, rest);
}

/* The host name of the current directory ("." here, the full Amiga path on AROS) */
static const char *cwd_host(void)
{
    static char buf[QRX_MOS_PATH];
    join(buf, sizeof(buf), "", "");
    return buf;
}

/* Amiga relative path ("a/b", "/x", "//y") onto a host directory. */
static void apply_relative(char *out, size_t size, const char *base,
                           const char *rel)
{
    char tmp[QRX_MOS_PATH * 2];
    size_t o = 0;
#ifdef __AROS__
    /* AROS paths are Amiga paths: "/" and "//" already mean the parent */
    join(out, size, base, rel);
    return;
#endif
    while (*rel == '/') { /* each leading '/' goes up one level */
        if (o + 3 < sizeof(tmp)) {
            memcpy(tmp + o, "../", 3);
            o += 3;
        }
        rel++;
    }
    while (*rel && o + 1 < sizeof(tmp)) {
        if (rel[0] == '/' && rel[1] == '/') { /* "a//b": parent of a */
            if (o + 4 < sizeof(tmp)) {
                memcpy(tmp + o, "/../", 4);
                o += 4;
            }
            rel += 2;
            continue;
        }
        tmp[o++] = *rel++;
    }
    tmp[o] = 0;
    join(out, size, base, tmp);
}

static int host_path_(qrx_mos_t *m, const char *amiga, char *out, size_t size);
static int host_path_vol(qrx_mos_t *m, const char *amiga, const char *colon, char *out, size_t size);

#ifndef __AROS__
/* Amiga names are not case sensitive, the host's are: a name that does not exist as written is
 * looked up part by part in its directory ("PROGDIR:data/gfx" finds "Data/gfx"). A part that
 * is not there stays as written (a file about to be made). */
static void case_fix(char *path)
{
    struct stat st;
    char *p;
    if (!path[0] || stat(path, &st) == 0)
        return;
    p = path[0] == '/' ? path + 1 : path;
    for (;;) {
        char *slash = strchr(p, '/'), save = 0;
        if (slash) {
            save = *slash;
            *slash = 0;
        }
        if (*p && stat(path, &st) != 0) {
            DIR *d;
            struct dirent *e;
            char c = 0;
            if (p > path) {
                c = p[-1];
                p[-1] = 0;
            }
            d = opendir(p > path ? (path[0] ? path : "/") : ".");
            if (p > path)
                p[-1] = c;
            if (d) {
                while ((e = readdir(d)) != NULL)
                    if (!strcasecmp(e->d_name, p) && strlen(e->d_name) == strlen(p)) {
                        memcpy(p, e->d_name, strlen(p));
                        break;
                    }
                closedir(d);
            }
        }
        if (!slash)
            break;
        *slash = save;
        p = slash + 1;
    }
}
#endif

#ifdef __AROS__
/* Unix "." and ".." components in an Amiga path (clib4 stats "dir/.." when it opens a
 * directory; fontconfig found no fonts at all when that failed): AROS takes them as names.
 * "a/b/../c" becomes "a/c", "VOL:dir/.." "VOL:", a leading ".." the Amiga parent "/". */
static void unix_dots(char *p)
{
    char *start = strchr(p, ':'), buf[QRX_MOS_PATH * 2], *comp[256], *r;
    size_t n = 0, i, o = 0;
    int dots = 0;
    start = start ? start + 1 : p;
    if (strlen(start) >= sizeof(buf))
        return;
    strcpy(buf, start);
    for (r = buf;;) {           /* split at '/'; an empty part is an Amiga parent ("a//b") */
        char *e = strchr(r, '/');
        if (e)
            *e = 0;
        if (!strcmp(r, ".") || !strcmp(r, ".."))
            dots = 1;
        if (n < 256)
            comp[n++] = r;
        if (!e)
            break;
        r = e + 1;
    }
    if (!dots)
        return;
    if (n > 1 && !comp[n - 1][0])
        n--;                    /* "a/" */
    for (i = 0; i < n; i++) {
        if (!strcmp(comp[i], "."))
            continue;
        if (!strcmp(comp[i], "..")) {
            if (o && comp[o - 1][0])    /* comp[0..o) are the parts kept so far */
                o--;
            else
                comp[o++] = (char *)"";
            continue;
        }
        comp[o++] = comp[i];
    }
    r = start;
    for (i = 0; i < o; i++) {
        size_t l = strlen(comp[i]);
        if (i)
            *r++ = '/';
        memcpy(r, comp[i], l);
        r += l;
    }
    if (o == 1 && !comp[0][0])
        *r++ = '/';             /* just the parent */
    *r = 0;
}
#endif

static int host_path(qrx_mos_t *m, const char *amiga, char *out, size_t size)
{
    int r = host_path_(m, amiga, out, size);
#ifdef __AROS__
    if (r)
        unix_dots(out);
#endif
#ifndef __AROS__
    if (r)
        case_fix(out);
#endif
    /* the CA bundle of AmigaOS 4 (ENV:SYS/Certificates/ca-bundle.crt, DEVS:curl-ca-bundle.crt):
     * QRX OS One has none, but programs such as Odyssey ship their own next to the executable
     * (curl error 77 otherwise) */
    if (r && (!strcasecmp(amiga, "DEVS:curl-ca-bundle.crt") ||
              !strcasecmp(amiga, "ENV:SYS/Certificates/ca-bundle.crt"))) {
        struct stat st;
        char alt[QRX_MOS_PATH];
        if (stat(out, &st) != 0 && host_path_(m, "PROGDIR:curl-ca-bundle.crt", alt, sizeof(alt)) &&
            stat(alt, &st) == 0)
            snprintf(out, size, "%s", alt);
    }
    if (m->trace)
        qrx_mos_log(m, "  path \"%s\" -> \"%s\"", amiga, r ? out : "-");
    return r;
}

static int host_path_(qrx_mos_t *m, const char *amiga, char *out, size_t size)
{
    const char *colon = strchr(amiga, ':');

    /* Unix devices MorphOS programs open by name */
    if (strcmp(amiga, "/dev/urandom") == 0 || strcmp(amiga, "/dev/random") == 0 ||
        strcmp(amiga, "/dev/null") == 0) {
#ifdef __AROS__
        snprintf(out, size, "%s", strcmp(amiga, "/dev/null") == 0 ? "NIL:" : "RANDOM:");
#else
        snprintf(out, size, "%s", amiga);
#endif
        return 1;
    }
    /* "VOL:/name" is the parent's "name" in AmigaDOS (Resonance: "PROGDIR:/Shared/Piano").  Some
     * MorphOS programs build paths as dir + "/" + name and mean the drawer itself (BlueFox:
     * "PROGDIR:/icudt78b.dat"): that meaning is taken when the parent has no such entry. */
    if (colon && colon[1] == '/' && colon[2] != '/' && colon[2]) {
        size_t n = (size_t)(colon - amiga) + 1u;
        char fixed[QRX_MOS_PATH], chk[QRX_MOS_PATH * 2];
        struct stat st;
        if (host_path_vol(m, amiga, colon, out, size)) {
            snprintf(chk, sizeof(chk), "%s", out);
#ifdef __AROS__
            unix_dots(chk);
#else
            case_fix(chk);
#endif
            if (stat(chk, &st) == 0)
                return 1;
        }
        if (n + strlen(colon + 2) < sizeof(fixed)) {
            memcpy(fixed, amiga, n);
            strcpy(fixed + n, colon + 2);
            return host_path_vol(m, fixed, fixed + n - 1, out, size);
        }
    }
    return host_path_vol(m, amiga, colon, out, size);
}

/* host_path_() of a path with its volume part (colon: its ':' or NULL) */
static int host_path_vol(qrx_mos_t *m, const char *amiga, const char *colon, char *out, size_t size)
{
    char vol[64];
    uint32_t i;

    if (!colon) {
        const char *cwd = m->cur_dir ? lock_path(m, m->cur_dir) : "";
        apply_relative(out, size, cwd ? cwd : "", amiga);
        return 1;
    }
    if ((size_t)(colon - amiga) >= sizeof(vol))
        return 0;
    memcpy(vol, amiga, (size_t)(colon - amiga));
    vol[colon - amiga] = 0;
    for (i = 0; vol[i]; i++)
        vol[i] = (char)toupper((unsigned char)vol[i]);
    if (strcmp(vol, "PROGDIR") == 0) {
        apply_relative(out, size, m->progdir, colon + 1);
        return 1;
    }
    for (i = 0; i < m->nassigns; i++) {
        char up[32];
        uint32_t k;
        for (k = 0; m->assigns[i].name[k] && k + 1 < sizeof(up); k++)
            up[k] = (char)toupper((unsigned char)m->assigns[i].name[k]);
        up[k] = 0;
        if (strcmp(up, vol) == 0) {
            apply_relative(out, size, m->assigns[i].path, colon + 1);
            return 1;
        }
    }
    if (vol[0] == 0) { /* ":" is the root of the current volume */
        apply_relative(out, size, m->root[0] ? m->root : "/", colon + 1);
        return 1;
    }
#ifdef __AROS__
    /* the RAM: handler starts on first use, and only then is there a volume "Ram Disk"
     * (Image2PDF's tool types name "Ram Disk:") */
    {
        static int ram_up;
        if (!ram_up && strcmp(vol, "RAM DISK") == 0) {
            BPTR ram = Lock((CONST_STRPTR)"RAM:", SHARED_LOCK);
            if (ram)
                UnLock(ram);
            ram_up = 1;
        }
    }
    /* AmigaOS 4 and MorphOS keep TrueType fonts in FONTS:_TrueType and FONTS:_ttf, AROS in
     * FONTS:TrueType (Odyssey's fontconfig finds no "serif" otherwise and aborts): when the
     * drawer is not there, it is FONTS:TrueType (a system with FONTS:_ttf keeps its own) */
    if (strcmp(vol, "FONTS") == 0) {
        static signed char have[2] = { -1, -1 };   /* FONTS:_TrueType, FONTS:_ttf there? */
        const char *rest = colon + 1, *t = NULL;
        int k = -1;
        if (!strncasecmp(rest, "_TrueType", 9))
            t = rest + 9, k = 0;
        else if (!strncasecmp(rest, "_ttf", 4))
            t = rest + 4, k = 1;
        if (t && (!*t || *t == '/') && have[k] < 0) {
            BPTR l = Lock((CONST_STRPTR)(k ? "FONTS:_ttf" : "FONTS:_TrueType"), SHARED_LOCK);
            have[k] = l != 0;
            if (l)
                UnLock(l);
        }
        if (t && (!*t || *t == '/') && !have[k]) {
            snprintf(out, size, "FONTS:TrueType%s", t);
            return 1;
        }
    }
    /* On AROS every other volume name is real. */
    snprintf(out, size, "%s", amiga);
    return 1;
#else
    if (m->root[0]) {
        char dir[QRX_MOS_PATH + 64];
        snprintf(dir, sizeof(dir), "%s/%s", m->root, vol);
        apply_relative(out, size, dir, colon + 1);
        return 1;
    }
    return 0;
#endif
}

int qrx_mos_host_path(qrx_mos_t *m, const char *amiga, char *out, size_t size)
{
    return host_path(m, amiga, out, size);
}

/* ------------------------------------------------------------- handles */

static qrx_mos_file_t *fh_get(qrx_mos_t *m, uint32_t bptr)
{
    uint32_t g = bptr << 2, idx;
    if (!bptr || !qrx_mos_valid(m, g, 44))
        return NULL;
    idx = RD32(g + 36); /* fh_Args */
    if (idx == 0 || idx > QRX_MOS_MAX_FILES || !m->files[idx - 1].used ||
        m->files[idx - 1].guest != g)
        return NULL;
    return &m->files[idx - 1];
}

/* The "handler" of every file and lock: a message port nothing reads.
 * C libraries test fh_Type / fl_Task: 0 there means NIL:, no real file. */
static uint32_t handler_port(qrx_mos_t *m)
{
    static qrx_mos_t *owner;
    static uint32_t port;
    if (owner != m) {
        owner = m;
        port = qrx_mos_perm(m, 40, 4);
        if (port) {
            qrx_mos_wr8(m, port + 8, 4);        /* NT_MSGPORT */
            qrx_mos_wr8(m, port + 14, 2);       /* PA_IGNORE */
            WR32(port + 20, port + 24);
            WR32(port + 28, port + 20);
        }
    }
    return port;
}

static uint32_t fh_new(qrx_mos_t *m, FILE *fp, int is_std, int interactive)
{
    uint32_t i, g;
    for (i = 0; i < QRX_MOS_MAX_FILES; i++) {
        if (!m->files[i].used)
            break;
    }
    if (i == QRX_MOS_MAX_FILES)
        return 0;
    g = is_std ? qrx_mos_perm(m, 44, 4) : qrx_mos_alloc(m, 44, MEMF_CLEAR);
    if (!g)
        return 0;
    m->files[i].used = 1;
    m->files[i].fp = fp;
    m->files[i].is_std = is_std;
    m->files[i].guest = g;
    m->files[i].interactive = interactive;
    m->files[i].ungot = -1;
    WR32(g + 8, handler_port(m));   /* fh_Type: a port, so the file is no NIL: */
    WR32(g + 16, 0xFFFFFFFFu);      /* fh_Pos */
    WR32(g + 20, 0xFFFFFFFFu);      /* fh_End */
    WR32(g + 36, i + 1u);           /* fh_Args: host index */
    return g >> 2;
}

static int pipe_close(FILE *fp);

static void fh_close(qrx_mos_t *m, qrx_mos_file_t *f)
{
    if (f->host) {
        char *host = f->host;
        int last = 1;
        uint32_t i;
        for (i = 0; i < QRX_MOS_MAX_FILES; i++)
            if (m->files[i].used && &m->files[i] != f && m->files[i].host &&
                !strcmp(m->files[i].host, host))
                last = 0;
        if (!f->is_std && !pipe_close(f->fp))
            fclose(f->fp);
        f->is_std = 1;                      /* (closed above) */
        f->fp = NULL;
        if (f->delete_on_close && last)
            unlink(host);
        free(host);
        f->host = NULL;
        free(f->gname);
        f->gname = NULL;
        WR32(f->guest + 36, 0);
        if (!f->foreign)
            qrx_mos_dealloc(m, f->guest);
        memset(f, 0, sizeof(*f));
        return;
    }
    if (!f->is_std) {
        if (!pipe_close(f->fp))            /* a pipe's file goes with its last end */
            fclose(f->fp);
        WR32(f->guest + 36, 0);
        if (!f->foreign)
            qrx_mos_dealloc(m, f->guest);
    } else {
        fflush(f->fp);
    }
    memset(f, 0, sizeof(*f));
}

static qrx_mos_lock_t *lock_get(qrx_mos_t *m, uint32_t bptr)
{
    uint32_t g = bptr << 2, idx;
    if (!bptr || !qrx_mos_valid(m, g, 20))
        return NULL;
    idx = RD32(g + 4); /* fl_Key */
    if (idx == 0 || idx > QRX_MOS_MAX_LOCKS || !m->locks[idx - 1].used ||
        m->locks[idx - 1].guest != g)
        return NULL;
    return &m->locks[idx - 1];
}

static const char *lock_path(qrx_mos_t *m, uint32_t bptr)
{
    qrx_mos_lock_t *l = lock_get(m, bptr);
    return l ? l->path : NULL;
}

/* the host path of a lock (datatypes' ObtainDataTypeA on a file) */
const char *qrx_mos_dos_lock_host(qrx_mos_t *m, uint32_t bptr)
{
    return lock_path(m, bptr);
}

static uint32_t lock_new(qrx_mos_t *m, const char *host, const char *name,
                         uint32_t access)
{
    uint32_t i, g;
    for (i = 0; i < QRX_MOS_MAX_LOCKS; i++) {
        if (!m->locks[i].used)
            break;
    }
    if (i == QRX_MOS_MAX_LOCKS) {
        static int told;
        if (!told++)
            qrx_mos_log(m, "all %u locks in use (a program that never unlocks?)", QRX_MOS_MAX_LOCKS);
        set_err(m, ERROR_NO_FREE_STORE);
        return 0;
    }
    g = qrx_mos_alloc(m, 20, MEMF_CLEAR);
    if (!g) {
        set_err(m, ERROR_NO_FREE_STORE);
        return 0;
    }
    m->locks[i].used = 1;
    m->locks[i].guest = g;
    m->locks[i].dir = NULL;
    snprintf(m->locks[i].path, sizeof(m->locks[i].path), "%s", host);
    snprintf(m->locks[i].name, sizeof(m->locks[i].name), "%s", name);
    WR32(g + 4, i + 1u);
    WR32(g + 8, access);
    WR32(g + 12, handler_port(m));   /* fl_Task */
    return g >> 2;
}

static void lock_free(qrx_mos_t *m, uint32_t bptr)
{
    qrx_mos_lock_t *l = lock_get(m, bptr);
    if (!l)
        return;
    if (l->dir)
        closedir((DIR *)l->dir);
    WR32(l->guest + 4, 0);
    qrx_mos_dealloc(m, l->guest);
    memset(l, 0, sizeof(*l));
}

/* Guest-visible full name for a path relative to the current directory. */
static void amiga_full_name(qrx_mos_t *m, const char *amiga, char *out,
                            size_t size)
{
    if (strchr(amiga, ':') || !m->cur_dir) {
        snprintf(out, size, "%s", amiga);
        return;
    }
    {
        qrx_mos_lock_t *l = lock_get(m, m->cur_dir);
        const char *base = l ? l->name : "";
        size_t n = strlen(base);
        if (!amiga[0])
            snprintf(out, size, "%s", base);
        else if (n && base[n - 1] != ':' && base[n - 1] != '/')
            snprintf(out, size, "%s/%s", base, amiga);
        else
            snprintf(out, size, "%s%s", base, amiga);
    }
}

/* ------------------------------------------------------------ setup */

void qrx_mos_dos_init(qrx_mos_t *m)
{
    m->in_fh = fh_new(m, stdin, 1, isatty(0));
    m->out_fh = fh_new(m, stdout, 1, isatty(1));
    m->err_fh = fh_new(m, stderr, 1, isatty(2));
    WR32(m->process + 156, m->in_fh);   /* pr_CIS */
    WR32(m->process + 160, m->out_fh);  /* pr_COS */
    WR32(m->process + 224, m->err_fh);  /* pr_CES */
    WR32(m->cli + 28, m->in_fh);        /* cli_StandardInput */
    WR32(m->cli + 32, m->in_fh);
    WR32(m->cli + 48, m->out_fh);
    WR32(m->cli + 56, m->out_fh);
    WR32(m->cli + 52, QRX_MOS_STACK_SIZE / 4u);
    WR32(m->cli + 20, 10);              /* cli_FailLevel */
}

void qrx_mos_dos_cleanup(qrx_mos_t *m)
{
    uint32_t i;
    for (i = 0; i < QRX_MOS_MAX_FILES; i++) {
        if (m->files[i].used) {
            uint32_t k;
            if (m->files[i].is_std)
                fflush(m->files[i].fp);
            else if (m->files[i].fp && !pipe_close(m->files[i].fp)) {
                /* two handles may share one FILE (both ends of a PIPE:, irssi): closed once */
                fclose(m->files[i].fp);
                for (k = i + 1; k < QRX_MOS_MAX_FILES; k++)
                    if (m->files[k].used && m->files[k].fp == m->files[i].fp)
                        m->files[k].fp = NULL;
            }
            if (m->files[i].host) {
                if (m->files[i].delete_on_close)
                    unlink(m->files[i].host);
                free(m->files[i].host);
                m->files[i].host = NULL;
                free(m->files[i].gname);
                m->files[i].gname = NULL;
            }
            m->files[i].used = 0;
        }
    }
    for (i = 0; i < QRX_MOS_MAX_LOCKS; i++) {
        if (m->locks[i].used && m->locks[i].dir)
            closedir((DIR *)m->locks[i].dir);
        m->locks[i].used = 0;
    }
}

/* Called by the loader front end once the program path is known. */
static void bstr_store(qrx_mos_t *m, uint32_t at, const char *s)
{
    size_t n = strlen(s);
    uint32_t i;
    if (n > 255)
        n = 255;
    qrx_mos_wr8(m, at, (uint8_t)n);
    for (i = 0; i < n; i++)
        qrx_mos_wr8(m, at + 1 + i, (uint8_t)s[i]);
}

/* ------------------------------------------------------------- files */

/* PIPE:name[/size/...][/NOBLOCK] (clib4's pipe(): the writer opens it first, then the reader).
 * Inside this process, on every host: both ends share one temporary file with a write and a
 * read position; a read with nothing written yet gives -1 and ERROR_WOULD_BLOCK (as a NOBLOCK
 * pipe does), so no task blocks the one host thread all tasks share. */
#define MAX_PIPES 32
static struct {
    char name[96];
    FILE *fp;
    long wpos, rpos;
    int ends;               /* ends handed out */
    char tmp[48];           /* its file in T: (AROS) */
} pipes[MAX_PIPES];

static int pipe_log(void)
{
    static int on = -1;
    if (on < 0)
        on = getenv("QRX_MOS_PIPELOG") != NULL;
    return on;
}

static int pipe_of(FILE *fp)
{
    int i;
    for (i = 0; fp && i < MAX_PIPES; i++)
        if (pipes[i].fp == fp)
            return i;
    return -1;
}

static FILE *pipe_open(qrx_mos_t *m, const char *name, uint32_t mode)
{
    char key[96];
    const char *slash = strchr(name + 5, '/');
    int i, free_i = -1;
    (void)m;
    (void)mode;
    snprintf(key, sizeof(key), "%.*s", slash ? (int)(slash - name) : (int)strlen(name), name);
    for (i = 0; i < MAX_PIPES; i++) {
        if (pipes[i].fp && !strcasecmp(pipes[i].name, key) && pipes[i].ends < 2) {
            pipes[i].ends++;
            return pipes[i].fp;
        }
        if (!pipes[i].fp && free_i < 0)
            free_i = i;
    }
    if (pipe_log())
        fprintf(stderr, "[pipe] open %s mode %u\n", name, mode);
    {   /* diagnosis: trace from the first pipe on (QRX_MOS_PIPETRACE, or the file T:qrxos4.pipetrace) */
        FILE *t = getenv("QRX_MOS_PIPETRACE") ? NULL : fopen("T:qrxos4.pipetrace", "rb");
        if (t)
            fclose(t);
        if (t || getenv("QRX_MOS_PIPETRACE"))
            m->trace = 1;
    }
    if (free_i < 0)
        return NULL;
#ifdef __AROS__
    {   /* no tmpfile() here: a file in T:, deleted when the last end closes. (AROS' PIPE:
         * handler blocks a read of an empty NOBLOCK pipe, and with it every task.) */
        static unsigned serial;
        snprintf(pipes[free_i].tmp, sizeof(pipes[free_i].tmp), "T:qrxpipe.%lx.%u", (unsigned long)time(NULL),
                 serial++);
        pipes[free_i].fp = fopen(pipes[free_i].tmp, "w+b");
    }
#else
    pipes[free_i].fp = tmpfile();
#endif
    if (!pipes[free_i].fp)
        return NULL;
    snprintf(pipes[free_i].name, sizeof(pipes[free_i].name), "%s", key);
    pipes[free_i].wpos = pipes[free_i].rpos = 0;
    pipes[free_i].ends = 1;
    return pipes[free_i].fp;
}

/* Read/Write of a pipe end: -2 not a pipe */
static long pipe_read(FILE *fp, uint8_t *buf, long len)
{
    int i = pipe_of(fp);
    long n;
    if (i < 0)
        return -2;
    if (pipe_log())
        fprintf(stderr, "[pipe] read %ld of %s: w %ld r %ld ends %d\n", len, pipes[i].name, pipes[i].wpos,
                pipes[i].rpos, pipes[i].ends);
    if (pipes[i].wpos == pipes[i].rpos)
        return pipes[i].ends < 2 && pipes[i].wpos ? 0 : -1;   /* the writer gone: EOF */
    if (len > pipes[i].wpos - pipes[i].rpos)
        len = pipes[i].wpos - pipes[i].rpos;
    fseek(fp, pipes[i].rpos, SEEK_SET);
    n = (long)fread(buf, 1, (size_t)len, fp);
    if (n > 0)
        pipes[i].rpos += n;
    if (pipes[i].rpos == pipes[i].wpos) {          /* all read: start the file again */
        pipes[i].rpos = pipes[i].wpos = 0;
        fflush(fp);
    }
    return n;
}

static long pipe_write(FILE *fp, const uint8_t *buf, long len)
{
    int i = pipe_of(fp);
    long n;
    if (i < 0)
        return -2;
    fseek(fp, pipes[i].wpos, SEEK_SET);
    n = (long)fwrite(buf, 1, (size_t)len, fp);
    fflush(fp);
    if (pipe_log())
        fprintf(stderr, "[pipe] write %ld to %s: %ld\n", len, pipes[i].name, n);
    if (n > 0)
        pipes[i].wpos += n;
    return n;
}

/* a pipe end closed: the file goes with the last one. 1 if it was a pipe. */
static int pipe_close(FILE *fp)
{
    int i = pipe_of(fp);
    if (i < 0)
        return 0;
    if (--pipes[i].ends <= 0) {
        fclose(fp);
        pipes[i].fp = NULL;
#ifdef __AROS__
        remove(pipes[i].tmp);
#endif
    }
    return 1;
}

static uint32_t d_open(qrx_mos_t *m)
{
    char name[QRX_MOS_PATH], host[QRX_MOS_PATH * 2];
    uint32_t mode = QRX_D(2);
    const char *fm;
    FILE *fp;
    uint32_t fh;

    qrx_mos_str(m, QRX_D(1), name, sizeof(name));
    if (strcmp(name, "*") == 0 || strcasecmp(name, "CONSOLE:") == 0)
        return mode == MODE_OLDFILE ? m->in_fh : m->out_fh;
    if (strncasecmp(name, "NIL:", 4) == 0) {
#ifdef __AROS__
        fp = fopen("NIL:", mode == MODE_OLDFILE ? "rb" : "r+b");      /* no /dev/null on AROS */
#else
        fp = fopen("/dev/null", mode == MODE_OLDFILE ? "rb" : "r+b");
#endif
        if (!fp)
            return set_err(m, ERROR_OBJECT_NOT_FOUND), 0;
        fh = fh_new(m, fp, 0, 0);
        if (fh)
            WR32((fh << 2) + 8, 0);   /* NIL: has no handler */
        return fh;
    }
    if (strncasecmp(name, "RANDOM:", 7) == 0) {
        /* AmigaOS 4's random device (WebKit seeds its generator from it) */
#ifdef __AROS__
        /* AROS has none: 256 KB of xorshift output from the clock in a temporary file */
        fp = tmpfile();
        if (fp) {
            uint64_t x = qrx_mos_now_ms() * 0x9E3779B97F4A7C15ULL ^ (uint64_t)(uintptr_t)fp;
            uint32_t k;
            for (k = 0; k < 65536; k++) {
                uint32_t w;
                x ^= x << 13; x ^= x >> 7; x ^= x << 17;
                w = (uint32_t)(x >> 16);
                fwrite(&w, 4, 1, fp);
            }
            rewind(fp);
        }
#else
        fp = fopen("/dev/urandom", "rb");
#endif
        if (!fp)
            return set_err(m, ERROR_OBJECT_NOT_FOUND), 0;
        return fh_new(m, fp, 0, 0);
    }
    if (strncasecmp(name, "CON:", 4) == 0 || strncasecmp(name, "RAW:", 4) == 0)
        return m->out_fh;
    if (strncasecmp(name, "PIPE:", 5) == 0) {
        fp = pipe_open(m, name, mode);
        if (!fp)
            return set_err(m, ERROR_OBJECT_NOT_FOUND), 0;
        fh = fh_new(m, fp, 0, 0);
        if (m->trace)
            qrx_mos_log(m, "Open(\"%s\"): pipe, fh %08x", name, fh);
        return fh;
    }
    if (!host_path(m, name, host, sizeof(host))) {
        set_err(m, ERROR_DIR_NOT_FOUND);
        return 0;
    }
    switch (mode) {
    case MODE_NEWFILE: fm = "w+b"; break;
    case MODE_READWRITE:
        fm = "r+b";
        fp = fopen(host, fm);
        if (!fp)
            fp = fopen(host, "w+b");
        goto opened;
    default: fm = "rb"; break;
    }
    fp = fopen(host, fm);
opened:
    if (!fp) {
        set_err(m, errno_to_dos(errno));
        if (m->trace)
            qrx_mos_log(m, "Open(\"%s\" -> %s): %s", name, host, strerror(errno));
        return 0;
    }
    {
        struct stat st;
        if (fstat(fileno(fp), &st) == 0 && S_ISDIR(st.st_mode)) {
            fclose(fp);
            set_err(m, ERROR_OBJECT_WRONG_TYPE);
            return 0;
        }
    }
    fh = fh_new(m, fp, 0, 0);
    if (!fh) {
        fclose(fp);
        set_err(m, ERROR_NO_FREE_STORE);
    } else {
        qrx_mos_file_t *f = fh_get(m, fh);
        if (f) {
            char full[QRX_MOS_PATH * 2];
            f->host = strdup(host);
            amiga_full_name(m, name, full, sizeof(full));
            f->gname = strdup(full);
        }
    }
    if (m->trace) {
        struct stat st;
        fstat(fileno(fp), &st);
        qrx_mos_log(m, "Open(\"%s\"): fh %08x, %lld bytes, fd %d", name, fh, (long long)st.st_size, fileno(fp));
    }
    return fh;
}

static uint32_t d_close(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    if (!f)
        return 0;
    fh_close(m, f);
    return DOSTRUE;
}

/* Positions past the end of a file.  Unix keeps them and a write there fills the gap with
 * zeros; AROS' C library extended the file on the seek already: sqlite, which seeks to 24 in an
 * empty database to read its change counter, then found 24 zero bytes instead of an empty file
 * and set the database aside as corrupt.  So the position is kept here and the stream stays at
 * the end until a write. */
static off_t f_size(qrx_mos_file_t *f)
{
    struct stat st;
    fflush(f->fp);
    return fstat(fileno(f->fp), &st) == 0 ? st.st_size : (off_t)-1;
}



static off_t f_pos(qrx_mos_file_t *f)
{
    return f->past_set ? (off_t)f->past : ftello(f->fp);
}

static int f_fill(qrx_mos_file_t *f)
{
    static const char zero[4096];
    off_t size;
    if (!f->past_set)
        return 1;
    f->past_set = 0;
    size = f_size(f);
    if (size < 0 || fseeko(f->fp, 0, SEEK_END) != 0)
        return 0;
    while (size < (off_t)f->past) {
        size_t k = (size_t)((off_t)f->past - size > (off_t)sizeof(zero) ? (off_t)sizeof(zero)
                                                                         : (off_t)f->past - size);
        if (fwrite(zero, 1, k, f->fp) != k)
            return 0;
        size += (off_t)k;
    }
    return 1;
}

/* whence as fseeko's; the old position in *old; 0 or -1 */
static int f_seek(qrx_mos_file_t *f, int64_t pos, int whence, off_t *old)
{
    off_t o = f_pos(f), target, size;
    static int off = -1;
    if (o < 0)
        return -1;
    *old = o;
    if (off < 0)
        off = getenv("QRX_MOS_NOPAST") != NULL;    /* (for comparisons: the C library's seek) */
    if (off)
        return fseeko(f->fp, (off_t)pos, whence);
    if (whence == SEEK_END) {
        size = f_size(f);
        if (size < 0)
            return -1;
        target = size + (off_t)pos;
    } else
        target = (whence == SEEK_CUR ? o : 0) + (off_t)pos;
    if (target < 0)
        return -1;
    if (!f->past_set && target == o)       /* where it is (Seek(fh, 0, OFFSET_CURRENT) asks the position) */
        return 0;
    if (!f->past_set && target <= o) {      /* backwards: inside the file */
        f->past_set = 0;
        return fseeko(f->fp, target, SEEK_SET);
    }
    /* the real size every time: a size kept here went stale when another handle cut the file
     * (sqlite's WAL files), and a seek past the real end then extended it with zeros again */
    size = f_size(f);
    if (size < 0)
        return -1;
    if (target > size) {
        if (fseeko(f->fp, 0, SEEK_END) != 0)
            return -1;
        f->past = (int64_t)target;
        f->past_set = 1;
        return 0;
    }
    f->past_set = 0;
    return fseeko(f->fp, target, SEEK_SET);
}

static uint32_t d_read(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    uint32_t buf = QRX_D(2), len = QRX_D(3), got = 0;
    if (!f)
        return set_err(m, ERROR_OBJECT_WRONG_TYPE), (uint32_t)-1;
    if (!qrx_mos_valid(m, buf, len))
        return (uint32_t)-1;
    if (len && f->ungot >= 0) {
        m->mem[buf] = (uint8_t)f->ungot;
        f->ungot = -1;
        got = 1;
    }
    {
        long pr = pipe_read(f->fp, m->mem + buf + got, (long)(len - got));
        if (pr != -2) {
            if (pr < 0 && !got)
                return set_err(m, 308), (uint32_t)-1;      /* ERROR_WOULD_BLOCK */
            return got + (uint32_t)(pr > 0 ? pr : 0);
        }
    }
    if (f->fp == stdin) {
        fflush(stdout);
        if (got < len && f->interactive) {
            /* one line at a time, like a console */
            /* fgets keeps one byte for its NUL, inside the buffer */
            if (len - got > 1 &&
                fgets((char *)m->mem + buf + got, (int)(len - got), stdin)) {
                got += (uint32_t)strlen((char *)m->mem + buf + got);
            }
            return got;
        }
    }
    if (f->past_set)
        return got;                     /* past the end */
    got += (uint32_t)fread(m->mem + buf + got, 1, len - got, f->fp);
    if (ferror(f->fp)) {
        clearerr(f->fp);
        return (uint32_t)-1;
    }
    return got;
}

static uint32_t d_write(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    uint32_t buf = QRX_D(2), len = QRX_D(3), n;
    if (!f)
        return set_err(m, ERROR_OBJECT_WRONG_TYPE), (uint32_t)-1;
    if (!qrx_mos_valid(m, buf, len))
        return (uint32_t)-1;
    {
        long pw = pipe_write(f->fp, m->mem + buf, (long)len);
        if (pw != -2)
            return (uint32_t)pw;
    }
    if (f->fp == stdin) {
        /* Write(Input()): on AmigaOS the console of a shell is one handle for both ways (bebboget
         * asks it for the window size that way); stdin's FILE would hold the bytes until exit */
#ifdef __AROS__
        return (uint32_t)Write(Input(), m->mem + buf, (LONG)len);
#else
        n = (uint32_t)fwrite(m->mem + buf, 1, len, stdout);
        fflush(stdout);
        return n == len ? n : (uint32_t)-1;
#endif
    }
    if (!f_fill(f))
        return set_err(m, ERROR_DISK_FULL), (uint32_t)-1;
    n = (uint32_t)fwrite(m->mem + buf, 1, len, f->fp);
    if (f->is_std)
        fflush(f->fp);
    return n == len ? n : (uint32_t)-1;
}

static uint32_t d_input(qrx_mos_t *m)
{
    return RD32(m->process + 156);
}

static uint32_t d_output(qrx_mos_t *m)
{
    return RD32(m->process + 160);
}

static uint32_t d_seek(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    int32_t pos = (int32_t)QRX_D(2), mode = (int32_t)QRX_D(3);
    long old;
    int whence = mode < 0 ? SEEK_SET : mode > 0 ? SEEK_END : SEEK_CUR;
    if (!f || f->is_std)
        return set_err(m, ERROR_SEEK_ERROR), (uint32_t)-1;
    f->ungot = -1;
    if (m->cpu68_run) {
        /* AmigaOS 3 (FFS, OFS, SFS): a position past the end is an error and the position stays;
         * bebbossh seeks +1 in an empty known_hosts and then writes at 0 */
        off_t cur = f_pos(f), size = -1, target;
        /* (the size only when the target may lie past the end: f_size flushes and asks the file
         * system, and libnix' stdio seeks for every few bytes it reads, ld in an archive) */
        if (whence != SEEK_END && cur >= 0 && (whence == SEEK_CUR ? (off_t)pos <= 0 : (off_t)pos <= cur)) {
            target = (whence == SEEK_SET ? 0 : cur) + (off_t)pos;
            if (target < 0)
                return set_err(m, ERROR_SEEK_ERROR), (uint32_t)-1;
        } else if (cur >= 0 && (size = f_size(f)) >= 0) {
            target = (whence == SEEK_SET ? 0 : whence == SEEK_END ? size : cur) + (off_t)pos;
            if (target < 0 || target > size)
                return set_err(m, ERROR_SEEK_ERROR), (uint32_t)-1;
        }
    }
    {
        off_t o;
        if (f_seek(f, pos, whence, &o) != 0)
            return set_err(m, ERROR_SEEK_ERROR), (uint32_t)-1;
        old = (long)o;
    }
    return (uint32_t)old;
}

/* a host file opened for reading as a dos handle (BPTR) at pos, 0 if it cannot be opened */
uint32_t qrx_mos_dos_open_host(qrx_mos_t *m, const char *host, uint32_t pos)
{
    FILE *fp = fopen(host, "rb");
    uint32_t fh;
    if (!fp)
        return 0;
    fseek(fp, (long)pos, SEEK_SET);
    fh = fh_new(m, fp, 0, 0);
    if (!fh)
        fclose(fp);
    return fh;
}

/* the lock packets to the handler (on the locks of GetDeviceProc and Lock): dp_Arg1 20 the
 * lock (0 = the current directory's volume), dp_Arg2 24, dp_Arg3 28; the name of
 * LOCATE_OBJECT is a BSTR relative to the lock, a device part in it means the volume's root */
static uint32_t d_duplock(qrx_mos_t *m);
static uint32_t d_examine(qrx_mos_t *m);
static uint32_t d_exnext(qrx_mos_t *m);
static uint32_t d_parentdir(qrx_mos_t *m);

/* the Amiga path of a packet's lock and BSTR name: a device part in the name means the
 * lock's root (the lock of GetDeviceProc on "TeXBin:"), else the name is relative to the lock */
static int packet_name(qrx_mos_t *m, qrx_mos_lock_t *l, uint32_t bstr, char *name, size_t nsize,
                       char *full, size_t size)
{
    uint32_t b = bstr << 2, n;
    const char *c;
    if (!qrx_mos_valid(m, b, 1))
        return 0;
    n = qrx_mos_rd8(m, b);
    if (n >= nsize || !qrx_mos_valid(m, b, n + 1))
        return 0;
    memcpy(name, m->mem + b + 1, n);
    name[n] = 0;
    c = strchr(name, ':');
    if (c && c != name) {
        if (l)
            snprintf(full, size, "%s%s%s", l->name,
                     l->name[0] && l->name[strlen(l->name) - 1] != ':' && c[1] ? "/" : "", c + 1);
        else
            snprintf(full, size, "%s", name);
    } else if (l && (!c || !l->name[0])) {
        size_t k = strlen(l->name);
        snprintf(full, size, "%s%s%s", l->name,
                 k && l->name[k - 1] != ':' && name[0] && name[0] != '/' ? "/" : "", name);
    } else {
        snprintf(full, size, "%s", name);
    }
    return 1;
}

/* ACTION_FINDINPUT 1005, FINDOUTPUT 1006, FINDUPDATE 1004 (BPTR filehandle, lock, BSTR name):
 * opened as Open does, the program's FileHandle then stands for the file */
static uint32_t find_packet(qrx_mos_t *m, uint32_t type, uint32_t dp)
{
    char name[QRX_MOS_PATH], full[QRX_MOS_PATH * 2];
    uint32_t pfh = RD32(dp + 20) << 2, lock = RD32(dp + 24), s, fh, save1, save2;
    qrx_mos_lock_t *l = lock_get(m, lock);
    qrx_mos_file_t *f;
    if ((lock && !l) || !qrx_mos_valid(m, pfh, 44))
        return set_err(m, 211), 0;
    if (!packet_name(m, l, RD32(dp + 28), name, sizeof(name), full, sizeof(full)))
        return set_err(m, ERROR_OBJECT_NOT_FOUND), 0;
    s = qrx_mos_alloc(m, (uint32_t)strlen(full) + 1u, 0);
    if (!s)
        return set_err(m, ERROR_NO_FREE_STORE), 0;
    qrx_mos_put(m, s, full, (uint32_t)strlen(full) + 1u);
    save1 = QRX_D(1);
    save2 = QRX_D(2);
    qrx_mos_setreg(m, QRX_MOS_EH_D(1), s);
    qrx_mos_setreg(m, QRX_MOS_EH_D(2), type == 1005 ? MODE_OLDFILE : type == 1006 ? MODE_NEWFILE : MODE_READWRITE);
    fh = d_open(m);
    qrx_mos_setreg(m, QRX_MOS_EH_D(1), save1);
    qrx_mos_setreg(m, QRX_MOS_EH_D(2), save2);
    qrx_mos_dealloc(m, s);
    if (m->trace)
        qrx_mos_log(m, "  FIND %u \"%s\" -> \"%s\" fh %08x", type, name, full, fh);
    f = fh_get(m, fh);
    if (!f)
        return 0;
    /* the program's handle takes the file: fh_Type 8, fh_Pos 16, fh_End 20, fh_Args 36 */
    WR32(pfh + 8, RD32(f->guest + 8));
    WR32(pfh + 16, RD32(f->guest + 16));
    WR32(pfh + 20, RD32(f->guest + 20));
    WR32(pfh + 36, RD32(f->guest + 36));
    WR32(f->guest + 36, 0);
    qrx_mos_dealloc(m, f->guest);
    f->guest = pfh;
    f->foreign = 1;
    return DOSTRUE;
}

static uint32_t lock_packet(qrx_mos_t *m, uint32_t type, uint32_t dp)
{
    uint32_t lock = RD32(dp + 20), a2 = RD32(dp + 24);
    qrx_mos_lock_t *l = lock_get(m, lock);
    if (lock && !l)
        return set_err(m, 211), 0;   /* ERROR_INVALID_LOCK */
    switch (type) {
    case 8: {
        char name[QRX_MOS_PATH], full[QRX_MOS_PATH * 2];
        uint32_t r;
        if (!packet_name(m, l, a2, name, sizeof(name), full, sizeof(full)))
            return set_err(m, ERROR_OBJECT_NOT_FOUND), 0;
        r = qrx_mos_dos_lock_path(m, full);
        if (!r)
            set_err(m, ERROR_OBJECT_NOT_FOUND);
        if (m->trace)
            qrx_mos_log(m, "  LOCATE_OBJECT %s + \"%s\" -> \"%s\" %08x", l ? l->name : "-", name, full, r);
        return r;
    }
    case 15:
        if (lock && lock != m->prog_dir_lock)
            lock_free(m, lock);
        return DOSTRUE;
    case 19:
        qrx_mos_setreg(m, QRX_MOS_EH_D(1), lock);
        return d_duplock(m);
    case 23:
    case 24:
        qrx_mos_setreg(m, QRX_MOS_EH_D(1), lock);
        qrx_mos_setreg(m, QRX_MOS_EH_D(2), a2 << 2);
        return type == 23 ? d_examine(m) : d_exnext(m);
    default:
        qrx_mos_setreg(m, QRX_MOS_EH_D(1), lock);
        return d_parentdir(m);
    }
}

static uint32_t d_rename(qrx_mos_t *m);
static uint32_t d_createdir(qrx_mos_t *m);
static uint32_t d_setprotection(qrx_mos_t *m);
static uint32_t fdbg_deletefile(qrx_mos_t *m);
static uint32_t d_examinefh(qrx_mos_t *m);
static uint32_t d_parentoffh(qrx_mos_t *m);
static uint32_t d_duplockfromfh(qrx_mos_t *m);

/* the name packets (lock and BSTR name at dp_Arg<la> and the next): the dos.library call with the
 * full names in D1 (and D2 for RENAME_OBJECT), D2/D3 else as given */
static uint32_t name_packet(qrx_mos_t *m, uint32_t type, uint32_t dp)
{
    char name[QRX_MOS_PATH], full[2][QRX_MOS_PATH * 2];
    uint32_t la = type == 16 || type == 17 || type == 22 ? 20u : 24u, g[2] = { 0, 0 }, r = 0, k;
    unsigned nn = type == 17 ? 2u : 1u;
    for (k = 0; k < nn; k++) {
        uint32_t lock = RD32(dp + la + 8u * k);
        qrx_mos_lock_t *l = lock_get(m, lock);
        if ((lock && !l) || !packet_name(m, l, RD32(dp + la + 4u + 8u * k), name, sizeof(name),
                                         full[k], sizeof(full[k])))
            return set_err(m, ERROR_OBJECT_NOT_FOUND), 0;
        g[k] = qrx_mos_alloc(m, (uint32_t)strlen(full[k]) + 1u, 0);
        if (!g[k])
            goto out;
        qrx_mos_put(m, g[k], full[k], (uint32_t)strlen(full[k]) + 1u);
    }
    qrx_mos_setreg(m, QRX_MOS_EH_D(1), g[0]);
    switch (type) {
    case 16: r = fdbg_deletefile(m); break;
    case 17: qrx_mos_setreg(m, QRX_MOS_EH_D(2), g[1]); r = d_rename(m); break;
    case 21: qrx_mos_setreg(m, QRX_MOS_EH_D(2), RD32(dp + 32)); r = d_setprotection(m); break;
    case 22: r = d_createdir(m); break;
    default: r = DOSTRUE; break;   /* SET_COMMENT, SET_DATE: not kept */
    }
    if (m->trace)
        qrx_mos_log(m, "  DOS packet %u \"%s\"%s%s -> %08x", type, full[0], nn > 1 ? " -> " : "",
                    nn > 1 ? full[1] : "", r);
out:
    for (k = 0; k < 2; k++)
        if (g[k])
            qrx_mos_dealloc(m, g[k]);
    return r;
}

/* A DOS packet a program sends to a file's handler itself (PutMsg to fh_Type, as overlay
 * loaders and old BCPL-style code do): message 0 (mn_Node.ln_Name 10 = the packet), struct
 * DosPacket dp_Link 0, dp_Port 4, dp_Type 8, dp_Res1 12, dp_Res2 16, dp_Arg1 20...; dp_Arg1 is the
 * handle's fh_Arg1 (fh_Args here). Read, Write, Seek and End run as the dos.library calls; the
 * packet goes back to dp_Port at once. Returns 1 when port was a file's handler. */
int qrx_mos_dos_packet(qrx_mos_t *m, uint32_t port, uint32_t msg)
{
    uint32_t dp, type, reply, res1 = 0, res2 = 0, save[4], fh = 0, i, k;
    if (!port || port != handler_port(m) || !qrx_mos_valid(m, msg, 14))
        return 0;
    dp = RD32(msg + 10);
    if (!qrx_mos_valid(m, dp, 48))
        return 1;
    type = RD32(dp + 8);
    for (i = 0; i < QRX_MOS_MAX_FILES; i++)       /* the handle whose fh_Args dp_Arg1 is */
        if (m->files[i].used && RD32(dp + 20) == i + 1u)
            fh = m->files[i].guest >> 2;
    for (k = 0; k < 4; k++)
        save[k] = QRX_D(k);
    qrx_mos_setreg(m, QRX_MOS_EH_D(1), fh);
    qrx_mos_setreg(m, QRX_MOS_EH_D(2), RD32(dp + 24));
    qrx_mos_setreg(m, QRX_MOS_EH_D(3), RD32(dp + 28));
    m->io_err = 0;
    switch (type) {
    case 82:   res1 = fh ? d_read(m) : (uint32_t)-1; break;            /* ACTION_READ */
    case 87:   res1 = fh ? d_write(m) : (uint32_t)-1; break;           /* ACTION_WRITE */
    case 1008: res1 = fh ? d_seek(m) : (uint32_t)-1; break;            /* ACTION_SEEK */
    case 1007:   /* ACTION_END: the handle stays until Close, but one of FINDINPUT ends here */
        res1 = DOSTRUE;
        if (fh) {
            qrx_mos_file_t *f = fh_get(m, fh);
            if (f && f->foreign)
                fh_close(m, f);
        }
        break;
    case 27:   res1 = DOSTRUE; break;   /* ACTION_FLUSH: written at once already (EFFECT demos) */
    case 8:    /* ACTION_LOCATE_OBJECT (lock, BSTR name, mode): ixemul resolves paths so */
    case 15:   /* ACTION_FREE_LOCK (lock) */
    case 19:   /* ACTION_COPY_DIR (lock) */
    case 23:   /* ACTION_EXAMINE_OBJECT (lock, BPTR fib) */
    case 24:   /* ACTION_EXAMINE_NEXT (lock, BPTR fib) */
    case 29:   /* ACTION_PARENT (lock) */
        res1 = lock_packet(m, type, dp);
        fh = 1;
        break;
    case 16: case 17: case 21: case 22: case 28: case 34:
        /* DELETE_OBJECT, RENAME_OBJECT, SET_PROTECT, CREATE_DIR, SET_COMMENT, SET_DATE */
        res1 = name_packet(m, type, dp);
        fh = 1;
        break;
    case 40: { /* ACTION_SAME_LOCK */
        qrx_mos_lock_t *a = lock_get(m, RD32(dp + 20)), *b = lock_get(m, RD32(dp + 24));
        res1 = a && b && !strcmp(a->path, b->path) ? DOSTRUE : 0;
        fh = 1;
        break;
    }
    case 1027: res1 = DOSTRUE; fh = 1; break;                          /* ACTION_IS_FILESYSTEM */
    case 1034:                                                         /* ACTION_EXAMINE_FH */
        qrx_mos_setreg(m, QRX_MOS_EH_D(2), RD32(dp + 24) << 2);
        res1 = fh ? d_examinefh(m) : 0;
        break;
    case 1030: res1 = fh ? d_duplockfromfh(m) : 0; break;              /* ACTION_COPY_DIR_FH */
    case 1031: res1 = fh ? d_parentoffh(m) : 0; break;                 /* ACTION_PARENT_FH */
    case 1004: case 1005: case 1006:
        res1 = find_packet(m, type, dp);
        fh = 1;
        break;
    default:
        res1 = 0;
        m->io_err = 209;                                               /* ERROR_ACTION_NOT_KNOWN */
        qrx_mos_log(m, "DOS packet %u to a file's handler is not supported", type);
        break;
    }
    if (!fh && type != 1007 && type != 27 && !m->io_err)
        m->io_err = ERROR_OBJECT_WRONG_TYPE;
    res2 = m->io_err;
    for (k = 0; k < 4; k++)
        qrx_mos_setreg(m, QRX_MOS_EH_D(k), save[k]);
    if (m->trace)
        qrx_mos_log(m, "  DOS packet %u (%08x, %08x, %08x) -> %d, %u", type, RD32(dp + 20), RD32(dp + 24),
                    RD32(dp + 28), (int)res1, res2);
    WR32(dp + 12, res1);
    WR32(dp + 16, res2);
    reply = RD32(dp + 4);
    WR32(dp + 4, port);
    if (reply)
        qrx_mos_put_msg(m, reply, RD32(dp) ? RD32(dp) : msg);
    return 1;
}

/* ------------------------------------------------------- DOS lists and packets of a handler */

/* A file system handler (AmiNFSv3's nfs-handler under QRXOS3 --mount) makes its volume's
 * DosList and replies its packets itself. DosList: dol_Next 0, dol_Type 4, dol_Task 8, dol_Lock 12,
 * dol_misc 16 (a volume's VolumeDate 16, LockList 28, DiskType 32), dol_Name 40 (BSTR).
 * The entries live in the guest only; the bridge (m->hb_dosentry) shows a volume to AROS. */
static uint32_t d_makedosentry(qrx_mos_t *m)
{
    char name[256];
    uint32_t dl, bs;
    size_t n;
    qrx_mos_str(m, QRX_D(1), name, sizeof(name));
    n = strlen(name);
    dl = qrx_mos_alloc(m, 44, MEMF_CLEAR);
    bs = qrx_mos_alloc_aligned(m, (uint32_t)n + 2u, MEMF_CLEAR, 4);
    if (!dl || !bs) {
        if (dl)
            qrx_mos_dealloc(m, dl);
        return set_err(m, ERROR_NO_FREE_STORE), 0;
    }
    qrx_mos_wr8(m, bs, (uint8_t)n);
    qrx_mos_put(m, bs + 1, name, (uint32_t)n);
    WR32(dl + 4, QRX_D(2));
    WR32(dl + 40, bs >> 2);
    return dl;
}

static uint32_t d_freedosentry(qrx_mos_t *m)
{
    uint32_t dl = QRX_D(1);
    if (dl) {
        if (RD32(dl + 40))
            qrx_mos_dealloc(m, RD32(dl + 40) << 2);
        qrx_mos_dealloc(m, dl);
    }
    return 0;
}

static uint32_t d_adddosentry(qrx_mos_t *m)
{
    if (m->hb_dosentry && QRX_D(1))
        m->hb_dosentry(m, QRX_D(1), 1);
    return DOSTRUE;
}

static uint32_t d_remdosentry(qrx_mos_t *m)
{
    if (m->hb_dosentry && QRX_D(1))
        m->hb_dosentry(m, QRX_D(1), 0);
    return DOSTRUE;
}

/* The DosList a program walks (file managers list the drives from it): rebuilt at every
 * LockDosList from the system's own volumes, devices and assigns (on AROS) or from the
 * assigns QRXMorphOS knows (elsewhere). Entries are struct DosList, 44 bytes: dol_Next (BPTR) 0,
 * dol_Type 4, dol_Task 8 (devices and volumes: the files' handler port), dol_Lock 12, the
 * volume's date 16, dol_Name (BSTR) 40; the head is a dummy whose dol_Next is the first entry. */
#define DLT_DEVICE 0
#define DLT_DIRECTORY 1
#define DLT_VOLUME 2
#define LDF_DEVICES 4u
#define LDF_VOLUMES 8u
#define LDF_ASSIGNS 16u

static uint32_t dl_head;

/* dol_Task of a device and its volume: one guest port per host handler, so a file manager
 * pairs RAM with "Ram Disk" and HF50 with QRXSYS by comparing them (LittleFile); the
 * first handler gets the port every file and lock has */
static uint32_t dl_port(qrx_mos_t *m, const void *host)
{
    static qrx_mos_t *owner;
    static const void *hosts[16];
    static uint32_t ports[16];
    static unsigned n;
    unsigned k;
    if (owner != m) {
        owner = m;
        n = 0;
    }
    for (k = 0; k < n; k++)
        if (hosts[k] == host)
            return ports[k];
    if (n == 0 || n >= 16 || !host) {
        if (n < 16 && host) {
            hosts[n] = host;
            ports[n++] = handler_port(m);
        }
        return handler_port(m);
    }
    ports[n] = qrx_mos_perm(m, 40, 4);
    if (!ports[n])
        return handler_port(m);
    qrx_mos_wr8(m, ports[n] + 8, 4);        /* NT_MSGPORT */
    qrx_mos_wr8(m, ports[n] + 14, 2);       /* PA_IGNORE */
    WR32(ports[n] + 20, ports[n] + 24);
    WR32(ports[n] + 28, ports[n] + 20);
    hosts[n] = host;
    return ports[n++];
}

static void dl_add(qrx_mos_t *m, uint32_t *prev, const char *name, uint32_t type, const void *task)
{
    size_t n = strlen(name), i;
    uint32_t e, b;
    if (n == 0 || n > 100)
        return;
    e = qrx_mos_alloc(m, 44 + 4 + (uint32_t)n, MEMF_CLEAR);
    if (!e)
        return;
    b = e + 44;                           /* the BSTR, longword aligned like the entry */
    WR32(e + 4, type);
    if (type != DLT_DIRECTORY)            /* dol_Task: a mounted volume, a running handler */
        WR32(e + 8, dl_port(m, task));    /* (file managers skip entries without one) */
    qrx_mos_wr8(m, b, (uint8_t)n);
    for (i = 0; i < n; i++)
        qrx_mos_wr8(m, b + 1 + (uint32_t)i, (uint8_t)name[i]);
    WR32(e + 40, b >> 2);
    WR32(*prev, e >> 2);
    *prev = e;
}

/* LoadSeg(name D1) of a MorphOS ELF object (Hollywood's plugins, *.hwp): loaded and relocated as
 * the program is, its sections linked as a seglist (qrx_mos_load puts each section's size and the
 * BPTR to the next one in the 8 bytes before it); the BPTR of the first section. Hollywood looks
 * through the segments for its plugin header. Small-data objects (r13) would get the program's
 * r13, as native libraries do. */
static uint32_t d_loadseg(qrx_mos_t *m)
{
    char name[QRX_MOS_PATH], host[QRX_MOS_PATH * 2];
    qrx_mos_section_t *saved, *mine;
    uint32_t snsec, sentry, ssda, sabox, nsec, k, first = 0;
    uint8_t *data;
    long size;
    FILE *f;
    qrx_mos_status_t st;

    qrx_mos_str(m, QRX_D(1), name, sizeof(name));
    if (!host_path(m, name, host, sizeof(host)) || !(f = fopen(host, "rb")))
        return set_err(m, ERROR_OBJECT_NOT_FOUND), 0;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 52 || size > 256L * 1024 * 1024 || !(data = (uint8_t *)malloc((size_t)size))) {
        fclose(f);
        return set_err(m, size < 52 ? ERROR_OBJECT_WRONG_TYPE : ERROR_NO_FREE_STORE), 0;
    }
    if (fread(data, 1, (size_t)size, f) != (size_t)size) {
        fclose(f);
        free(data);
        return set_err(m, ERROR_OBJECT_NOT_FOUND), 0;
    }
    fclose(f);
    if (memcmp(data, "\177ELF", 4) != 0) {
        free(data);
        qrx_mos_log(m, "LoadSeg(\"%s\"): not a MorphOS ELF object", name);
        return set_err(m, ERROR_OBJECT_WRONG_TYPE), 0;
    }
    saved = (qrx_mos_section_t *)malloc(sizeof(m->sec));
    mine = (qrx_mos_section_t *)malloc(sizeof(m->sec));
    if (!saved || !mine) {
        free(saved);
        free(mine);
        free(data);
        return set_err(m, ERROR_NO_FREE_STORE), 0;
    }
    memcpy(saved, m->sec, sizeof(m->sec));
    snsec = m->nsec; sentry = m->entry; ssda = m->sda_base; sabox = (uint32_t)m->has_abox;
    memset(m->sec, 0, sizeof(m->sec));
    st = qrx_mos_load(m, data, (uint32_t)size);
    memcpy(mine, m->sec, sizeof(m->sec));
    nsec = m->nsec;
    memcpy(m->sec, saved, sizeof(m->sec));
    m->nsec = snsec; m->entry = sentry; m->sda_base = ssda; m->has_abox = (int)sabox;
    free(saved);
    free(data);
    if (st != QRX_MOS_OK) {
        qrx_mos_log(m, "LoadSeg(\"%s\"): %s (%s)", name, qrx_mos_status_string(st), m->error);
        free(mine);
        return set_err(m, ERROR_OBJECT_WRONG_TYPE), 0;
    }
    for (k = 0; k < nsec; k++)
        if (mine[k].base) {
            if (!first)
                first = mine[k].base;
            if (m->trace)
                qrx_mos_log(m, "LoadSeg(\"%s\"): %s at 0x%08x, %u bytes", name, mine[k].name,
                            mine[k].base, mine[k].size);
        }
    free(mine);
    qrx_mos_jit_flush(m);    /* new PPC code, maybe where translated code was */
    return first ? (first - 4u) >> 2 : 0;
}

/* UnLoadSeg(seglist D1): the sections stay (they came from qrx_mos_load's allocations, which
 * keep no record of their start) */
static uint32_t d_unloadseg(qrx_mos_t *m)
{
    (void)m;
    return 1;
}

/* StartNotify(NotifyRequest D1): accepted, but no notification is ever sent (Directory Opus
 * watches its listers' directories and refreshes them itself as well) */
static uint32_t d_startnotify(qrx_mos_t *m)
{
    (void)m;
    return 1;
}

static uint32_t d_endnotify(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

/* the device a --mount handler serves: its guest DeviceNode's dn_Name */
static int dl_is_hbdev(qrx_mos_t *m, const char *name)
{
    uint32_t b = RD32(m->hb_devnode + 40) << 2, n, i;
    if (!b || !qrx_mos_valid(m, b, 1))
        return 0;
    n = qrx_mos_rd8(m, b);
    if (n != strlen(name))
        return 0;
    for (i = 0; i < n; i++)
        if (tolower(qrx_mos_rd8(m, b + 1 + i)) != tolower((unsigned char)name[i]))
            return 0;
    return 1;
}

static uint32_t d_lockdoslist(qrx_mos_t *m)
{
    uint32_t prev, e, k;
    if (!dl_head)
        dl_head = qrx_mos_perm(m, 44, 4);
    if (!dl_head)
        return 0;
    /* the last list goes (a program keeps no entry past UnLockDosList) */
    for (e = RD32(dl_head) << 2, k = 0; e && k < 512; k++) {
        uint32_t next = RD32(e) << 2;
        if (e != m->hb_devnode)           /* the --mount handler's own DeviceNode stays */
            qrx_mos_dealloc(m, e);
        e = next;
    }
    WR32(dl_head, 0);
    prev = dl_head;
#ifdef __AROS__
    {
        BPTR ram = Lock((CONST_STRPTR)"RAM:", SHARED_LOCK);   /* mounts "Ram Disk" */
        struct DosList *dl;
        if (ram)
            UnLock(ram);
        dl = LockDosList(LDF_READ | LDF_ALL);
        while ((dl = NextDosEntry(dl, LDF_ALL)) != NULL) {
            char nm[104];
            int len = dl->dol_Name ? AROS_BSTR_strlen(dl->dol_Name) : 0;
            uint32_t t = dl->dol_Type == DLT_VOLUME ? DLT_VOLUME
                       : dl->dol_Type == DLT_DEVICE ? DLT_DEVICE : DLT_DIRECTORY;
            if (len > 0 && len < (int)sizeof(nm)) {
                memcpy(nm, AROS_BSTR_ADDR(dl->dol_Name), (size_t)len);
                nm[len] = 0;
                if (t == DLT_DEVICE && m->hb_devnode && dl_is_hbdev(m, nm)) {
                    WR32(m->hb_devnode, 0);           /* the handler finds its own DeviceNode */
                    WR32(prev, m->hb_devnode >> 2);   /* (NG-nfs-handler ends when it is gone) */
                    prev = m->hb_devnode;
                } else
                    dl_add(m, &prev, nm, t, dl->dol_Task);
            }
        }
        UnLockDosList(LDF_READ | LDF_ALL);
    }
#else
    for (k = 0; k < m->nassigns; k++)
        dl_add(m, &prev, m->assigns[k].name, DLT_VOLUME, NULL);
#endif
    return dl_head;
}

static int dl_match(uint32_t type, uint32_t flags)
{
    if (type == DLT_DEVICE)
        return (flags & LDF_DEVICES) != 0;
    if (type == DLT_VOLUME)
        return (flags & LDF_VOLUMES) != 0;
    return (flags & LDF_ASSIGNS) != 0;
}

/* NextDosEntry(dlist D1, flags D2): the next entry of those kinds, or 0 */
static uint32_t d_nextdosentry(qrx_mos_t *m)
{
    uint32_t e = QRX_D(1), k;
    if (!e || !qrx_mos_valid(m, e, 44))
        return 0;
    for (k = 0; k < 512; k++) {
        e = RD32(e) << 2;
        if (!e || !qrx_mos_valid(m, e, 44))
            return 0;
        if (dl_match(RD32(e + 4), QRX_D(2)))
            return e;
    }
    return 0;
}

/* FindDosEntry(dlist D1, name D2, flags D3): the entry of that name (no colon), or 0 */
static uint32_t d_finddosentry(qrx_mos_t *m)
{
    char want[108], have[108];
    uint32_t e = QRX_D(1), k, j, b;
    size_t n;
    qrx_mos_str(m, QRX_D(2), want, sizeof(want));
    n = strcspn(want, ":");
    want[n] = 0;
    for (k = 0; e && k < 512 && qrx_mos_valid(m, e, 44); k++) {
        e = RD32(e) << 2;
        if (!e || !qrx_mos_valid(m, e, 44))
            return 0;
        b = RD32(e + 40) << 2;
        n = qrx_mos_rd8(m, b);
        if (n >= sizeof(have))
            continue;
        for (j = 0; j < n; j++)
            have[j] = (char)qrx_mos_rd8(m, b + 1 + j);
        have[n] = 0;
        if (dl_match(RD32(e + 4), QRX_D(3)) && !strcasecmp(have, want))
            return e;
    }
    return 0;
}

static uint32_t d_unlockdoslist(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

/* ReplyPkt(packet, res1, res2): the results, dp_Port the handler's port, to the reply port */
static uint32_t d_replypkt(qrx_mos_t *m)
{
    uint32_t dp = QRX_D(1), port, msg;
    if (!qrx_mos_valid(m, dp, 48))
        return 0;
    WR32(dp + 12, QRX_D(2));
    WR32(dp + 16, QRX_D(3));
    port = RD32(dp + 4);
    msg = RD32(dp);
    WR32(dp + 4, m->process + 92);
    if (!port || !msg)
        return 0;
    if (m->hb_put && m->hb_put(m, port, msg))
        return 0;
    qrx_mos_put_msg(m, port, msg);
    return 0;
}

static uint32_t d_deletefile(qrx_mos_t *m)
{
    char name[QRX_MOS_PATH], host[QRX_MOS_PATH * 2];
    struct stat st;
    qrx_mos_str(m, QRX_D(1), name, sizeof(name));
    if (!host_path(m, name, host, sizeof(host)))
        return set_err(m, ERROR_OBJECT_NOT_FOUND), 0;
    if (stat(host, &st) != 0)
        return set_err(m, errno_to_dos(errno)), 0;
    if (!S_ISDIR(st.st_mode)) {
        /* still open here: AmigaDOS would refuse (object in use) and a Unix
         * program (Gecko's anonymous temporary files) expects the name to go
         * while the file stays; it goes with its last Close.  Deleting it on
         * the host now broke the open handle on AROS's host file system. */
        uint32_t i;
        int open = 0;
        for (i = 0; i < QRX_MOS_MAX_FILES; i++)
            if (m->files[i].used && m->files[i].host && !strcmp(m->files[i].host, host)) {
                m->files[i].delete_on_close = 1;
                open = 1;
            }
        if (open)
            return DOSTRUE;
    }
    if ((S_ISDIR(st.st_mode) ? rmdir(host) : unlink(host)) != 0)
        return set_err(m, errno_to_dos(errno)), 0;
    return DOSTRUE;
}

static uint32_t d_rename(qrx_mos_t *m)
{
    char a[QRX_MOS_PATH], b[QRX_MOS_PATH];
    char ha[QRX_MOS_PATH * 2], hb[QRX_MOS_PATH * 2];
    qrx_mos_str(m, QRX_D(1), a, sizeof(a));
    qrx_mos_str(m, QRX_D(2), b, sizeof(b));
    if (!host_path(m, a, ha, sizeof(ha)) || !host_path(m, b, hb, sizeof(hb)))
        return set_err(m, ERROR_OBJECT_NOT_FOUND), 0;
    if (rename(ha, hb) != 0)
        return set_err(m, errno_to_dos(errno)), 0;
    return DOSTRUE;
}

static uint32_t d_lock(qrx_mos_t *m)
{
    char name[QRX_MOS_PATH], host[QRX_MOS_PATH * 2], full[QRX_MOS_PATH];
    struct stat st;
    qrx_mos_str(m, QRX_D(1), name, sizeof(name));
    if (!host_path(m, name, host, sizeof(host)))
        return set_err(m, ERROR_DIR_NOT_FOUND), 0;
    if (stat(host, &st) != 0) {
        set_err(m, errno_to_dos(errno));
        if (m->trace)
            qrx_mos_log(m, "Lock(\"%s\" -> %s): %s", name, host, strerror(errno));
        return 0;
    }
    amiga_full_name(m, name, full, sizeof(full));
    return lock_new(m, host, full, QRX_D(2));
}

int qrx_mos_dos_host_path(qrx_mos_t *m, const char *amiga, char *out, size_t size)
{
    return host_path(m, amiga, out, size);
}

uint32_t qrx_mos_dos_lock_path(qrx_mos_t *m, const char *name)
{
    char host[QRX_MOS_PATH * 2], full[QRX_MOS_PATH];
    struct stat st;
    if (!host_path(m, name, host, sizeof(host)) || stat(host, &st) != 0)
        return 0;
    amiga_full_name(m, name, full, sizeof(full));
    return lock_new(m, host, full, (uint32_t)-2);   /* SHARED_LOCK */
}

static uint32_t d_unlock(qrx_mos_t *m)
{
    if (QRX_D(1) == m->prog_dir_lock)
        return 0;
    lock_free(m, QRX_D(1));
    return 0;
}

static uint32_t d_duplock(qrx_mos_t *m)
{
    qrx_mos_lock_t *l = lock_get(m, QRX_D(1));
    if (!QRX_D(1))
        return m->cur_dir ? lock_new(m, lock_path(m, m->cur_dir),
                                     lock_get(m, m->cur_dir)->name, (uint32_t)-2)
                          : lock_new(m, cwd_host(), "", (uint32_t)-2);
    if (!l)
        return set_err(m, ERROR_OBJECT_NOT_FOUND), 0;
    return lock_new(m, l->path, l->name, (uint32_t)-2);
}

static uint32_t amiga_days(time_t t, uint32_t *minute, uint32_t *tick)
{
    long s = (long)t - 252460800L;
    if (s < 0)
        s = 0;
    if (minute)
        *minute = (uint32_t)((s % 86400L) / 60L);
    if (tick)
        *tick = (uint32_t)((s % 60L) * 50L);
    return (uint32_t)(s / 86400L);
}

static void fill_fib(qrx_mos_t *m, uint32_t fib, const char *name,
                     const struct stat *st)
{
    uint32_t i, minute, tick, days;
    int dir = S_ISDIR(st->st_mode);
    uint32_t prot = 0;
    for (i = 0; i < 260; i++)
        qrx_mos_wr8(m, fib + i, 0);
    WR32(fib + 0, (uint32_t)st->st_ino);
    WR32(fib + 4, dir ? 2u : (uint32_t)-3);
    bstr_store(m, fib + 8, name);
    /* Amiga protection bits are active-low for RWED. */
    if (!(st->st_mode & S_IRUSR)) prot |= 8;
    if (!(st->st_mode & S_IWUSR)) prot |= 4 | 1;
    if (!(st->st_mode & S_IXUSR) && !dir) prot |= 2;
    WR32(fib + 116, prot);
    WR32(fib + 120, dir ? 2u : (uint32_t)-3);
    WR32(fib + 124, (uint32_t)st->st_size);
    WR32(fib + 128, (uint32_t)((st->st_size + 511) / 512));
    /* fib_Size64 and fib_NumBlocks64 (MorphOS V51) in fib_Reserved */
    WR32(fib + 228, (uint32_t)((uint64_t)st->st_size >> 32));
    WR32(fib + 232, (uint32_t)st->st_size);
    WR32(fib + 236, (uint32_t)(((uint64_t)st->st_size + 511) / 512 >> 32));
    WR32(fib + 240, (uint32_t)(((uint64_t)st->st_size + 511) / 512));
    days = amiga_days(st->st_mtime, &minute, &tick);
    WR32(fib + 132, days);
    WR32(fib + 136, minute);
    WR32(fib + 140, tick);
    /* FileInfoBlock names are C strings at fib_FileName on MorphOS/AOS3
     * (the BSTR form is the packet level); store the C form. */
    {
        size_t n = strlen(name);
        if (n > 107)
            n = 107;
        qrx_mos_put(m, fib + 8, name, (uint32_t)n);
        qrx_mos_wr8(m, fib + 8 + (uint32_t)n, 0);
    }
}

static const char *base_name(const char *path)
{
    const char *s = strrchr(path, '/');
    const char *c = strrchr(path, ':');
    if (c && (!s || c > s))
        s = c;
    return s ? s + 1 : path;
}

static uint32_t d_examine(qrx_mos_t *m)
{
    qrx_mos_lock_t *l = lock_get(m, QRX_D(1));
    struct stat st;
    const char *nm;
    if (!l)
        return set_err(m, ERROR_OBJECT_NOT_FOUND), 0;
    {   /* this file open for writing here: its size up to date (only these streams: flushing
         * all of the C library's streams took every stream's lock on AROS) */
        uint32_t i;
        for (i = 0; i < QRX_MOS_MAX_FILES; i++)
            if (m->files[i].used && !m->files[i].is_std && m->files[i].host &&
                strcmp(m->files[i].host, l->path) == 0)
                fflush(m->files[i].fp);
    }
    if (stat(l->path, &st) != 0)
        return set_err(m, errno_to_dos(errno)), 0;
    nm = base_name(l->name);
    if (!nm[0])
        nm = base_name(l->path);
    fill_fib(m, QRX_D(2), nm, &st);
    if (l->dir) {
        closedir((DIR *)l->dir);
        l->dir = NULL;
    }
    l->dir_done = 0;
    return DOSTRUE;
}

static uint32_t d_exnext(qrx_mos_t *m)
{
    qrx_mos_lock_t *l = lock_get(m, QRX_D(1));
    struct dirent *de;
    if (!l)
        return set_err(m, ERROR_OBJECT_NOT_FOUND), 0;
    /* past the last entry ExNext answers ERROR_NO_MORE_ENTRIES again, as AmigaOS does (the FIB
     * stays at the end), until the next Examine; it started over before, and AmiBinkD's outbound
     * scan, which calls it once more, went round for ever */
    if (l->dir_done)
        return set_err(m, ERROR_NO_MORE_ENTRIES), 0;
    if (!l->dir) {
        l->dir = opendir(l->path);
        if (!l->dir)
            return set_err(m, ERROR_OBJECT_WRONG_TYPE), 0;
    }
    while ((de = readdir((DIR *)l->dir)) != NULL) {
        char p[QRX_MOS_PATH * 2];
        struct stat st;
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
            continue;
        join(p, sizeof(p), l->path, de->d_name);
        if (stat(p, &st) != 0)
            continue;
        fill_fib(m, QRX_D(2), de->d_name, &st);
        return DOSTRUE;
    }
    closedir((DIR *)l->dir);
    l->dir = NULL;
    l->dir_done = 1;
    set_err(m, ERROR_NO_MORE_ENTRIES);
    return 0;
}

static uint32_t d_examinefh(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    struct stat st;
    if (!f)
        return set_err(m, ERROR_OBJECT_WRONG_TYPE), 0;
    /* the size must include what still sits in the stdio buffer: sqlite
     * checks a journal's size right after writing its header */
    fflush(f->fp);
    if (fstat(fileno(f->fp), &st) != 0)
        return set_err(m, ERROR_OBJECT_WRONG_TYPE), 0;
    /* the real name: libnix' fstat() makes st_ino from it, and sqlite
     * tells its databases apart by st_dev/st_ino (an empty name made all
     * of them one file, shared-locked by the other connections: BUSY) */
    fill_fib(m, QRX_D(2), f->host ? base_name(f->host) : "", &st);
    return DOSTRUE;
}

/* ExAll(lock D1, buffer D2, size D3, type D4, control D5): as many
 * ExAllData entries as fit; DOSTRUE while more remain. */
static uint32_t d_exall(qrx_mos_t *m)
{
    static const uint32_t esize[] = { 0, 8, 12, 16, 20, 32, 36, 40 };
    qrx_mos_lock_t *l = lock_get(m, QRX_D(1));
    uint32_t buf = QRX_D(2), size = QRX_D(3), type = QRX_D(4), ctl = QRX_D(5);
    uint32_t pos = 0, prev = 0, count = 0, fixed;
    struct dirent *de;
    if (!l || !buf || type < 1 || type > 7) {
        set_err(m, type > 7 ? ERROR_BAD_NUMBER : ERROR_OBJECT_NOT_FOUND);
        return 0;
    }
    fixed = esize[type];
    if (!l->dir && !(l->dir = opendir(l->path)))
        return set_err(m, ERROR_OBJECT_WRONG_TYPE), 0;
    for (;;) {
        long here = telldir((DIR *)l->dir);
        char p[QRX_MOS_PATH * 2];
        struct stat st;
        uint32_t e, nlen, need, minute, tick, days;
        if (!(de = readdir((DIR *)l->dir)))
            break;
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
            continue;
        join(p, sizeof(p), l->path, de->d_name);
        if (stat(p, &st) != 0)
            continue;
        nlen = (uint32_t)strlen(de->d_name) + 1u;
        need = (fixed + nlen + 3u + (type >= 6 ? 1u : 0u)) & ~3u;
        if (pos + need > size) {
            seekdir((DIR *)l->dir, here);   /* the next call starts with it */
            if (!count) {
                set_err(m, ERROR_NO_FREE_STORE);
                return 0;
            }
            if (ctl)
                WR32(ctl, count);
            return DOSTRUE;
        }
        e = buf + pos;
        memset(m->mem + e, 0, need);
        WR32(e + 4, e + fixed);
        qrx_mos_put(m, e + fixed, de->d_name, nlen);
        if (type >= 2) WR32(e + 8, S_ISDIR(st.st_mode) ? 2u : (uint32_t)-3);
        if (type >= 3) WR32(e + 12, (uint32_t)st.st_size);
        if (type >= 5) {
            days = amiga_days(st.st_mtime, &minute, &tick);
            WR32(e + 20, days);
            WR32(e + 24, minute);
            WR32(e + 28, tick);
        }
        if (type >= 6) WR32(e + 32, e + fixed + nlen - 1u);   /* an empty comment */
        if (prev)
            WR32(prev, e);
        prev = e;
        pos += need;
        count++;
    }
    closedir((DIR *)l->dir);
    l->dir = NULL;
    if (ctl)
        WR32(ctl, count);
    set_err(m, ERROR_NO_MORE_ENTRIES);
    return 0;
}

static uint32_t d_exallend(qrx_mos_t *m)
{
    qrx_mos_lock_t *l = lock_get(m, QRX_D(1));
    if (l && l->dir) {
        closedir((DIR *)l->dir);
        l->dir = NULL;
    }
    return 0;
}

/* MorphOS' 64-bit calls: SystemV entries, r3 = DOSBase.  The 32-bit
 * functions do the work, with their register arguments set. */
static uint32_t sysv2(qrx_mos_t *m, uint32_t (*fn)(qrx_mos_t *))
{
    qrx_mos_setreg(m, QRX_MOS_EH_D(1), QRX_R(4));
    qrx_mos_setreg(m, QRX_MOS_EH_D(2), QRX_R(5));
    return fn(m);
}

static uint32_t d_examine64(qrx_mos_t *m) { return sysv2(m, d_examine); }
static uint32_t d_exnext64(qrx_mos_t *m) { return sysv2(m, d_exnext); }
static uint32_t d_examinefh64(qrx_mos_t *m) { return sysv2(m, d_examinefh); }

/* Seek64(fh r4, position r5:r6, mode r7): the old position in r3:r4 */
static uint32_t d_seek64(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_R(4));
    int64_t pos = (int64_t)(((uint64_t)QRX_R(5) << 32) | QRX_R(6));
    int32_t mode = (int32_t)QRX_R(7);
    int whence = mode < 0 ? SEEK_SET : mode > 0 ? SEEK_END : SEEK_CUR;
    off_t old;
    if (!f || f->is_std) {
        set_err(m, ERROR_SEEK_ERROR);
        QRX_R(4) = 0xFFFFFFFFu;
        return 0xFFFFFFFFu;
    }
    f->ungot = -1;
    if (f_seek(f, pos, whence, &old) != 0) {
        set_err(m, ERROR_SEEK_ERROR);
        QRX_R(4) = 0xFFFFFFFFu;
        return 0xFFFFFFFFu;
    }
    QRX_R(4) = (uint32_t)(uint64_t)old;
    if (m->trace)
        qrx_mos_log(m, "Seek64(fh %08x fd %d, %lld, %d): old position %lld, now %lld", QRX_R(4), fileno(f->fp), (long long)pos, mode, (long long)old, (long long)f_pos(f));
    return (uint32_t)((uint64_t)old >> 32);
}

static uint32_t d_createdir(qrx_mos_t *m)
{
    char name[QRX_MOS_PATH], host[QRX_MOS_PATH * 2], full[QRX_MOS_PATH];
    qrx_mos_str(m, QRX_D(1), name, sizeof(name));
    if (!host_path(m, name, host, sizeof(host)))
        return set_err(m, ERROR_DIR_NOT_FOUND), 0;
    if (mkdir(host, 0777) != 0)
        return set_err(m, errno_to_dos(errno)), 0;
    amiga_full_name(m, name, full, sizeof(full));
    return lock_new(m, host, full, (uint32_t)-1);
}

static uint32_t d_currentdir(qrx_mos_t *m)
{
    uint32_t old = m->cur_dir;
    m->cur_dir = QRX_D(1);
    WR32(m->process + 152, m->cur_dir);
    return old;
}

static uint32_t d_ioerr(qrx_mos_t *m)
{
    return m->io_err;
}

static uint32_t d_setioerr(qrx_mos_t *m)
{
    uint32_t old = m->io_err;
    set_err(m, QRX_D(1));
    return old;
}

static uint32_t d_exit(qrx_mos_t *m)
{
    if (m->cur != 0) { /* Exit() ends the calling process only */
        qrx_mos_end_task(m, m->cur);
        return 0;
    }
    m->exit_code = QRX_D(1);
    m->exited = 1;
    return 0;
}

/* NP_* tags (NP_Dummy = TAG_USER + 1000). */
#define NP_SEGLIST 0x800003E9u
#define NP_ENTRY 0x800003EBu
#define NP_INPUT 0x800003ECu
#define NP_OUTPUT 0x800003EDu
#define NP_ERROR 0x800003F0u
#define NP_CURRENTDIR 0x800003F2u
#define NP_STACKSIZE 0x800003F3u
#define NP_NAME 0x800003F4u
#define NP_PRIORITY 0x800003F5u
#define NP_ARGUMENTS 0x800003FDu
#define NP_EXITCODE 0x80000400u
#define NP_EXITDATA 0x80000401u
#define NP_USERDATA 0x80000403u
#define NP_TASKMSGPORT 0x80000405u
#define NP_PPC_ARG1 0x8000044Du    /* ..NP_PPC_ARG8 = +7: r3..r10 of a PPC entry */
#define NP_PPCSTACKSIZE 0x80000455u

static int tag_get(qrx_mos_t *m, uint32_t list, uint32_t tag, uint32_t *val)
{
    uint32_t guard = 0;
    while (list && guard++ < 4096) {
        uint32_t t = RD32(list), d = RD32(list + 4);
        if (t == 0)
            return 0;
        if (t == 2) { /* TAG_MORE */
            list = d;
            continue;
        }
        if (t == 3) { /* TAG_SKIP */
            list += 8 * (d + 1);
            continue;
        }
        if (t == tag) {
            *val = d;
            return 1;
        }
        list += 8;
    }
    return 0;
}

static uint32_t d_createnewproc(qrx_mos_t *m)
{
    uint32_t tags = QRX_D(1), entry = 0, v, p, stack = 256u * 1024u;
    char name[64] = "New Process";
    if (!tag_get(m, tags, NP_ENTRY, &entry) && m->cpu68_run && tag_get(m, tags, NP_SEGLIST, &v) && v)
        entry = (v << 2) + 4u;   /* QRXOS3: a 68k seglist starts at its first segment's code */
    if (!entry) {
        if (tag_get(m, tags, NP_SEGLIST, &v))
            qrx_mos_log(m, "CreateNewProc with NP_Seglist is not supported");
        set_err(m, ERROR_OBJECT_WRONG_TYPE);
        return 0;
    }
    if (tag_get(m, tags, NP_NAME, &v))
        qrx_mos_str(m, v, name, sizeof(name));
    if (tag_get(m, tags, NP_STACKSIZE, &v) && v > stack)
        stack = v;
    if (tag_get(m, tags, NP_PPCSTACKSIZE, &v) && v > stack)
        stack = v;
    {
        /* MorphOS' libnix gives a new pthread the stack size of the task that creates it, and
         * BlueFox runs on a 16 MiB stack: each of its ~70 threads asked for 16 MiB, over a
         * gigabyte, and <audio> (more threads) ran the heap out. Threads that need more ask
         * for it explicitly; the cap is QRX_MOS_MAXSTACK MiB (default 4). */
        static uint32_t cap;
        if (!cap) {
            const char *e = getenv("QRX_MOS_MAXSTACK");
            cap = (e && atoi(e) > 0 ? (uint32_t)atoi(e) : 4u) << 20;
        }
        if (stack > cap)
            stack = cap;
    }
    p = qrx_mos_spawn(m, entry, 0, name, stack, 0);
    if (!p) {
        set_err(m, ERROR_NO_FREE_STORE);
        return 0;
    }
    {
        int i = qrx_mos_task_index(m, p), k;
        for (k = 0; k < 8 && i >= 0; k++)
            if (tag_get(m, tags, NP_PPC_ARG1 + (uint32_t)k, &v))
                m->tasks[i].cpu.gpr[3 + k] = v;
    }
    if (tag_get(m, tags, NP_USERDATA, &v))
        WR32(p + 88, v);                       /* tc_UserData */
    if (tag_get(m, tags, NP_TASKMSGPORT, &v) && v) {
        /* a message port for the new task, its pointer stored for the caller
         * (the task's own pr_MsgPort serves) */
        WR32(v, p + 92);
    }
    if (tag_get(m, tags, NP_INPUT, &v))
        WR32(p + 156, v);
    if (tag_get(m, tags, NP_OUTPUT, &v))
        WR32(p + 160, v);
    if (tag_get(m, tags, NP_ERROR, &v))
        WR32(p + 224, v);
    if (tag_get(m, tags, NP_CURRENTDIR, &v)) {
        int i = qrx_mos_task_index(m, p);
        WR32(p + 152, v);
        if (i >= 0)
            m->tasks[i].cur_dir = v;
    }
    if (tag_get(m, tags, NP_PRIORITY, &v))
        qrx_mos_wr8(m, p + 9, (uint8_t)v);
    if (tag_get(m, tags, NP_ARGUMENTS, &v)) {
        int i = qrx_mos_task_index(m, p);
        WR32(p + 204, v);
        if (m->cpu68_run && i >= 0 && v) {
            /* the entry gets the argument line in A0, its length in D0
             * (SDL's threads parse their data pointer from it: AmiDuke) */
            char a[256];
            qrx_mos_str(m, v, a, sizeof(a));
            m->tasks[i].cpu.gpr[QRX_M68_A(0)] = v;
            m->tasks[i].cpu.gpr[QRX_M68_D(0)] = (uint32_t)strlen(a);
        }
    }
    if (tag_get(m, tags, NP_EXITCODE, &v))
        WR32(p + 196, v);                      /* pr_ExitCode (kept: not called at the end) */
    if (tag_get(m, tags, NP_EXITDATA, &v))
        WR32(p + 200, v);                      /* pr_ExitData: bebbosshd's shell task finds its channel there */
    return p;
}

/* CreateProc(D1 name, D2 pri, D3 seglist, D4 stack): the BCPL-era call; the new process'
 * pr_MsgPort (process + 92) is its answer. 68k seglists only (QRXOS3). */
static uint32_t d_createproc(qrx_mos_t *m)
{
    char name[64] = "New Process";
    uint32_t seg = QRX_D(3), stack = QRX_D(4), p;
    if (!m->cpu68_run || !seg) {
        set_err(m, ERROR_OBJECT_WRONG_TYPE);
        return 0;
    }
    if (QRX_D(1))
        qrx_mos_str(m, QRX_D(1), name, sizeof(name));
    if (stack < 4096u)
        stack = 4096u;
    if (stack > (4u << 20))
        stack = 4u << 20;
    p = qrx_mos_spawn(m, (seg << 2) + 4u, 0, name, stack, 0);
    if (!p) {
        set_err(m, ERROR_NO_FREE_STORE);
        return 0;
    }
    qrx_mos_wr8(m, p + 9, (uint8_t)QRX_D(2));
    m->keep_tasks = 1;      /* a program that detaches so ends at once; its process runs on */
    return p + 92u;
}

static uint32_t d_datestamp(qrx_mos_t *m)
{
    struct timeval tv;
    uint32_t ds = QRX_D(1), minute, tick, days;
    gettimeofday(&tv, NULL);
    days = amiga_days(tv.tv_sec, &minute, &tick);
    tick += (uint32_t)(tv.tv_usec / 20000);
    WR32(ds, days);
    WR32(ds + 4, minute);
    WR32(ds + 8, tick);
    return ds;
}

static int delay_over(qrx_mos_t *m, void *arg)
{
    return qrx_mos_now_ms() >= *(uint64_t *)arg;
}

static uint32_t d_delay(qrx_mos_t *m)
{
    uint32_t ticks = QRX_D(1);
    struct timespec ts;
    if (ticks > 50u * 3600u)
        ticks = 50u * 3600u;
    if (qrx_mos_can_block(m)) { /* let the other tasks run meanwhile */
        m->block = QRX_MOS_BLOCK_SLEEP;
        m->block_until = qrx_mos_now_ms() + (uint64_t)ticks * 20u;
        return 0;
    }
    if (m->ext_magic && m->depth > 1 && ticks) {
        /* QRXOS4, in a nested call (Odyssey's exit, from a hook, polls with Delay(1) until its
         * threads end): the other tasks run meanwhile, as in a nested Wait */
        uint64_t until = qrx_mos_now_ms() + (uint64_t)ticks * 20u, now;
        qrx_mos_nested_until(m, delay_over, &until, until);
        if ((now = qrx_mos_now_ms()) >= until)
            return 0;
        ticks = (uint32_t)((until - now + 19u) / 20u);
    }
    ts.tv_sec = (time_t)(ticks / 50u);
    ts.tv_nsec = (long)(ticks % 50u) * 20000000L;
    fflush(stdout);
    nanosleep(&ts, NULL);
    return 0;
}

static uint32_t d_parentdir(qrx_mos_t *m)
{
    qrx_mos_lock_t *l = lock_get(m, QRX_D(1));
    char host[QRX_MOS_PATH * 2], name[QRX_MOS_PATH];
    char *s;
    if (!l)
        return set_err(m, ERROR_OBJECT_NOT_FOUND), 0;
    snprintf(name, sizeof(name), "%s", l->name);
    s = strrchr(name, '/');
    if (s)
        *s = 0;
    else if ((s = strchr(name, ':')) != NULL && s[1])
        s[1] = 0;
    else
        return 0; /* root */
    join(host, sizeof(host), l->path, "..");
#ifdef __AROS__
    unix_dots(host);            /* AROS takes ".." as a name: clib4's opendir() failed on it */
#endif
    return lock_new(m, host, name, (uint32_t)-2);
}

static uint32_t d_isinteractive(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    return f && f->interactive ? DOSTRUE : 0;
}

/* fh is Input() with the argument line still in its buffer (qrx_mos_run) */
static int args_left(qrx_mos_t *m, uint32_t fh)
{
    return m->in_args && fh == m->in_fh;
}

static int args_getc(qrx_mos_t *m)
{
    return m->mem[m->argstr + m->arglen - m->in_args--];
}

static uint32_t d_fgetc(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    int c;
    if (!f)
        return (uint32_t)-1;
    if (f->ungot >= 0) {
        c = f->ungot;
        f->ungot = -1;
        return (uint32_t)c;
    }
    if (args_left(m, QRX_D(1)))
        return (uint32_t)args_getc(m);
    if (f->fp == stdin)
        fflush(stdout);
    if (f->past_set)
        return (uint32_t)-1;
    c = fgetc(f->fp);
    return c == EOF ? (uint32_t)-1 : (uint32_t)c;
}

static uint32_t d_fputc(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    if (!f || !f_fill(f))
        return (uint32_t)-1;
    if (fputc((int)(QRX_D(2) & 0xFF), f->fp) == EOF)
        return (uint32_t)-1;
    return QRX_D(2) & 0xFF;
}

static uint32_t d_ungetc(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    int32_t c = (int32_t)QRX_D(2);
    if (!f)
        return 0;
    if (c == -1)
        return DOSTRUE; /* "unget the last character": not tracked */
    f->ungot = c & 0xFF;
    return (uint32_t)c;
}

static uint32_t d_fread(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    uint32_t buf = QRX_D(2), bs = QRX_D(3), n = QRX_D(4);
    uint64_t total = (uint64_t)bs * n;
    if (!f || !bs || total > 0xFFFFFFFFu || !qrx_mos_valid(m, buf, (uint32_t)total))
        return 0;
    if (args_left(m, QRX_D(1))) {
        uint32_t k = 0;
        for (; k < (uint32_t)total && m->in_args; k++)
            m->mem[buf + k] = (uint8_t)args_getc(m);
        if (k < (uint32_t)total && !f->past_set) {
            fflush(stdout);
            k += (uint32_t)fread(m->mem + buf + k, 1, (uint32_t)total - k, f->fp);
        }
        return k / bs;
    }
    if (f->fp == stdin)
        fflush(stdout);
    if (f->past_set)
        return 0;
    return (uint32_t)fread(m->mem + buf, bs, n, f->fp);
}

static uint32_t d_fwrite(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    uint32_t buf = QRX_D(2), bs = QRX_D(3), n = QRX_D(4), r;
    uint64_t total = (uint64_t)bs * n;
    if (!f || !bs || total > 0xFFFFFFFFu || !qrx_mos_valid(m, buf, (uint32_t)total))
        return 0;
    if (!f_fill(f))
        return 0;
    r = (uint32_t)fwrite(m->mem + buf, bs, n, f->fp);
    if (f->is_std)
        fflush(f->fp);
    return r;
}

static uint32_t d_fgets(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    uint32_t buf = QRX_D(2), len = QRX_D(3);
    if (!f || len == 0 || !qrx_mos_valid(m, buf, len))
        return 0;
    if (args_left(m, QRX_D(1))) {
        uint32_t k = 0;
        int c = 0;
        while (k + 1 < len && m->in_args && c != '\n')
            m->mem[buf + k++] = (uint8_t)(c = args_getc(m));
        m->mem[buf + k] = 0;
        return buf;
    }
    if (f->fp == stdin)
        fflush(stdout);
    if (!fgets((char *)m->mem + buf, (int)len, f->fp))
        return 0;
    return buf;
}

static uint32_t d_fputs(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    uint32_t len = qrx_mos_strlen(m, QRX_D(2));
    if (!f || !f_fill(f))
        return (uint32_t)-1;
    if (fwrite(m->mem + QRX_D(2), 1, len, f->fp) != len)
        return (uint32_t)-1;
    if (f->is_std)
        fflush(f->fp);
    return 0;
}

struct fh_out {
    qrx_mos_t *m;
    FILE *fp;
    uint32_t count;
};

static void fh_putc(void *ctx, char c)
{
    struct fh_out *o = (struct fh_out *)ctx;
    fputc(c, o->fp);
    o->count++;
}

static uint32_t vfprintf_to(qrx_mos_t *m, uint32_t fh, uint32_t fmt,
                            uint32_t argv)
{
    qrx_mos_file_t *f = fh_get(m, fh);
    struct fh_out o;
    if (!f)
        return (uint32_t)-1;
    o.m = m;
    o.fp = f->fp;
    o.count = 0;
    /* dos printf arguments are LONGs: emulate by promoting %d to %ld is
     * wrong for RawDoFmt compatibility, so keep RawDoFmt semantics. */
    qrx_mos_rawfmt(m, fmt, argv, fh_putc, &o);
    if (f->is_std)
        fflush(f->fp);
    return o.count;
}

static uint32_t d_vfprintf(qrx_mos_t *m)
{
    return vfprintf_to(m, QRX_D(1), QRX_D(2), QRX_D(3));
}

static uint32_t d_vprintf(qrx_mos_t *m)
{
    return vfprintf_to(m, RD32(m->process + 160), QRX_D(1), QRX_D(2));
}

static uint32_t d_flush(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    if (QRX_D(1) == m->in_fh)
        m->in_args = 0;
    if (f)
        fflush(f->fp);
    return DOSTRUE;
}

static uint32_t d_setvbuf(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

static uint32_t d_putstr(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, RD32(m->process + 160));
    uint32_t len = qrx_mos_strlen(m, QRX_D(1));
    if (!f)
        return (uint32_t)-1;
    fwrite(m->mem + QRX_D(1), 1, len, f->fp);
    fflush(f->fp);
    return 0;
}

static uint32_t d_writechars(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, RD32(m->process + 160));
    uint32_t buf = QRX_D(1), len = QRX_D(2);
    if (!f || !qrx_mos_valid(m, buf, len))
        return (uint32_t)-1;
    fwrite(m->mem + buf, 1, len, f->fp);
    fflush(f->fp);
    return len;
}

/* Get/SetConsoleTask (pr_ConsoleTask 164), Get/SetFileSysTask (pr_FileSystemTask 168): the
 * process' own fields; the Set functions return the old port */
static uint32_t d_getconsoletask(qrx_mos_t *m) { return RD32(m->process + 164); }
static uint32_t d_getfilesystask(qrx_mos_t *m) { return RD32(m->process + 168); }

/* GetDeviceProc(D1 name, D2 previous DevProc): DevProc { dvp_Port, dvp_Lock, dvp_Flags,
 * dvp_DevNode } for the device or assign of a path, the lock on its root (DOpus 5 reads
 * directories so). The handler is the one port of the HLE; a multi-assign gives one entry. */
static uint32_t d_getdeviceproc(qrx_mos_t *m)
{
    char name[QRX_MOS_PATH], dev[QRX_MOS_PATH];
    const char *c;
    uint32_t dp, lock;
    if (QRX_D(2)) {
        /* the previous DevProc: no further entry, and (as on AmigaOS) it is freed here; ixemul
         * leaked a lock for every path otherwise, until the lock table ran full (pdflatex.fmt) */
        uint32_t old = QRX_D(2);
        if (qrx_mos_valid(m, old, 16)) {
            if (RD32(old + 4))
                lock_free(m, RD32(old + 4));
            qrx_mos_dealloc(m, old);
        }
        return set_err(m, ERROR_NO_MORE_ENTRIES), 0;
    }
    qrx_mos_str(m, QRX_D(1), name, sizeof(name));
    c = strchr(name, ':');
    if (c)
        snprintf(dev, sizeof(dev), "%.*s", (int)(c - name + 1), name);
    else
        snprintf(dev, sizeof(dev), "%s", "");   /* relative: the current directory's */
    lock = qrx_mos_dos_lock_path(m, dev);
    if (!lock)
        return set_err(m, ERROR_OBJECT_NOT_FOUND), 0;
    dp = qrx_mos_alloc(m, 16, MEMF_CLEAR);
    if (!dp) {
        lock_free(m, lock);
        return 0;
    }
    WR32(dp, handler_port(m));
    WR32(dp + 4, lock);
    return dp;
}

/* FreeDeviceProc(D1 DevProc) */
static uint32_t d_freedeviceproc(qrx_mos_t *m)
{
    uint32_t dp = QRX_D(1);
    if (!dp || !qrx_mos_valid(m, dp, 16))
        return 0;
    if (RD32(dp + 4))
        lock_free(m, RD32(dp + 4));
    qrx_mos_dealloc(m, dp);
    return 0;
}

static uint32_t d_setconsoletask(qrx_mos_t *m)
{
    uint32_t old = RD32(m->process + 164);
    WR32(m->process + 164, QRX_D(1));
    return old;
}

static uint32_t d_setfilesystask(qrx_mos_t *m)
{
    uint32_t old = RD32(m->process + 168);
    WR32(m->process + 168, QRX_D(1));
    return old;
}

static uint32_t d_selectinput(qrx_mos_t *m)
{
    uint32_t old = RD32(m->process + 156);
    WR32(m->process + 156, QRX_D(1));
    return old;
}

static uint32_t d_selectoutput(qrx_mos_t *m)
{
    uint32_t old = RD32(m->process + 160);
    WR32(m->process + 160, QRX_D(1));
    return old;
}

/* the name NameFromLock gives: the full one with its volume, as AmigaOS does. In QRX OS One 64 the
 * lock's host path is an AROS path with its volume (QRXSYS:OS4/...), which is that name; the name it
 * was locked by can be "PROGDIR:x" or relative (Pragtical looked for a '/' in its own name and found
 * none). Elsewhere the host path is the host's, so the guest's name stays. */
static const char *lock_fullname(const qrx_mos_lock_t *l)
{
#ifdef __AROS__
    if (l->path[0] && strchr(l->path, ':') &&
        (!l->name[0] || !strchr(l->name, ':') || !strncasecmp(l->name, "PROGDIR:", 8)))
        return l->path;
#endif
    return l->name[0] ? l->name : "PROGDIR:";
}

static uint32_t d_namefromlock(qrx_mos_t *m)
{
    qrx_mos_lock_t *l = lock_get(m, QRX_D(1));
    uint32_t buf = QRX_D(2), len = QRX_D(3);
    const char *name;
    size_t n;
    char cwd[512];
    if (!QRX_D(1)) {
        /* lock 0: here the directory the program was started in (relative names are the host's
         * current directory's); in QRX OS One 64 that is an AROS path with its volume. clib4's
         * getcwd asks for it in a process whose current directory is 0. */
        name = "PROGDIR:";
#ifdef __AROS__
        if (getcwd(cwd, sizeof(cwd)) && strchr(cwd, ':'))
            name = cwd;
#else
        (void)cwd;
#endif
    } else if (!l)
        return set_err(m, ERROR_OBJECT_NOT_FOUND), 0;
    else
        name = lock_fullname(l);
    n = strlen(name);
    if (n + 1 > len)
        return set_err(m, ERROR_LINE_TOO_LONG), 0;
    qrx_mos_put(m, buf, name, (uint32_t)n + 1u);
    return DOSTRUE;
}

/* NameFromFH(fh D1, buffer D2, length D3): the name the file was opened
 * by, made absolute (sqlite opens its journal by this name). */
static uint32_t d_namefromfh(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    uint32_t buf = QRX_D(2), len = QRX_D(3);
    size_t n;
    if (!f || !f->gname)
        return set_err(m, ERROR_OBJECT_WRONG_TYPE), 0;
    n = strlen(f->gname);
    if (n + 1 > len)
        return set_err(m, ERROR_LINE_TOO_LONG), 0;
    qrx_mos_put(m, buf, f->gname, (uint32_t)n + 1u);
    return DOSTRUE;
}

/* ParentOfFH(D1 fh): a shared lock on the drawer the file is in */
static uint32_t d_parentoffh(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    char name[QRX_MOS_PATH], *s;
    uint32_t l;
    if (!f || !f->gname)
        return set_err(m, ERROR_OBJECT_WRONG_TYPE), 0;
    snprintf(name, sizeof(name), "%s", f->gname);
    if ((s = strrchr(name, '/')) != NULL)
        *s = 0;
    else if ((s = strchr(name, ':')) != NULL)
        s[1] = 0;
    else
        return set_err(m, ERROR_OBJECT_NOT_FOUND), 0;
    l = qrx_mos_dos_lock_path(m, name);
    if (!l)
        set_err(m, ERROR_OBJECT_NOT_FOUND);
    return l;
}

/* DupLockFromFH(D1 fh): a shared lock on the open file itself (ixemul's fstat and fchdir) */
static uint32_t d_duplockfromfh(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    uint32_t l;
    if (!f || !f->gname)
        return set_err(m, ERROR_OBJECT_WRONG_TYPE), 0;
    l = qrx_mos_dos_lock_path(m, f->gname);
    if (!l)
        set_err(m, ERROR_OBJECT_NOT_FOUND);
    return l;
}

/* IsFileSystem(D1 name): every volume, device and assign here is a file system */
static uint32_t d_isfilesystem(qrx_mos_t *m)
{
    char name[QRX_MOS_PATH], host[QRX_MOS_PATH * 2];
    qrx_mos_str(m, QRX_D(1), name, sizeof(name));
    return host_path(m, name, host, sizeof(host)) ? DOSTRUE : 0;
}

static uint32_t d_samelock(qrx_mos_t *m)
{
    const char *a = lock_path(m, QRX_D(1)), *b = lock_path(m, QRX_D(2));
    struct stat sa, sb;
    if (!a || !b || stat(a, &sa) || stat(b, &sb))
        return (uint32_t)-1;
    return (sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino) ? 0 : 1;
}

static uint32_t d_setfilesize(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    int32_t pos = (int32_t)QRX_D(2), mode = (int32_t)QRX_D(3);
    long base;
    if (!f)
        return (uint32_t)-1;
    fflush(f->fp);
    if (mode < 0)
        base = 0;
    else if (mode == 0)
        base = (long)f_pos(f);
    else {
        struct stat st;
        fstat(fileno(f->fp), &st);
        base = (long)st.st_size;
    }
    if (ftruncate(fileno(f->fp), base + pos) != 0)
        return (uint32_t)-1;
    if (f->past_set && f->past <= (int64_t)(base + pos)) {   /* inside the file now */
        f->past_set = 0;
        fseeko(f->fp, (off_t)f->past, SEEK_SET);
    }
    return (uint32_t)(base + pos);
}

/* SetFileSize64(base r3, fh r4, pos r5:r6, mode r7): the new size in r3:r4, -1 on failure */
static uint32_t d_setfilesize64(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_R(4));
    int64_t pos = (int64_t)(((uint64_t)QRX_R(5) << 32) | QRX_R(6));
    int32_t mode = (int32_t)QRX_R(7);
    off_t base;
    if (!f || f->is_std) {
        set_err(m, ERROR_SEEK_ERROR);
        QRX_R(4) = 0xFFFFFFFFu;
        return 0xFFFFFFFFu;
    }
    fflush(f->fp);
    if (mode < 0) {
        base = 0;
    } else if (mode == 0) {
        base = f_pos(f);
    } else {
        struct stat st;
        fstat(fileno(f->fp), &st);
        base = st.st_size;
    }
    if (base + pos < 0 || ftruncate(fileno(f->fp), base + (off_t)pos) != 0) {
        set_err(m, errno_to_dos(errno));
        QRX_R(4) = 0xFFFFFFFFu;
        return 0xFFFFFFFFu;
    }
    if (f->past_set && f->past <= (int64_t)(base + pos)) {   /* inside the file now */
        f->past_set = 0;
        fseeko(f->fp, (off_t)f->past, SEEK_SET);
    }
    QRX_R(4) = (uint32_t)(uint64_t)(base + pos);
    return (uint32_t)((uint64_t)(base + pos) >> 32);
}

static const char *fault_text(uint32_t code)
{
    switch (code) {
    case ERROR_NO_FREE_STORE: return "not enough memory available";
    case ERROR_BAD_TEMPLATE: return "bad template";
    case ERROR_BAD_NUMBER: return "bad number";
    case ERROR_REQUIRED_ARG_MISSING: return "required argument missing";
    case ERROR_KEY_NEEDS_ARG: return "value after keyword missing";
    case ERROR_TOO_MANY_ARGS: return "wrong number of arguments";
    case ERROR_LINE_TOO_LONG: return "argument line invalid or too long";
    case ERROR_OBJECT_IN_USE: return "object is in use";
    case ERROR_OBJECT_EXISTS: return "object already exists";
    case ERROR_DIR_NOT_FOUND: return "directory not found";
    case ERROR_OBJECT_NOT_FOUND: return "object not found";
    case ERROR_ACTION_NOT_KNOWN: return "packet request type unknown";
    case ERROR_OBJECT_WRONG_TYPE: return "object is not of required type";
    case ERROR_DIRECTORY_NOT_EMPTY: return "directory not empty";
    case ERROR_SEEK_ERROR: return "seek error";
    case ERROR_WRITE_PROTECTED: return "disk is write-protected";
    case ERROR_NO_MORE_ENTRIES: return "no more entries in directory";
    case ERROR_NOT_IMPLEMENTED: return "function not implemented";
    case ERROR_BREAK: return "***Break";
    }
    return NULL;
}

static uint32_t d_fault(qrx_mos_t *m)
{
    char head[128], out[256];
    uint32_t code = QRX_D(1), buf = QRX_D(3), len = QRX_D(4);
    const char *t = fault_text(code);
    size_t n;
    qrx_mos_str(m, QRX_D(2), head, sizeof(head));
    if (t)
        snprintf(out, sizeof(out), "%s%s%s", head, head[0] ? ": " : "", t);
    else
        snprintf(out, sizeof(out), "%s%sError %u", head, head[0] ? ": " : "", code);
    n = strlen(out);
    if (!len)
        return 0;
    if (n + 1 > len)
        n = len - 1;
    qrx_mos_put(m, buf, out, (uint32_t)n);
    qrx_mos_wr8(m, buf + (uint32_t)n, 0);
    return (uint32_t)n;
}

static uint32_t d_printfault(qrx_mos_t *m)
{
    char head[128];
    const char *t = fault_text(QRX_D(1));
    qrx_mos_file_t *f = fh_get(m, m->err_fh);
    qrx_mos_str(m, QRX_D(2), head, sizeof(head));
    if (!f)
        return 0;
    if (t)
        fprintf(f->fp, "%s%s%s\n", head, head[0] ? ": " : "", t);
    else
        fprintf(f->fp, "%s%sError %u\n", head, head[0] ? ": " : "", QRX_D(1));
    fflush(f->fp);
    return DOSTRUE;
}

static uint32_t d_cli(qrx_mos_t *m)
{
    return m->cli;
}

static uint32_t d_getargstr(qrx_mos_t *m)
{
    return m->argstr;
}

static uint32_t d_setargstr(qrx_mos_t *m)
{
    uint32_t old = m->argstr;
    m->argstr = QRX_D(1);
    return old;
}

static uint32_t copy_out(qrx_mos_t *m, const char *s, uint32_t buf, uint32_t len)
{
    size_t n = strlen(s);
    if (!len)
        return 0;
    if (n + 1 > len) {
        n = len - 1;
        qrx_mos_put(m, buf, s, (uint32_t)n);
        qrx_mos_wr8(m, buf + (uint32_t)n, 0);
        set_err(m, ERROR_LINE_TOO_LONG);
        return 0;
    }
    qrx_mos_put(m, buf, s, (uint32_t)n + 1u);
    return DOSTRUE;
}

static uint32_t d_getprogramname(qrx_mos_t *m)
{
    return copy_out(m, m->progname, QRX_D(1), QRX_D(2));
}

static uint32_t d_getcurrentdirname(qrx_mos_t *m)
{
    /* no current directory of its own: the program's drawer, which relative
     * names find (GLQuake builds "<current dir>/id1" from it; "" made "/id1") */
    qrx_mos_lock_t *l = m->cur_dir ? lock_get(m, m->cur_dir) : NULL;
    return copy_out(m, l ? lock_fullname(l) : "PROGDIR:", QRX_D(1), QRX_D(2));
}

static uint32_t d_getprogramdir(qrx_mos_t *m)
{
    return m->prog_dir_lock;
}

static uint32_t d_getprompt(qrx_mos_t *m)
{
    return copy_out(m, "> ", QRX_D(1), QRX_D(2));
}

/* Record locks: like SFS and FFS, the host filesystem "does not know
 * the action".  libnix' fcntl() then keeps the POSIX locks itself, which
 * lets sqlite upgrade its SHARED lock to EXCLUSIVE; reporting success made
 * libnix treat them as DOS locks and refuse the upgrade (errno 86). */
static uint32_t d_norecords(qrx_mos_t *m)
{
    set_err(m, ERROR_ACTION_NOT_KNOWN);
    return 0;
}

static uint32_t d_setstub(qrx_mos_t *m)
{
    (void)m;
    return DOSTRUE;
}

/* Info(lock, InfoData): a validated DOS volume, 512-byte blocks,
 * 8 GB with 2 GB used (the host volume's real numbers do not matter to
 * programs; they only check that there is room) */
static uint32_t info_fill(qrx_mos_t *m, uint32_t id)
{
    if (!id || !qrx_mos_valid(m, id, 36))
        return 0;
    WR32(id + 0, 0);                  /* id_NumSoftErrors */
    WR32(id + 4, 0);                  /* id_UnitNumber */
    WR32(id + 8, 82);                 /* id_DiskState: ID_VALIDATED */
    WR32(id + 12, 16u * 1024u * 1024u); /* id_NumBlocks */
    WR32(id + 16, 4u * 1024u * 1024u);  /* id_NumBlocksUsed */
    WR32(id + 20, 512);               /* id_BytesPerBlock */
    WR32(id + 24, 0x444F5300u);       /* id_DiskType: ID_DOS_DISK */
    WR32(id + 28, 0);                 /* id_VolumeNode */
    WR32(id + 32, 0);                 /* id_InUse */
    return DOSTRUE;
}

static uint32_t d_info(qrx_mos_t *m)
{
    return info_fill(m, QRX_D(2));
}

/* DoPkt(D1 port, D2 action, D3.. args) to the HLE's handler port (GetDeviceProc's dvp_Port):
 * the packets programs ask a file system about itself (DOpus 5 reads the disk's state so) */
static uint32_t d_dopkt(qrx_mos_t *m)
{
    uint32_t action = QRX_D(2), id = 0;
    switch (action) {
    case 1027:                                  /* ACTION_IS_FILESYSTEM */
        return DOSTRUE;
    case 25:                                    /* ACTION_DISK_INFO(BPTR InfoData) */
        id = QRX_D(3) << 2;
        break;
    case 26:                                    /* ACTION_INFO(lock, BPTR InfoData) */
        id = QRX_D(4) << 2;
        break;
    default:
        qrx_mos_log(m, "DoPkt: action %u not known", action);
        set_err(m, 209);                        /* ERROR_ACTION_NOT_KNOWN */
        return 0;
    }
    return info_fill(m, id);
}

static uint32_t d_checksignal(qrx_mos_t *m)
{
    uint32_t mask = QRX_D(1), got = m->sig_recvd & mask;
    m->sig_recvd &= ~got;
    WR32(m->process + 26, m->sig_recvd);
    return got;
}

static uint32_t d_strtolong(qrx_mos_t *m)
{
    char s[64], *end;
    long v;
    uint32_t i = 0;
    qrx_mos_str(m, QRX_D(1), s, sizeof(s));
    while (s[i] == ' ' || s[i] == '\t')
        i++;
    v = strtol(s + i, &end, 10);
    if (end == s + i)
        return (uint32_t)-1;
    WR32(QRX_D(2), (uint32_t)v);
    return (uint32_t)(end - s);
}

static uint32_t d_filepart(qrx_mos_t *m)
{
    uint32_t p = QRX_D(1), r = p, i;
    char c;
    for (i = 0; (c = (char)qrx_mos_rd8(m, p + i)) != 0; i++)
        if (c == '/' || c == ':')
            r = p + i + 1;
    return r;
}

static uint32_t d_pathpart(qrx_mos_t *m)
{
    uint32_t p = QRX_D(1), r = p, i;
    char c;
    for (i = 0; (c = (char)qrx_mos_rd8(m, p + i)) != 0; i++) {
        if (c == ':')
            r = p + i + 1;
        else if (c == '/')
            r = p + i;
    }
    return r;
}

static uint32_t d_addpart(qrx_mos_t *m)
{
    char dir[QRX_MOS_PATH], file[QRX_MOS_PATH], out[QRX_MOS_PATH * 2];
    size_t n;
    qrx_mos_str(m, QRX_D(1), dir, sizeof(dir));
    qrx_mos_str(m, QRX_D(2), file, sizeof(file));
    if (strchr(file, ':'))
        snprintf(out, sizeof(out), "%s", file);
    else {
        n = strlen(dir);
        if (n == 0 || dir[n - 1] == ':' || dir[n - 1] == '/')
            snprintf(out, sizeof(out), "%s%s", dir, file);
        else
            snprintf(out, sizeof(out), "%s/%s", dir, file);
    }
    return copy_out(m, out, QRX_D(1), QRX_D(3));
}

/* Environment variables live in the host environment, prefixed. */
static uint32_t d_getvar(qrx_mos_t *m)
{
    char name[128], key[160];
    const char *v;
    qrx_mos_str(m, QRX_D(1), name, sizeof(name));
    snprintf(key, sizeof(key), "QRXMOS_%s", name);
    v = getenv(key);
    if (m->trace)
        qrx_mos_log(m, "GetVar(\"%s\") -> %s", name, v ? v : "(unset)");
    if (!v) {
        set_err(m, ERROR_OBJECT_NOT_FOUND);
        return (uint32_t)-1;
    }
    if (!QRX_D(3))
        return 0;
    {
        size_t n = strlen(v);
        if (n + 1 > QRX_D(3))
            n = QRX_D(3) - 1;
        qrx_mos_put(m, QRX_D(2), v, (uint32_t)n);
        qrx_mos_wr8(m, QRX_D(2) + (uint32_t)n, 0);
        return (uint32_t)n;
    }
}

static uint32_t d_setvar(qrx_mos_t *m)
{
    char name[128], key[160], val[1024];
    qrx_mos_str(m, QRX_D(1), name, sizeof(name));
    qrx_mos_str(m, QRX_D(2), val, sizeof(val));
    snprintf(key, sizeof(key), "QRXMOS_%s", name);
    return setenv(key, val, 1) == 0 ? DOSTRUE : 0;
}

/* FindVar(name D1, type D2): a struct LocalVar for a set variable (lv_Node with ln_Type LV_VAR and
 * ln_Name +10, lv_Flags +14, lv_Value +16, lv_Len +20), kept per name; 0 when it is not set */
static uint32_t d_findvar(qrx_mos_t *m)
{
    static struct { char name[128]; uint32_t lv, val, cap; } fv[32];
    char name[128], key[160];
    const char *v;
    uint32_t n;
    int i, k = -1, fr = -1;
    qrx_mos_str(m, QRX_D(1), name, sizeof(name));
    if ((QRX_D(2) & 0xFF) != 0)                  /* LV_ALIAS: none here */
        return 0;
    snprintf(key, sizeof(key), "QRXMOS_%s", name);
    if (!(v = getenv(key)))
        return 0;
    n = (uint32_t)strlen(v);
    for (i = 0; i < 32 && k < 0; i++) {
        if (fv[i].lv && !strcasecmp(fv[i].name, name)) k = i;
        else if (!fv[i].lv && fr < 0) fr = i;
    }
    if (k < 0) {
        if (fr < 0) return 0;                /* the table is full */
        k = fr;
        if (!(fv[k].lv = qrx_mos_alloc(m, 24u + 128u, MEMF_CLEAR)))
            return 0;
        snprintf(fv[k].name, sizeof(fv[k].name), "%s", name);
        qrx_mos_put(m, fv[k].lv + 24u, name, (uint32_t)strlen(name) + 1u);
        qrx_mos_wr32(m, fv[k].lv + 10u, fv[k].lv + 24u);
    }
    if (n + 1u > fv[k].cap) {
        if (fv[k].val)
            qrx_mos_dealloc(m, fv[k].val);
        fv[k].cap = n + 64u;
        if (!(fv[k].val = qrx_mos_alloc(m, fv[k].cap, MEMF_CLEAR)))
            return fv[k].cap = 0, 0;
    }
    qrx_mos_put(m, fv[k].val, v, n + 1u);
    qrx_mos_wr32(m, fv[k].lv + 16u, fv[k].val);
    qrx_mos_wr32(m, fv[k].lv + 20u, n);
    return fv[k].lv;
}

static uint32_t d_deletevar(qrx_mos_t *m)
{
    char name[128], key[160];
    qrx_mos_str(m, QRX_D(1), name, sizeof(name));
    snprintf(key, sizeof(key), "QRXMOS_%s", name);
    unsetenv(key);
    return DOSTRUE;
}

/* AllocDosObject types: DOS_FILEHANDLE 0, DOS_EXALLCONTROL 1, DOS_FIB 2,
 * DOS_STDPKT 3, DOS_CLI 4, DOS_RDARGS 5. */
static uint32_t d_allocdosobject(qrx_mos_t *m)
{
    static const uint32_t sizes[] = { 44, 16, 260, 68, 64, 32 };
    uint32_t t = QRX_D(1);
    if (t >= sizeof(sizes) / sizeof(sizes[0]))
        return set_err(m, ERROR_BAD_NUMBER), 0;
    return qrx_mos_alloc(m, sizes[t], MEMF_CLEAR);
}

static uint32_t d_freedosobject(qrx_mos_t *m)
{
    qrx_mos_dealloc(m, QRX_D(2));
    return 0;
}

/* ------------------------------------------------------------ ReadArgs */

/* struct RDArgs: CSource {CS_Buffer 0, CS_Length 4, CS_CurChr 8} 0..11,
 * RDA_DAList 12, RDA_Buffer 16, RDA_BufSiz 20, RDA_ExtHelp 24, RDA_Flags 28.
 * The memory ReadArgs allocates is chained through RDA_DAList. */

typedef struct {
    char name[32];      /* first keyword */
    char alias[4][32];
    unsigned nalias;
    int a, k, s, n, t, m, f;
} tmpl_item_t;

static int parse_template(const char *t, tmpl_item_t *items, int max)
{
    int n = 0;
    while (*t && n < max) {
        tmpl_item_t *it = &items[n];
        char word[32];
        size_t w = 0;
        int first = 1;
        memset(it, 0, sizeof(*it));
        for (;;) {
            if (*t == '=' || *t == '/' || *t == ',' || *t == 0) {
                word[w] = 0;
                if (first)
                    snprintf(it->name, sizeof(it->name), "%s", word);
                else if (it->nalias < 4)
                    snprintf(it->alias[it->nalias++], 32, "%s", word);
                first = 0;
                w = 0;
                if (*t == '=') {
                    t++;
                    continue;
                }
                break;
            }
            if (w + 1 < sizeof(word))
                word[w++] = *t;
            t++;
        }
        while (*t == '/') {
            char c = (char)toupper((unsigned char)t[1]);
            if (c == 'A') it->a = 1;
            else if (c == 'K') it->k = 1;
            else if (c == 'S') it->s = 1;
            else if (c == 'N') it->n = 1;
            else if (c == 'T') it->t = 1;
            else if (c == 'M') it->m = 1;
            else if (c == 'F') it->f = 1;
            else return -1;
            t += 2;
        }
        if (*t == ',')
            t++;
        n++;
    }
    return n;
}

static int kw_match(const tmpl_item_t *it, const char *word, size_t len)
{
    unsigned i;
    if (strlen(it->name) == len && strncasecmp(it->name, word, len) == 0)
        return 1;
    for (i = 0; i < it->nalias; i++)
        if (strlen(it->alias[i]) == len && strncasecmp(it->alias[i], word, len) == 0)
            return 1;
    return 0;
}

/* tokens of an argument line, with quotes and "*" escapes */
static int next_token(const char **pp, char *out, size_t size, int *quoted)
{
    const char *p = *pp;
    size_t o = 0;
    while (*p == ' ' || *p == '\t')
        p++;
    if (*p == 0 || *p == '\n' || *p == ';') {
        *pp = p;
        return 0;
    }
    *quoted = 0;
    if (*p == '"') {
        *quoted = 1;
        p++;
        while (*p && *p != '"' && *p != '\n') {
            char c = *p++;
            if (c == '*' && *p) {
                c = *p++;
                if (c == 'N' || c == 'n') c = '\n';
                else if (c == 'E' || c == 'e') c = 27;
            }
            if (o + 1 < size)
                out[o++] = c;
        }
        if (*p == '"')
            p++;
    } else {
        while (*p && *p != ' ' && *p != '\t' && *p != '\n') {
            if (o + 1 < size)
                out[o++] = *p;
            p++;
        }
    }
    out[o] = 0;
    *pp = p;
    return 1;
}

static uint32_t rda_alloc(qrx_mos_t *m, uint32_t rda, uint32_t size)
{
    /* chained: [0] next, data at +4 */
    uint32_t b = qrx_mos_alloc(m, size + 4, MEMF_CLEAR);
    if (!b)
        return 0;
    WR32(b, RD32(rda + 12));
    WR32(rda + 12, b);
    return b + 4;
}

static uint32_t rda_str(qrx_mos_t *m, uint32_t rda, const char *s)
{
    uint32_t n = (uint32_t)strlen(s) + 1u;
    uint32_t a = rda_alloc(m, rda, n);
    if (a)
        qrx_mos_put(m, a, s, n);
    return a;
}

#define MAX_ITEMS 32
#define MAX_TOKENS 128

static uint32_t d_readargs(qrx_mos_t *m)
{
    char tmpl[512], line[2048];
    tmpl_item_t items[MAX_ITEMS];
    char *tok[MAX_TOKENS];
    int quoted[MAX_TOKENS];
    int used[MAX_TOKENS];
    int ntok = 0, nitems, i, j;
    uint32_t array = QRX_D(2), rda = QRX_D(3), src;
    int own = 0, filled[MAX_ITEMS];
    const char *p;
    uint32_t err = 0;

    qrx_mos_str(m, QRX_D(1), tmpl, sizeof(tmpl));
    nitems = parse_template(tmpl, items, MAX_ITEMS);
    if (nitems < 0)
        return set_err(m, ERROR_BAD_TEMPLATE), 0;
    if (!rda) {
        rda = qrx_mos_alloc(m, 32, MEMF_CLEAR);
        if (!rda)
            return set_err(m, ERROR_NO_FREE_STORE), 0;
        own = 1;
        WR32(rda + 28, 0x80000000u); /* private: allocated by ReadArgs */
    }
    src = RD32(rda + 0);
    if (src && RD32(rda + 4)) {
        uint32_t len = RD32(rda + 4);
        if (len >= sizeof(line))
            len = sizeof(line) - 1;
        qrx_mos_get(m, src, line, len);
        line[len] = 0;
    } else {
        m->in_args = 0;           /* ReadArgs reads the line out of Input()'s buffer */
        qrx_mos_str(m, m->argstr, line, sizeof(line));
    }
    p = line;
    for (;;) {
        char buf[1024];
        int q;
        if (ntok >= MAX_TOKENS)
            break;
        if (!next_token(&p, buf, sizeof(buf), &q))
            break;
        tok[ntok] = strdup(buf);
        quoted[ntok] = q;
        used[ntok] = 0;
        ntok++;
    }
    if (ntok == 1 && !quoted[0] && strcmp(tok[0], "?") == 0) {
        /* Template help: print and read a new line from stdin. */
        qrx_mos_file_t *out = fh_get(m, m->out_fh);
        if (out) {
            fprintf(out->fp, "%s: ", tmpl);
            fflush(out->fp);
        }
        free(tok[0]);
        ntok = 0;
        if (fgets(line, sizeof(line), stdin)) {
            p = line;
            for (;;) {
                char buf[1024];
                int q;
                if (ntok >= MAX_TOKENS || !next_token(&p, buf, sizeof(buf), &q))
                    break;
                tok[ntok] = strdup(buf);
                quoted[ntok] = q;
                used[ntok] = 0;
                ntok++;
            }
        }
    }
    memset(filled, 0, sizeof(filled));
    /* keywords first */
    for (j = 0; j < ntok; j++) {
        const char *eq;
        size_t klen;
        if (used[j] || quoted[j])
            continue;
        eq = strchr(tok[j], '=');
        klen = eq ? (size_t)(eq - tok[j]) : strlen(tok[j]);
        for (i = 0; i < nitems; i++) {
            if (!kw_match(&items[i], tok[j], klen))
                continue;
            used[j] = 1;
            if (items[i].s || items[i].t) {
                WR32(array + (uint32_t)i * 4u, DOSTRUE);
                filled[i] = 1;
            } else {
                const char *val = NULL;
                if (eq)
                    val = eq + 1;
                else if (j + 1 < ntok && !used[j + 1]) {
                    used[j + 1] = 1;
                    val = tok[j + 1];
                }
                if (!val) {
                    err = ERROR_KEY_NEEDS_ARG;
                    goto done;
                }
                if (items[i].n) {
                    char *end;
                    long v = strtol(val, &end, 10);
                    uint32_t a;
                    if (*end) {
                        err = ERROR_BAD_NUMBER;
                        goto done;
                    }
                    a = rda_alloc(m, rda, 4);
                    WR32(a, (uint32_t)v);
                    WR32(array + (uint32_t)i * 4u, a);
                } else if (items[i].m) {
                    /* a keyword /M takes the value plus following words */
                    uint32_t cnt = 0, vec;
                    int k;
                    for (k = j + 1; k < ntok; k++)
                        if (!used[k]) cnt++;
                    vec = rda_alloc(m, rda, (cnt + 2) * 4);
                    WR32(vec, rda_str(m, rda, val));
                    cnt = 1;
                    for (k = j + 1; k < ntok; k++) {
                        if (used[k]) continue;
                        used[k] = 1;
                        WR32(vec + cnt * 4, rda_str(m, rda, tok[k]));
                        cnt++;
                    }
                    WR32(vec + cnt * 4, 0);
                    WR32(array + (uint32_t)i * 4u, vec);
                } else {
                    WR32(array + (uint32_t)i * 4u, rda_str(m, rda, val));
                }
                filled[i] = 1;
            }
            break;
        }
    }
    /* positionals */
    for (i = 0; i < nitems; i++) {
        if (filled[i] || items[i].k || items[i].s || items[i].t)
            continue;
        if (items[i].f) {
            char rest[2048];
            size_t o = 0;
            rest[0] = 0;
            for (j = 0; j < ntok; j++) {
                if (used[j]) continue;
                used[j] = 1;
                o += (size_t)snprintf(rest + o, sizeof(rest) - o, "%s%s",
                                      o ? " " : "", tok[j]);
                if (o >= sizeof(rest)) break;
            }
            if (rest[0]) {
                WR32(array + (uint32_t)i * 4u, rda_str(m, rda, rest));
                filled[i] = 1;
            }
            continue;
        }
        if (items[i].m) {
            uint32_t cnt = 0, vec;
            for (j = 0; j < ntok; j++)
                if (!used[j]) cnt++;
            /* leave arguments for later /A positionals */
            {
                int later = 0, k;
                for (k = i + 1; k < nitems; k++)
                    if (!filled[k] && items[k].a && !items[k].k && !items[k].s)
                        later++;
                cnt = cnt > (uint32_t)later ? cnt - (uint32_t)later : 0;
            }
            if (!cnt)
                continue;
            vec = rda_alloc(m, rda, (cnt + 1) * 4);
            cnt = 0;
            for (j = 0; j < ntok; j++) {
                int later = 0, k, remaining = 0, l;
                if (used[j]) continue;
                for (k = i + 1; k < nitems; k++)
                    if (!filled[k] && items[k].a && !items[k].k && !items[k].s)
                        later++;
                for (l = j; l < ntok; l++)
                    if (!used[l]) remaining++;
                if (remaining <= later)
                    break;
                used[j] = 1;
                WR32(vec + cnt * 4, rda_str(m, rda, tok[j]));
                cnt++;
            }
            WR32(vec + cnt * 4, 0);
            WR32(array + (uint32_t)i * 4u, vec);
            filled[i] = 1;
            continue;
        }
        for (j = 0; j < ntok; j++) {
            if (used[j])
                continue;
            used[j] = 1;
            if (items[i].n) {
                char *end;
                long v = strtol(tok[j], &end, 10);
                uint32_t a;
                if (*end) {
                    err = ERROR_BAD_NUMBER;
                    goto done;
                }
                a = rda_alloc(m, rda, 4);
                WR32(a, (uint32_t)v);
                WR32(array + (uint32_t)i * 4u, a);
            } else {
                WR32(array + (uint32_t)i * 4u, rda_str(m, rda, tok[j]));
            }
            filled[i] = 1;
            break;
        }
    }
    for (j = 0; j < ntok; j++) {
        if (!used[j]) {
            err = ERROR_TOO_MANY_ARGS;
            goto done;
        }
    }
    for (i = 0; i < nitems; i++) {
        if (items[i].a && !filled[i]) {
            err = ERROR_REQUIRED_ARG_MISSING;
            goto done;
        }
    }
done:
    for (j = 0; j < ntok; j++)
        free(tok[j]);
    if (err) {
        uint32_t b = RD32(rda + 12);
        while (b) {
            uint32_t next = RD32(b);
            qrx_mos_dealloc(m, b);
            b = next;
        }
        WR32(rda + 12, 0);
        if (own)
            qrx_mos_dealloc(m, rda);
        set_err(m, err);
        return 0;
    }
    return rda;
}

static uint32_t d_freeargs(qrx_mos_t *m)
{
    uint32_t rda = QRX_D(1), b;
    if (!rda)
        return 0;
    b = RD32(rda + 12);
    while (b) {
        uint32_t next = RD32(b);
        qrx_mos_dealloc(m, b);
        b = next;
    }
    WR32(rda + 12, 0);
    if (RD32(rda + 28) & 0x80000000u)
        qrx_mos_dealloc(m, rda);
    return 0;
}

static uint32_t d_findarg(qrx_mos_t *m)
{
    char tmpl[512], word[128];
    tmpl_item_t items[MAX_ITEMS];
    int n, i;
    qrx_mos_str(m, QRX_D(1), tmpl, sizeof(tmpl));
    qrx_mos_str(m, QRX_D(2), word, sizeof(word));
    n = parse_template(tmpl, items, MAX_ITEMS);
    for (i = 0; i < n; i++)
        if (kw_match(&items[i], word, strlen(word)))
            return (uint32_t)i;
    return (uint32_t)-1;
}

/* SystemTagList(command D1, tags D2). In QRX OS One a command whose program is a MorphOS
 * executable (ELF, PowerPC) runs through C:QRXMorphOS, an AmigaOS 3 one (HUNK) through C:QRXOS3,
 * anything else through the system's shell; its input and output are NIL:. SYS_Asynch: 0 when it
 * started. On a host there is no shell, so the call fails with -1. */
#define SYS_ASYNCH 0x80000023u
static uint32_t d_systemtaglist(qrx_mos_t *m)
{
    char cmd[512], prog[512], host[1024], line[2048];
    const char *rest, *c;
    unsigned char hd[20];
    uint32_t async = 0;
    size_t i = 0;
    FILE *fp;
    int kind = 0;                        /* 1 MorphOS ELF, 2 AmigaOS 3 HUNK */
    qrx_mos_str(m, QRX_D(1), cmd, sizeof(cmd));
    tag_get(m, QRX_D(2), SYS_ASYNCH, &async);
    for (c = cmd; *c == ' ' || *c == '\t'; c++)
        ;
    if (*c == '"') {
        for (c++; *c && *c != '"' && i + 1 < sizeof(prog); )
            prog[i++] = *c++;
        if (*c == '"')
            c++;
    } else {
        while (*c && *c != ' ' && *c != '\t' && i + 1 < sizeof(prog))
            prog[i++] = *c++;
    }
    prog[i] = 0;
    rest = c;
    if (prog[0] && qrx_mos_host_path(m, prog, host, sizeof(host)) && (fp = fopen(host, "rb"))) {
        if (fread(hd, 1, sizeof(hd), fp) == sizeof(hd)) {
            if (memcmp(hd, "\177ELF", 4) == 0 && hd[18] == 0 && hd[19] == 20)   /* EM_PPC, big endian */
                kind = 1;
            else if (hd[0] == 0 && hd[1] == 0 && hd[2] == 3 && hd[3] == 0xF3)
                kind = 2;
        }
        fclose(fp);
    }
    if (kind) {
        /* an unattended run (--seconds) ends its children with it */
        char lim[32] = "";
        uint64_t now = qrx_mos_now_ms();
        if (m->deadline_ms > now)
            snprintf(lim, sizeof(lim), " --seconds %u", (unsigned)((m->deadline_ms - now + 999u) / 1000u));
        snprintf(line, sizeof(line), "C:%s --mem %u%s \"%s\"%s", kind == 1 ? "QRXMorphOS" : "QRXOS3",
                 (unsigned)(m->mem_size >> 20), lim, host, rest);
        if (strlen(line) > 200) {
            /* the shell cuts a command line at 256 characters (collect2's call of ld is longer):
             * the arguments go to the child in a file */
            static unsigned seq;
            char af[64];
            FILE *f;
            while (*rest == ' ' || *rest == '\t')
                rest++;
            snprintf(af, sizeof(af), "T:qrxargs.%lx.%u", (unsigned long)(uintptr_t)m, seq++);
            if ((f = fopen(af, "wb")) != NULL) {
                fputs(rest, f);
                fclose(f);
                snprintf(line, sizeof(line), "C:%s --mem %u%s --argfile %s \"%s\"", kind == 1 ? "QRXMorphOS" : "QRXOS3",
                         (unsigned)(m->mem_size >> 20), lim, af, host);
            }
        }
    }
    else
        snprintf(line, sizeof(line), "%s", cmd);
#ifdef __AROS__
    {
        BPTR in = Open((CONST_STRPTR)"NIL:", MODE_OLDFILE), out = Open((CONST_STRPTR)"NIL:", MODE_NEWFILE);
        LONG rc;
        qrx_mos_log(m, "SystemTagList(\"%s\")%s", line, async ? " (asynchronous)" : "");
        rc = SystemTags((CONST_STRPTR)line, SYS_Input, (IPTR)in, SYS_Output, (IPTR)out,
                        SYS_Asynch, (IPTR)(async ? TRUE : FALSE), TAG_DONE);
        if (!async || rc == -1) {
            Close(in);
            Close(out);
        }
        if (rc == -1)
            set_err(m, ERROR_OBJECT_NOT_FOUND);
        return async && rc != -1 ? 0u : (uint32_t)rc;
    }
#else
    qrx_mos_log(m, "SystemTagList(\"%s\") refused: no Amiga shell on the host", line);
    return (uint32_t)-1;
#endif
}

/* Execute(command D1, input D2, output D3): the command through SystemTagList, synchronously,
 * with NIL: for its streams; DOSTRUE when it could be started */
static uint32_t d_execute(qrx_mos_t *m)
{
    uint32_t d2 = QRX_D(2), rc;
    qrx_mos_setreg(m, QRX_MOS_EH_D(2), 0);
    rc = d_systemtaglist(m);
    qrx_mos_setreg(m, QRX_MOS_EH_D(2), d2);
    return rc == (uint32_t)-1 ? 0u : (uint32_t)-1;
}

/* MatchFirst/MatchNext/MatchEnd: one directory level, the pattern in its last part (the
 * subset of pat_match: #?, *, ?). struct AnchorPath: ap_Base 0, ap_Last 4, ap_BreakBits 8,
 * ap_FoundBreak 12, ap_Flags 16, ap_Strlen 18 (a WORD: ap_Buf's size, 0 for none), ap_Info 20
 * (the FileInfoBlock), ap_Buf 280. ap_Base/ap_Last point to one AChain (an_Child 0,
 * an_Parent 4, an_Lock 8: the directory, an_Info 12) for programs that CurrentDir() to it.
 * Diapos finds its fonts with MatchFirst("SYS:Fonts/_ttf/#?.ttf"). */
static int pat_match(const char *p, const char *s, int nocase);
static uint32_t lock_new(qrx_mos_t *m, const char *host, const char *name, uint32_t mode);

#define MAX_MATCH 16
static struct {
    qrx_mos_t *m;
    uint32_t anchor, chain;
    DIR *dir;
    char host[QRX_MOS_PATH * 2], amiga[QRX_MOS_PATH], pat[QRX_MOS_PATH];
    int single;                 /* no wildcards: the one file, once */
} matches[MAX_MATCH];

static int match_slot(qrx_mos_t *m, uint32_t anchor, int make)
{
    int i, f = -1;
    for (i = 0; i < MAX_MATCH; i++) {
        if (matches[i].m == m && matches[i].anchor == anchor)
            return i;
        if (!matches[i].m && f < 0)
            f = i;
    }
    return make ? f : -1;
}

static void match_free(int i)
{
    qrx_mos_t *m = matches[i].m;
    if (matches[i].dir)
        closedir(matches[i].dir);
    if (m && matches[i].chain) {
        if (RD32(matches[i].chain + 8))
            lock_free(m, RD32(matches[i].chain + 8));
        qrx_mos_dealloc(m, matches[i].chain);
        if (qrx_mos_valid(m, matches[i].anchor, 8)) {
            WR32(matches[i].anchor, 0);
            WR32(matches[i].anchor + 4, 0);
        }
    }
    memset(&matches[i], 0, sizeof(matches[i]));
}

/* the next entry that matches into the anchor: 0, or ERROR_NO_MORE_ENTRIES */
static uint32_t match_step(qrx_mos_t *m, int i)
{
    uint32_t ap = matches[i].anchor;
    struct dirent *de;
    for (;;) {
        char name[256], p[QRX_MOS_PATH * 3];
        struct stat st;
        if (matches[i].single) {
            if (matches[i].single > 1)
                return set_err(m, ERROR_NO_MORE_ENTRIES), ERROR_NO_MORE_ENTRIES;
            matches[i].single = 2;
            snprintf(name, sizeof(name), "%s", matches[i].pat);
        } else {
            if (!matches[i].dir || !(de = readdir(matches[i].dir)))
                return set_err(m, ERROR_NO_MORE_ENTRIES), ERROR_NO_MORE_ENTRIES;
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") ||
                !pat_match(matches[i].pat, de->d_name, 1))
                continue;
            snprintf(name, sizeof(name), "%s", de->d_name);
        }
        join(p, sizeof(p), matches[i].host, name);
        if (stat(p, &st) != 0) {
            if (matches[i].single)
                return set_err(m, ERROR_OBJECT_NOT_FOUND), ERROR_OBJECT_NOT_FOUND;
            continue;
        }
        fill_fib(m, ap + 20, name, &st);
        {
            uint32_t len = qrx_mos_rd16(m, ap + 18);
            if (len) {
                char full[QRX_MOS_PATH * 2];
                size_t n;
                snprintf(full, sizeof(full), "%s%s", matches[i].amiga, name);
                n = strlen(full);
                if (n >= len) {
                    qrx_mos_wr8(m, ap + 16, (uint8_t)(qrx_mos_rd8(m, ap + 16) | 32)); /* APF_ITSWILD..: buffer short */
                    n = len - 1;
                }
                qrx_mos_put(m, ap + 280, full, (uint32_t)n);
                qrx_mos_wr8(m, ap + 280 + (uint32_t)n, 0);
            }
        }
        return 0;
    }
}

static uint32_t d_matchfirst(qrx_mos_t *m)
{
    char pat[QRX_MOS_PATH], dir[QRX_MOS_PATH], *cut;
    uint32_t ap = QRX_D(2);
    int i;
    if (!ap || !qrx_mos_valid(m, ap, 280))
        return set_err(m, ERROR_REQUIRED_ARG_MISSING), ERROR_REQUIRED_ARG_MISSING;
    if ((i = match_slot(m, ap, 0)) >= 0)
        match_free(i);
    i = match_slot(m, ap, 1);
    if (i < 0)
        return set_err(m, ERROR_NO_FREE_STORE), ERROR_NO_FREE_STORE;
    qrx_mos_str(m, QRX_D(1), pat, sizeof(pat));
    snprintf(dir, sizeof(dir), "%s", pat);
    cut = strrchr(dir, '/');
    if (!cut || (strrchr(dir, ':') && strrchr(dir, ':') > cut))
        cut = strrchr(dir, ':');
    matches[i].m = m;
    matches[i].anchor = ap;
    if (cut) {
        snprintf(matches[i].pat, sizeof(matches[i].pat), "%s", cut + 1);
        cut[1] = 0;
    } else {
        snprintf(matches[i].pat, sizeof(matches[i].pat), "%s", pat);
        dir[0] = 0;
    }
    snprintf(matches[i].amiga, sizeof(matches[i].amiga), "%s", dir);
    {
        char d2[QRX_MOS_PATH];
        snprintf(d2, sizeof(d2), "%s", dir);
        if (d2[0] && d2[strlen(d2) - 1] == '/')
            d2[strlen(d2) - 1] = 0;          /* ("SYS:Fonts/_ttf/" -> "SYS:Fonts/_ttf") */
        if (!d2[0]) {
            if (m->cur_dir)
                snprintf(matches[i].host, sizeof(matches[i].host), "%s", lock_path(m, m->cur_dir));
            else
                snprintf(matches[i].host, sizeof(matches[i].host), "%s", cwd_host());
        } else if (!host_path(m, d2, matches[i].host, sizeof(matches[i].host))) {
            match_free(i);
            return set_err(m, ERROR_DIR_NOT_FOUND), ERROR_DIR_NOT_FOUND;
        }
    }
    matches[i].single = !strpbrk(matches[i].pat, "#?*([~%|'");
    if (!matches[i].single && !(matches[i].dir = opendir(matches[i].host))) {
        match_free(i);
        return set_err(m, ERROR_DIR_NOT_FOUND), ERROR_DIR_NOT_FOUND;
    }
    matches[i].chain = qrx_mos_alloc(m, 300, MEMF_CLEAR);
    if (matches[i].chain) {
        WR32(matches[i].chain + 8, lock_new(m, matches[i].host, matches[i].amiga, (uint32_t)-2));
        WR32(ap, matches[i].chain);
        WR32(ap + 4, matches[i].chain);
    }
    if (m->trace)
        qrx_mos_log(m, "MatchFirst(\"%s\"): \"%s\" in %s", pat, matches[i].pat, matches[i].host);
    return match_step(m, i);
}

static uint32_t d_matchnext(qrx_mos_t *m)
{
    int i = match_slot(m, QRX_D(1), 0);
    if (i < 0)
        return set_err(m, ERROR_NO_MORE_ENTRIES), ERROR_NO_MORE_ENTRIES;
    return match_step(m, i);
}

static uint32_t d_matchend(qrx_mos_t *m)
{
    int i = match_slot(m, QRX_D(1), 0);
    if (i >= 0)
        match_free(i);
    return 0;
}

static uint32_t d_parsepattern(qrx_mos_t *m)
{
    /* Report "no wildcards": copy the pattern unchanged. */
    char src[256];
    uint32_t n = (uint32_t)qrx_mos_str(m, QRX_D(1), src, sizeof(src));
    if (QRX_D(3) > n) {
        qrx_mos_put(m, QRX_D(2), src, n + 1);
        return (strchr(src, '#') || strchr(src, '?') || strchr(src, '*') ||
                strchr(src, '[') || strchr(src, '|')) ? 1u : 0u;
    }
    return (uint32_t)-1;
}

/* AmigaDOS patterns: ? any char, #x any number of x, * like #?, (a|b) alternatives, [a-z] and
 * [~a-z] classes, ~x anything x does not match, % nothing, ' quotes the next char. pf() tells
 * whether p..pe matches s[0..n) exactly. Solitude finds its card sets with
 * "PROGDIR:Cards/#?.(iff|ilbm|png|gif)". */
static const char *pat_item(const char *p, const char *pe)
{
    int depth = 0;
    if (p >= pe)
        return p;
    if (*p == '\'' || *p == '#' || *p == '~')
        return *p == '\'' ? (p + 2 <= pe ? p + 2 : pe) : pat_item(p + 1, pe);
    if (*p == '[') {
        for (p++; p < pe && *p != ']'; p++)
            if (*p == '\'' && p + 1 < pe)
                p++;
        return p < pe ? p + 1 : pe;
    }
    if (*p != '(')
        return p + 1;
    for (; p < pe; p++) {
        if (*p == '\'' && p + 1 < pe)
            p++;
        else if (*p == '(')
            depth++;
        else if (*p == ')' && --depth == 0)
            return p + 1;
    }
    return pe;
}
static int pat_ceq(char a, char b, int nocase)
{
    return nocase ? tolower((unsigned char)a) == tolower((unsigned char)b) : a == b;
}
static int pf(const char *p, const char *pe, const char *s, size_t n, int nocase);
static int pat_star(const char *x, const char *xe, const char *s, size_t n, int nocase)
{
    size_t j;
    if (!n)
        return 1;
    for (j = 1; j <= n; j++)
        if (pf(x, xe, s, j, nocase) && pat_star(x, xe, s + j, n - j, nocase))
            return 1;
    return 0;
}
static int pf(const char *p, const char *pe, const char *s, size_t n, int nocase)
{
    const char *ie, *r;
    size_t k;
    if (p >= pe)
        return n == 0;
    ie = pat_item(p, pe);
    r = ie;
    switch (*p) {
    case '#':
    case '~':
        for (k = 0; k <= n; k++) {
            int ok = *p == '#' ? pat_star(p + 1, ie, s, k, nocase) : !pf(p + 1, ie, s, k, nocase);
            if (ok && pf(r, pe, s + k, n - k, nocase))
                return 1;
        }
        return 0;
    case '*':
        for (k = 0; k <= n; k++)
            if (pf(r, pe, s + k, n - k, nocase))
                return 1;
        return 0;
    case '%':
        return pf(r, pe, s, n, nocase);
    case '?':
        return n && pf(r, pe, s + 1, n - 1, nocase);
    case '\'':
        return n && p + 1 < pe && pat_ceq(p[1], *s, nocase) && pf(r, pe, s + 1, n - 1, nocase);
    case '[': {
        const char *c = p + 1, *ce = ie - 1;
        int neg = 0, in = 0;
        if (!n)
            return 0;
        if (c < ce && *c == '~')
            neg = 1, c++;
        for (; c < ce; c++) {
            char lo = *c == '\'' && c + 1 < ce ? *++c : *c, hi = lo;
            if (c + 2 < ce && c[1] == '-') {
                hi = c[2];
                c += 2;
            }
            if (nocase ? (tolower((unsigned char)*s) >= tolower((unsigned char)lo) &&
                          tolower((unsigned char)*s) <= tolower((unsigned char)hi))
                       : (*s >= lo && *s <= hi))
                in = 1;
        }
        return in != neg && pf(r, pe, s + 1, n - 1, nocase);
    }
    case '(': {
        const char *a = p + 1, *ge = ie > p + 1 && ie[-1] == ')' ? ie - 1 : ie;
        while (a <= ge) {
            const char *b = a;
            while (b < ge && *b != '|')
                b = pat_item(b, ge);
            for (k = 0; k <= n; k++)
                if (pf(a, b, s, k, nocase) && pf(r, pe, s + k, n - k, nocase))
                    return 1;
            a = b + 1;
        }
        return 0;
    }
    default:
        return n && pat_ceq(*p, *s, nocase) && pf(r, pe, s + 1, n - 1, nocase);
    }
}
static int pat_match(const char *p, const char *s, int nocase)
{
    return pf(p, p + strlen(p), s, strlen(s), nocase);
}

static uint32_t d_matchpattern(qrx_mos_t *m)
{
    char p[256], s[256];
    qrx_mos_str(m, QRX_D(1), p, sizeof(p));
    qrx_mos_str(m, QRX_D(2), s, sizeof(s));
    return pat_match(p, s, 0) ? DOSTRUE : 0;
}

static uint32_t d_matchpatternnocase(qrx_mos_t *m)
{
    char p[256], s[256];
    qrx_mos_str(m, QRX_D(1), p, sizeof(p));
    qrx_mos_str(m, QRX_D(2), s, sizeof(s));
    return pat_match(p, s, 1) ? DOSTRUE : 0;
}

static uint32_t d_assignlock(qrx_mos_t *m)
{
    char name[64];
    qrx_mos_lock_t *l = lock_get(m, QRX_D(2));
    qrx_mos_str(m, QRX_D(1), name, sizeof(name));
    if (!l)
        return 0;
    qrx_mos_assign(m, name, l->path);
    lock_free(m, QRX_D(2));
    return DOSTRUE;
}

static uint32_t d_waitforchar(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

/* SetMode(D1 fh, D2 mode): raw (1) or cooked (0) console mode. The program's console is the
 * process' own on QRX OS One: its mode changes there; elsewhere the call only succeeds. Files that
 * are not a console fail as on AmigaOS. */
static uint32_t d_setmode(qrx_mos_t *m)
{
    qrx_mos_file_t *f = fh_get(m, QRX_D(1));
    if (!f || !f->interactive)
        return 0;
#ifdef __AROS__
    if (f->fp == stdin || f->fp == stdout || f->fp == stderr)
        return SetMode(f->fp == stdin ? Input() : Output(), (LONG)QRX_D(2)) ? DOSTRUE : 0;
#endif
    return DOSTRUE;
}

static uint32_t d_comparedates(qrx_mos_t *m)
{
    uint32_t a = QRX_D(1), b = QRX_D(2), i;
    for (i = 0; i < 12; i += 4) {
        uint32_t x = RD32(a + i), y = RD32(b + i);
        if (x != y)
            return x < y ? 1u : (uint32_t)-1;
    }
    return 0;
}

/* DateToStr(struct DateTime *): day name, date and time from a DateStamp */
static void dt_put(qrx_mos_t *m, uint32_t dst, const char *s)
{
    if (!dst)
        return;
    do qrx_mos_wr8(m, dst++, (uint8_t)*s); while (*s++);
}

static uint32_t d_datetostr(qrx_mos_t *m)
{
    static const char *mon[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                 "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    static const char *wd[] = { "Sunday", "Monday", "Tuesday", "Wednesday",
                                "Thursday", "Friday", "Saturday" };
    uint32_t dt = QRX_D(1), days, min, tick;
    uint8_t fmt, flags;
    char date[32], tim[16];
    time_t t;
    struct tm tm;
    if (!dt)
        return 0;
    days = RD32(dt); min = RD32(dt + 4); tick = RD32(dt + 8);
    fmt = qrx_mos_rd8(m, dt + 12); flags = qrx_mos_rd8(m, dt + 13);
    t = 252460800L + (time_t)days * 86400 + (time_t)min * 60 + tick / 50;
    gmtime_r(&t, &tm);
    switch (fmt) {
    case 1: snprintf(date, sizeof date, "%02d-%02d-%02d", tm.tm_year % 100, tm.tm_mon + 1, tm.tm_mday); break;
    case 2: snprintf(date, sizeof date, "%02d-%02d-%02d", tm.tm_mon + 1, tm.tm_mday, tm.tm_year % 100); break;
    case 3: snprintf(date, sizeof date, "%02d-%02d-%02d", tm.tm_mday, tm.tm_mon + 1, tm.tm_year % 100); break;
    case 4: snprintf(date, sizeof date, "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday); break;
    default: snprintf(date, sizeof date, "%02d-%s-%02d", tm.tm_mday, mon[tm.tm_mon], tm.tm_year % 100); break;
    }
    if (flags & 1) { /* DTF_SUBST */
        uint32_t now_min, now_tick, today = amiga_days(time(NULL), &now_min, &now_tick);
        if (days == today) strcpy(date, "Today");
        else if (days + 1 == today) strcpy(date, "Yesterday");
        else if (days == today + 1) strcpy(date, "Tomorrow");
    }
    snprintf(tim, sizeof tim, "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    dt_put(m, RD32(dt + 14), wd[tm.tm_wday]);
    dt_put(m, RD32(dt + 18), date);
    dt_put(m, RD32(dt + 22), tim);
    return (uint32_t)-1;
}

/* StrToDate(struct DateTime *): dat_StrDate (in dat_Format, or Today/Yesterday/Tomorrow) and
 * dat_StrTime (hh:mm[:ss]) into dat_Stamp; a NULL string keeps that part. DOSTRUE, or 0 */
static uint32_t d_strtodate(qrx_mos_t *m)
{
    static const char *mon[] = { "jan", "feb", "mar", "apr", "may", "jun",
                                 "jul", "aug", "sep", "oct", "nov", "dec" };
    uint32_t dt = QRX_D(1), days, min, tick, sd, st;
    uint8_t fmt;
    char b[40];
    if (!dt)
        return 0;
    days = RD32(dt); min = RD32(dt + 4); tick = RD32(dt + 8);
    fmt = qrx_mos_rd8(m, dt + 12);
    sd = RD32(dt + 18); st = RD32(dt + 22);
    if (sd) {
        int a = 0, c = 0, y = 0, d, mo, yr, k;
        char ms[8] = "";
        uint32_t now_min, now_tick, today = amiga_days(time(NULL), &now_min, &now_tick);
        qrx_mos_str(m, sd, b, sizeof(b));
        if (!strcasecmp(b, "today")) days = today;
        else if (!strcasecmp(b, "yesterday")) days = today - 1;
        else if (!strcasecmp(b, "tomorrow")) days = today + 1;
        else {
            struct tm tm;
            time_t t;
            if (fmt == 0) {             /* FORMAT_DOS dd-mmm-yy */
                if (sscanf(b, "%d-%3[A-Za-z]-%d", &a, ms, &y) != 3)
                    return 0;
                for (k = 0; k < 12 && strncasecmp(ms, mon[k], 3); k++)
                    ;
                if (k == 12)
                    return 0;
                d = a; mo = k + 1; yr = y;
            } else {
                if (sscanf(b, "%d-%d-%d", &a, &c, &y) != 3)
                    return 0;
                if (fmt == 1 || fmt == 4) { yr = a; mo = c; d = y; }        /* INT, ISO */
                else if (fmt == 2) { mo = a; d = c; yr = y; }               /* USA */
                else { d = a; mo = c; yr = y; }                             /* CDN */
            }
            if (yr < 100)
                yr += yr < 78 ? 2000 : 1900;
            if (mo < 1 || mo > 12 || d < 1 || d > 31)
                return 0;
            /* days since 1 Jan 1978 (no timegm in AROS' C library): civil-from-days inverse */
            {
                int yy = yr - (mo <= 2), era = yy / 400, yoe = yy - era * 400;
                int doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
                long dn = (long)era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
                (void)tm; (void)t;
                dn -= 2922;             /* 1970-01-01 -> 1978-01-01 */
                if (dn < 0)
                    return 0;
                days = (uint32_t)dn;
            }
        }
    }
    if (st) {
        int h = 0, mi = 0, se = 0;
        qrx_mos_str(m, st, b, sizeof(b));
        if (sscanf(b, "%d:%d:%d", &h, &mi, &se) < 2 || h > 23 || mi > 59 || se > 59)
            return 0;
        min = (uint32_t)(h * 60 + mi);
        tick = (uint32_t)se * 50u;
    }
    WR32(dt, days); WR32(dt + 4, min); WR32(dt + 8, tick);
    return DOSTRUE;
}

static uint32_t d_setprotection(qrx_mos_t *m)
{
    (void)m;
    return DOSTRUE;
}

/* AddSegment, FindSegment, RemSegment: no resident list (no Resident command here); FindSegment
 * finds nothing, so programs load their helpers from disk (DOpus4Vamp's modules) */
static uint32_t d_nosegment(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

/* QRX_MOS_FILEDEBUG: every Open and DeleteFile, failed reads, writes and seeks, and everything
 * done with Gecko's anonymous temporary files (its media cache) */
static int fdbg_tmp(qrx_mos_t *m, uint32_t fh)
{
    qrx_mos_file_t *f = fh_get(m, fh);
    return f && f->gname && strstr(f->gname, "mozilla-temp") != NULL;
}

static uint32_t fdbg_open(qrx_mos_t *m)
{
    if (!qrx_mos_env_on("QRX_MOS_FILEDEBUG"))
        return d_open(m);
    char name[QRX_MOS_PATH];
    uint32_t mode = QRX_D(2), r;
    qrx_mos_str(m, QRX_D(1), name, sizeof(name));
    r = d_open(m);
    qrx_mos_log(m, "[file] Open(\"%s\", %u) -> %08x%s", name, mode, r, r ? "" : " FAILED");
    return r;
}

static uint32_t fdbg_deletefile(qrx_mos_t *m)
{
    if (!qrx_mos_env_on("QRX_MOS_FILEDEBUG"))
        return d_deletefile(m);
    char name[QRX_MOS_PATH];
    uint32_t r;
    qrx_mos_str(m, QRX_D(1), name, sizeof(name));
    r = d_deletefile(m);
    qrx_mos_log(m, "[file] DeleteFile(\"%s\") -> %08x", name, r);
    return r;
}

static uint32_t fdbg_read(qrx_mos_t *m)
{
    if (!qrx_mos_env_on("QRX_MOS_FILEDEBUG"))
        return d_read(m);
    uint32_t fh = QRX_D(1), len = QRX_D(3), r = d_read(m);
    if (r == 0xFFFFFFFFu || fdbg_tmp(m, fh))
        qrx_mos_log(m, "[file] Read(%08x, %u) -> %d", fh, len, (int)r);
    return r;
}

static uint32_t fdbg_write(qrx_mos_t *m)
{
    if (!qrx_mos_env_on("QRX_MOS_FILEDEBUG"))
        return d_write(m);
    uint32_t fh = QRX_D(1), len = QRX_D(3), r = d_write(m);
    if (r == 0xFFFFFFFFu || fdbg_tmp(m, fh))
        qrx_mos_log(m, "[file] Write(%08x, %u) -> %d", fh, len, (int)r);
    return r;
}

static uint32_t fdbg_seek(qrx_mos_t *m)
{
    if (!qrx_mos_env_on("QRX_MOS_FILEDEBUG"))
        return d_seek(m);
    uint32_t fh = QRX_D(1), pos = QRX_D(2), mode = QRX_D(3), r = d_seek(m);
    if (r == 0xFFFFFFFFu || fdbg_tmp(m, fh))
        qrx_mos_log(m, "[file] Seek(%08x, %d, %d) -> %d", fh, (int)pos, (int)mode, (int)r);
    return r;
}

static uint32_t fdbg_seek64(qrx_mos_t *m)
{
    if (!qrx_mos_env_on("QRX_MOS_FILEDEBUG"))
        return d_seek64(m);
    uint32_t fh = QRX_R(4), hi = QRX_R(5), lo = QRX_R(6), mode = QRX_R(7), r = d_seek64(m);
    if (r == 0xFFFFFFFFu || fdbg_tmp(m, fh))
        qrx_mos_log(m, "[file] Seek64(%08x, %08x%08x, %d) -> %08x%08x", fh, hi, lo, (int)mode, r, QRX_R(4));
    return r;
}

static uint32_t fdbg_close(qrx_mos_t *m)
{
    if (!qrx_mos_env_on("QRX_MOS_FILEDEBUG"))
        return d_close(m);
    uint32_t fh = QRX_D(1);
    if (fdbg_tmp(m, fh))
        qrx_mos_log(m, "[file] Close(%08x)", fh);
    return d_close(m);
}

static const qrx_mos_func_t dos_funcs[] = {
    { -30, "Open", fdbg_open, 0 },
    { -36, "Close", fdbg_close, 0 },
    { -42, "Read", fdbg_read, 0 },
    { -48, "Write", fdbg_write, 0 },
    { -54, "Input", d_input, 0 },
    { -60, "Output", d_output, 0 },
    { -66, "Seek", fdbg_seek, 0 },
    { -72, "DeleteFile", fdbg_deletefile, 0 },
    { -78, "Rename", d_rename, 0 },
    { -84, "Lock", d_lock, 0 },
    { -90, "UnLock", d_unlock, 0 },
    { -96, "DupLock", d_duplock, 0 },
    { -102, "Examine", d_examine, 0 },
    { -114, "Info", d_info, 0 },
    { -450, "ChangeMode", d_setstub, 0 },   /* shared/exclusive: no locking here */
    /* record locks: one program owns its files here, so every lock
     * is granted at once */
    { -996, "SetOwner", d_setstub, 0 },
    { -270, "LockRecord", d_norecords, 0 },
    { -276, "LockRecords", d_norecords, 0 },
    { -282, "UnLockRecord", d_norecords, 0 },
    { -288, "UnLockRecords", d_norecords, 0 },
    { -1080, "LockRecord64", d_norecords, 1 },
    { -1086, "LockRecords64", d_norecords, 1 },
    { -1092, "UnLockRecord64", d_norecords, 1 },
    { -1098, "UnLockRecords64", d_norecords, 1 },
    { -432, "ExAll", d_exall, 0 },
    { -990, "ExAllEnd", d_exallend, 0 },
    /* SystemV entries (the vector's address word 2 bytes further down) */
    { -1068, "Seek64", fdbg_seek64, 1 },
    { -1074, "SetFileSize64", d_setfilesize64, 1 },
    { -1146, "Examine64", d_examine64, 1 },
    { -1152, "ExNext64", d_exnext64, 1 },
    { -1158, "ExamineFH64", d_examinefh64, 1 },
    { -108, "ExNext", d_exnext, 0 },
    { -120, "CreateDir", d_createdir, 0 },
    { -126, "CurrentDir", d_currentdir, 0 },
    { -132, "IoErr", d_ioerr, 0 },
    { -144, "Exit", d_exit, 0 },
    { -180, "SetComment", d_setstub, 0 },
    { -186, "SetProtection", d_setprotection, 0 },
    { -192, "DateStamp", d_datestamp, 0 },
    { -258, "ReplyPkt", d_replypkt, 0 },
    { -198, "Delay", d_delay, 0 },
    { -204, "WaitForChar", d_waitforchar, 0 },
    { -210, "ParentDir", d_parentdir, 0 },
    { -216, "IsInteractive", d_isinteractive, 0 },
    { -426, "SetMode", d_setmode, 0 },
    { -228, "AllocDosObject", d_allocdosobject, 0 },
    { -234, "FreeDosObject", d_freedosobject, 0 },
    { -294, "SelectInput", d_selectinput, 0 },
    { -300, "SelectOutput", d_selectoutput, 0 },
    { -306, "FGetC", d_fgetc, 0 },
    { -312, "FPutC", d_fputc, 0 },
    { -318, "UnGetC", d_ungetc, 0 },
    { -324, "FRead", d_fread, 0 },
    { -330, "FWrite", d_fwrite, 0 },
    { -336, "FGets", d_fgets, 0 },
    { -342, "FPuts", d_fputs, 0 },
    { -354, "VFPrintf", d_vfprintf, 0 },
    { -360, "Flush", d_flush, 0 },
    { -366, "SetVBuf", d_setvbuf, 0 },
    { -390, "ExamineFH", d_examinefh, 0 },
    { -402, "NameFromLock", d_namefromlock, 0 },
    { -408, "NameFromFH", d_namefromfh, 0 },
    { -384, "ParentOfFH", d_parentoffh, 0 },
    { -372, "DupLockFromFH", d_duplockfromfh, 0 },
    { -708, "IsFileSystem", d_isfilesystem, 0 },
    { -420, "SameLock", d_samelock, 0 },
    { -456, "SetFileSize", d_setfilesize, 0 },
    { -462, "SetIoErr", d_setioerr, 0 },
    { -468, "Fault", d_fault, 0 },
    { -474, "PrintFault", d_printfault, 0 },
    { -492, "Cli", d_cli, 0 },
    { -138, "CreateProc", d_createproc, 0 },
    { -498, "CreateNewProc", d_createnewproc, 0 },
    { -534, "GetArgStr", d_getargstr, 0 },
    { -540, "SetArgStr", d_setargstr, 0 },
    { -558, "SetCurrentDirName", d_setstub, 0 },
    { -564, "GetCurrentDirName", d_getcurrentdirname, 0 },
    { -570, "SetProgramName", d_setstub, 0 },
    { -576, "GetProgramName", d_getprogramname, 0 },
    { -582, "SetPrompt", d_setstub, 0 },
    { -588, "GetPrompt", d_getprompt, 0 },
    { -594, "SetProgramDir", d_setstub, 0 },
    { -600, "GetProgramDir", d_getprogramdir, 0 },
    { -606, "SystemTagList", d_systemtaglist, 0 },
    { -222, "Execute", d_execute, 0 },
    { -612, "AssignLock", d_assignlock, 0 },
    { -654, "LockDosList", d_lockdoslist, 0 },
    { -660, "UnLockDosList", d_unlockdoslist, 0 },
    { -666, "AttemptLockDosList", d_lockdoslist, 0 },   /* never busy here: as LockDosList */
    { -150, "LoadSeg", d_loadseg, 0 },
    { -156, "UnLoadSeg", d_unloadseg, 0 },
    { -888, "StartNotify", d_startnotify, 0 },
    { -894, "EndNotify", d_endnotify, 0 },
    { -684, "FindDosEntry", d_finddosentry, 0 },
    { -690, "NextDosEntry", d_nextdosentry, 0 },
    { -672, "RemDosEntry", d_remdosentry, 0 },
    { -678, "AddDosEntry", d_adddosentry, 0 },
    { -696, "MakeDosEntry", d_makedosentry, 0 },
    { -702, "FreeDosEntry", d_freedosentry, 0 },
    { -738, "CompareDates", d_comparedates, 0 },
    { -744, "DateToStr", d_datetostr, 0 },
    { -750, "StrToDate", d_strtodate, 0 },
    { -774, "AddSegment", d_nosegment, 0 },
    { -780, "FindSegment", d_nosegment, 0 },
    { -786, "RemSegment", d_nosegment, 0 },
    { -792, "CheckSignal", d_checksignal, 0 },
    { -798, "ReadArgs", d_readargs, 0 },
    { -804, "FindArg", d_findarg, 0 },
    { -816, "StrToLong", d_strtolong, 0 },
    { -822, "MatchFirst", d_matchfirst, 0 },
    { -828, "MatchNext", d_matchnext, 0 },
    { -834, "MatchEnd", d_matchend, 0 },
    { -840, "ParsePattern", d_parsepattern, 0 },
    { -846, "MatchPattern", d_matchpattern, 0 },
    { -858, "FreeArgs", d_freeargs, 0 },
    { -510, "GetConsoleTask", d_getconsoletask, 0 },
    { -516, "SetConsoleTask", d_setconsoletask, 0 },
    { -522, "GetFileSysTask", d_getfilesystask, 0 },
    { -642, "GetDeviceProc", d_getdeviceproc, 0 },
    { -240, "DoPkt", d_dopkt, 0 },
    { -648, "FreeDeviceProc", d_freedeviceproc, 0 },
    { -528, "SetFileSysTask", d_setfilesystask, 0 },
    { -870, "FilePart", d_filepart, 0 },
    { -876, "PathPart", d_pathpart, 0 },
    { -882, "AddPart", d_addpart, 0 },
    { -900, "SetVar", d_setvar, 0 },
    { -906, "GetVar", d_getvar, 0 },
    { -912, "DeleteVar", d_deletevar, 0 },
    { -918, "FindVar", d_findvar, 0 },
    { -942, "WriteChars", d_writechars, 0 },
    { -948, "PutStr", d_putstr, 0 },
    { -954, "VPrintf", d_vprintf, 0 },
    { -966, "ParsePatternNoCase", d_parsepattern, 0 },
    { -972, "MatchPatternNoCase", d_matchpatternnocase, 0 },
};

const qrx_mos_libdef_t qrx_mos_dos_lib = {
    "dos.library", 51, 60, 256, dos_funcs,
    sizeof(dos_funcs) / sizeof(dos_funcs[0])
};

/* Front-end helper: program name, PROGDIR: and the CLI command name. */
void qrx_mos_set_program(qrx_mos_t *m, const char *host_path)
{
    const char *slash = strrchr(host_path, '/');
    char dir[QRX_MOS_PATH];
    if (slash) {
        size_t n = (size_t)(slash - host_path);
        if (n >= sizeof(dir))
            n = sizeof(dir) - 1;
        memcpy(dir, host_path, n);
        dir[n] = 0;
        if (!dir[0])
            snprintf(dir, sizeof(dir), "/");
    } else {
#ifdef __AROS__
        /* AROS: "" is the current directory, "VOL:" a volume's root */
        const char *colon = strrchr(host_path, ':');
        size_t n = colon ? (size_t)(colon - host_path) + 1u : 0u;
        if (n >= sizeof(dir))
            n = sizeof(dir) - 1;
        memcpy(dir, host_path, n);
        dir[n] = 0;
        if (!dir[0])
            snprintf(dir, sizeof(dir), "%s", cwd_host());
#else
        snprintf(dir, sizeof(dir), ".");
#endif
    }
    snprintf(m->progdir, sizeof(m->progdir), "%s", dir);
    snprintf(m->progname, sizeof(m->progname), "%s",
             slash ? slash + 1 : strrchr(host_path, ':') ? strrchr(host_path, ':') + 1 : host_path);
    qrx_mos_wr32(m, m->process + 10, qrx_mos_perm_str(m, m->progname));
    {
        uint32_t b = qrx_mos_perm(m, 260, 4);
        bstr_store(m, b, m->progname);
        WR32(m->cli + 16, b >> 2); /* cli_CommandName */
        b = qrx_mos_perm(m, 260, 4);
        bstr_store(m, b, "");
        WR32(m->cli + 4, b >> 2);  /* cli_SetName */
    }
    m->prog_dir_lock = lock_new(m, m->progdir, "PROGDIR:", (uint32_t)-2);
    WR32(m->process + 188, m->prog_dir_lock); /* pr_HomeDir */
}
