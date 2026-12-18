/*
 * QRXOS4: what AmigaOS 4 added to dos.library (ExamineObject, ExamineDir, 64-bit file positions...),
 * on top of QRXMorphOS' classic dos.library. Files and locks are QRXMorphOS': a FileHandle's
 * fh_Args and a FileLock's fl_Key name the host file or path; a path string goes through
 * QRXMorphOS' Lock(), so assigns and the current directory apply as for every other call.
 */
#include "qrx_os4.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#define MEMF_CLEAR (1u << 16)
#define TAG_USER 0x80000000u
#define EX_Dummy (TAG_USER + 6500u)
#define EX_StringNameInput (EX_Dummy + 1u)
#define EX_FileHandleInput (EX_Dummy + 2u)
#define EX_LockInput (EX_Dummy + 3u)
#define DOS_FREADLINEDATA 10u
#define DOS_EXAMINEDATA 11u
#define EXD_SIZE 112u
#define NAME_SIZE 256u
#define FSO_TYPE_FILE 1u
#define FSO_TYPE_DIRECTORY 2u
#define LVO_LOCK (-84)
#define LVO_UNLOCK (-90)
#define ERROR_OBJECT_NOT_FOUND 205u
#define ERROR_NO_MORE_ENTRIES 232u

static FILE *fh_file(qrx_mos_t *m, uint32_t bptr)
{
    uint32_t g = bptr << 2, idx;
    if (!bptr || !qrx_mos_valid(m, g, 44))
        return NULL;
    idx = qrx_mos_rd32(m, g + 36);                    /* fh_Args */
    if (idx == 0 || idx > QRX_MOS_MAX_FILES || !m->files[idx - 1].used || m->files[idx - 1].guest != g)
        return NULL;
    return m->files[idx - 1].fp;
}

/* dir + "/" + name, without the slash after a ':' or '/' (under AROS "SYS:/x" means the
 * parent of SYS:, so a directory listing of a volume root stat()ed nothing) */
static void dir_join(char *out, size_t n, const char *dir, const char *name)
{
    size_t l = strlen(dir);
    snprintf(out, n, "%s%s%s", dir, l && (dir[l - 1] == ':' || dir[l - 1] == '/') ? "" : "/", name);
}

static const char *lock_hostpath(qrx_mos_t *m, uint32_t bptr)
{
    uint32_t g = bptr << 2, idx;
    if (!bptr || !qrx_mos_valid(m, g, 20))
        return NULL;
    idx = qrx_mos_rd32(m, g + 4);                     /* fl_Key */
    if (idx == 0 || idx > QRX_MOS_MAX_LOCKS || !m->locks[idx - 1].used || m->locks[idx - 1].guest != g)
        return NULL;
    return m->locks[idx - 1].path;
}

static int dos_lib(qrx_mos_t *m)
{
    uint32_t i;
    for (i = 0; i < m->nlibs; i++)
        if (!strcmp(m->libs[i].def->name, "dos.library"))
            return (int)i;
    return -1;
}

/* The host path of a guest path string, through QRXMorphOS' Lock(). */
static int string_hostpath(qrx_mos_t *m, uint32_t name, char *out, size_t n)
{
    int dl = dos_lib(m);
    uint32_t lock;
    const char *p;
    if (dl < 0)
        return 0;
    qrx_mos_setreg(m, QRX_MOS_EH_D(1), name);
    qrx_mos_setreg(m, QRX_MOS_EH_D(2), (uint32_t)-2);   /* ACCESS_READ */
    lock = qrx_mos_lib_call(m, (uint32_t)dl, LVO_LOCK);
    if (!lock)
        return 0;
    p = lock_hostpath(m, lock);
    snprintf(out, n, "%s", p ? p : "");
    qrx_mos_setreg(m, QRX_MOS_EH_D(1), lock);
    qrx_mos_lib_call(m, (uint32_t)dl, LVO_UNLOCK);
    return p != NULL;
}

static uint32_t new_examinedata(qrx_mos_t *m)
{
    uint32_t d = qrx_mos_alloc(m, EXD_SIZE + NAME_SIZE + 4u, MEMF_CLEAR);
    if (!d)
        return 0;
    qrx_mos_wr32(m, d + 24, EXD_SIZE);                 /* StructSize */
    qrx_mos_wr32(m, d + 64, d + EXD_SIZE);             /* Name */
    qrx_mos_wr32(m, d + 68, NAME_SIZE);
    qrx_mos_wr32(m, d + 72, d + EXD_SIZE + NAME_SIZE); /* Comment: empty */
    qrx_mos_wr32(m, d + 76, 4);
    qrx_mos_wr32(m, d + 80, d + EXD_SIZE + NAME_SIZE); /* Link: empty */
    qrx_mos_wr32(m, d + 84, 4);
    return d;
}

/* Fills ExamineData d from a host stat. Amiga dates count from 1978-01-01. */
static void fill_examinedata(qrx_mos_t *m, uint32_t d, const char *name, const struct stat *st)
{
    int64_t size = S_ISDIR(st->st_mode) ? -1 : (int64_t)st->st_size;
    long t = (long)st->st_mtime - 252460800L;
    uint32_t prot = 0;
    char nm[NAME_SIZE];
    if (t < 0)
        t = 0;
    qrx_mos_wr32(m, d + 28, S_ISDIR(st->st_mode) ? FSO_TYPE_DIRECTORY : FSO_TYPE_FILE);
    qrx_mos_wr32(m, d + 32, (uint32_t)((uint64_t)size >> 32));
    qrx_mos_wr32(m, d + 36, (uint32_t)size);
    qrx_mos_wr32(m, d + 40, (uint32_t)(t / 86400));
    qrx_mos_wr32(m, d + 44, (uint32_t)(t % 86400 / 60));
    qrx_mos_wr32(m, d + 48, (uint32_t)(t % 60 * 50));
    qrx_mos_wr32(m, d + 52, 1);
    qrx_mos_wr32(m, d + 56, 0);
    qrx_mos_wr32(m, d + 60, (uint32_t)st->st_ino);
    /* Amiga protection bits are "denied" for RWED: all allowed is 0 */
    if (!(st->st_mode & S_IWUSR))
        prot |= 0x5;
    qrx_mos_wr32(m, d + 88, prot);
    snprintf(nm, sizeof(nm), "%s", name);
    qrx_mos_put(m, qrx_mos_rd32(m, d + 64), nm, (uint32_t)strlen(nm) + 1u);
}

static void set_ioerr(qrx_mos_t *m, uint32_t e)
{
    m->io_err = e;
    qrx_mos_wr32(m, m->process + 148, e);             /* pr_Result2 */
}

/* Directory contexts of ObtainDirContext. */
typedef struct {
    uint32_t guest;            /* handle given to the program */
    DIR *dir;
    char path[QRX_MOS_PATH];
    uint32_t data;             /* the ExamineData ExamineDir returns */
} dirctx_t;
static dirctx_t ctxs[32];

static const char *base_name(const char *p)
{
    const char *s = strrchr(p, '/');
    return s && s[1] ? s + 1 : p;
}

static int input_path(qrx_mos_t *m, uint32_t tags, char *path, size_t n, FILE **fpout)
{
    uint32_t v;
    *fpout = NULL;
    if ((v = qrx_os4_tag_value(m, tags, EX_StringNameInput, 0)) != 0)
        return string_hostpath(m, v, path, n);
    if ((v = qrx_os4_tag_value(m, tags, EX_LockInput, 0)) != 0) {
        const char *p = lock_hostpath(m, v);
        snprintf(path, n, "%s", p ? p : "");
        return p != NULL;
    }
    if ((v = qrx_os4_tag_value(m, tags, EX_FileHandleInput, 0)) != 0) {
        *fpout = fh_file(m, v);
        path[0] = 0;
        return *fpout != NULL;
    }
    return 0;
}

int qrx_os4_dos_method(qrx_mos_t *m, qrx_os4_t *o, const char *name, uint32_t *r)
{
    (void)o;
    if (!strcmp(name, "AllocDosObject") || !strcmp(name, "AllocDosObjectTagList") ||
        !strcmp(name, "AllocDosObjectTags")) {
        if (qrx_os4_arg(m, 1) == DOS_FREADLINEDATA) {
            *r = qrx_mos_alloc(m, 40, MEMF_CLEAR);       /* struct FReadLineData */
            return 1;
        }
        if (qrx_os4_arg(m, 1) == 6) {                 /* DOS_ANCHORPATH: the V50 struct AnchorPath */
            int tags_alloc = !strcmp(name, "AllocDosObjectTags");
            uint32_t tags = tags_alloc ? qrx_os4_tags(m, 2) : qrx_os4_arg(m, 2), len, size, ap;
            len = tags ? qrx_os4_tag_value(m, tags, 0x80000000u + 2006u, 0) : 0;   /* ADO_Strlen */
            if (tags_alloc && tags)
                qrx_mos_dealloc(m, tags);
            if (len > 65536u)
                len = 65536u;
            size = 56u + 260u + 8u;
            ap = qrx_mos_alloc(m, size + len + 1u, MEMF_CLEAR);
            if (ap) {
                qrx_mos_wr32(m, ap, size + len + 1u);   /* ap_StructSize */
                qrx_mos_wr32(m, ap + 40, len);          /* ap_Strlen */
                qrx_mos_wr32(m, ap + 44, len ? ap + size : 0);   /* ap_Buffer */
            }
            *r = ap;
            return 1;
        }
        if (qrx_os4_arg(m, 1) != DOS_EXAMINEDATA)
            return 0;                                  /* the classic types stay QRXMorphOS' */
        *r = new_examinedata(m);
        return 1;
    }
    if (!strcmp(name, "GetEntryData")) {          /* NP_EntryData of this process (os4_newproc) */
        *r = qrx_mos_rd32(m, m->process + 300);
        return 1;
    }
    if (!strcmp(name, "FreeDosObject")) {
        uint32_t t = qrx_os4_arg(m, 1), p = qrx_os4_arg(m, 2);
        if (t != DOS_EXAMINEDATA && t != DOS_FREADLINEDATA && t != 6)
            return 0;
        if (t == DOS_FREADLINEDATA && p && qrx_mos_rd32(m, p + 8) && qrx_mos_alloc_size(m, qrx_mos_rd32(m, p + 8)))
            qrx_mos_dealloc(m, qrx_mos_rd32(m, p + 8));
        if (qrx_os4_arg(m, 2) && qrx_mos_alloc_size(m, qrx_os4_arg(m, 2)))
            qrx_mos_dealloc(m, qrx_os4_arg(m, 2));
        *r = 0;
        return 1;
    }
    if (!strcmp(name, "ExamineObject") || !strcmp(name, "ExamineObjectTags")) {
        int tags_alloc = !strcmp(name, "ExamineObjectTags");
        uint32_t tags = tags_alloc ? qrx_os4_tags(m, 1) : qrx_os4_arg(m, 1), d;
        char path[QRX_MOS_PATH];
        FILE *fp;
        struct stat st;
        int ok = input_path(m, tags, path, sizeof(path), &fp);
        if (tags_alloc && tags)
            qrx_mos_dealloc(m, tags);
        if (!ok || (fp ? fstat(fileno(fp), &st) : stat(path, &st)) != 0) {
            set_ioerr(m, ERROR_OBJECT_NOT_FOUND);
            *r = 0;
            return 1;
        }
        d = new_examinedata(m);
        if (d)
            fill_examinedata(m, d, fp ? "" : base_name(path), &st);
        *r = d;
        return 1;
    }
    if (!strcmp(name, "ObtainDirContext") || !strcmp(name, "ObtainDirContextTags")) {
        int tags_alloc = !strcmp(name, "ObtainDirContextTags");
        uint32_t tags = tags_alloc ? qrx_os4_tags(m, 1) : qrx_os4_arg(m, 1), i;
        char path[QRX_MOS_PATH];
        FILE *fp;
        int ok = input_path(m, tags, path, sizeof(path), &fp);
        if (tags_alloc && tags)
            qrx_mos_dealloc(m, tags);
        *r = 0;
        for (i = 0; i < 32 && ctxs[i].guest; i++)
            ;
        if (!ok || fp || i == 32 || !(ctxs[i].dir = opendir(path))) {
            set_ioerr(m, ERROR_OBJECT_NOT_FOUND);
            return 1;
        }
        snprintf(ctxs[i].path, sizeof(ctxs[i].path), "%s", path);
        ctxs[i].guest = qrx_mos_alloc(m, 16, MEMF_CLEAR);
        ctxs[i].data = new_examinedata(m);
        *r = ctxs[i].guest;
        return 1;
    }
    if (!strcmp(name, "ExamineDir")) {
        uint32_t i, h = qrx_os4_arg(m, 1);
        struct dirent *de;
        *r = 0;
        for (i = 0; i < 32 && ctxs[i].guest != h; i++)
            ;
        if (i == 32 || !h)
            return 1;
        while ((de = readdir(ctxs[i].dir)) != NULL) {
            char full[QRX_MOS_PATH + 256];
            struct stat st;
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
                continue;
            dir_join(full, sizeof(full), ctxs[i].path, de->d_name);
            if (stat(full, &st) != 0)
                continue;
            fill_examinedata(m, ctxs[i].data, de->d_name, &st);
            *r = ctxs[i].data;
            return 1;
        }
        set_ioerr(m, ERROR_NO_MORE_ENTRIES);
        return 1;
    }
    if (!strcmp(name, "ReleaseDirContext")) {
        uint32_t i, h = qrx_os4_arg(m, 1);
        for (i = 0; i < 32; i++) {
            if (ctxs[i].guest == h && h) {
                closedir(ctxs[i].dir);
                qrx_mos_dealloc(m, ctxs[i].data);
                qrx_mos_dealloc(m, ctxs[i].guest);
                memset(&ctxs[i], 0, sizeof(ctxs[i]));
            }
        }
        *r = 0;
        return 1;
    }
    if (!strcmp(name, "FReadLine")) {
        /* a line with its newline into a buffer of DOS' own (frld_DosPrivate[0], its size in [1]);
         * returns its length, 0 at the end of the file, -1 on an error */
        FILE *fp = fh_file(m, qrx_os4_arg(m, 1));
        uint32_t fr = qrx_os4_arg(m, 2), buf, size, len = 0;
        int c;
        if (!fp || !fr) {
            *r = (uint32_t)-1;
            return 1;
        }
        buf = qrx_mos_rd32(m, fr + 8);
        size = qrx_mos_rd32(m, fr + 12);
        while ((c = fgetc(fp)) != EOF) {
            if (len + 2u > size) {
                uint32_t nsize = size ? size * 2u : 256u, nb = qrx_mos_alloc(m, nsize, 0);
                if (!nb)
                    break;
                if (buf) {
                    memcpy(m->mem + nb, m->mem + buf, len);
                    qrx_mos_dealloc(m, buf);
                }
                buf = nb;
                size = nsize;
            }
            qrx_mos_wr8(m, buf + len++, (uint8_t)c);
            if (c == '\n')
                break;
        }
        if (buf)
            qrx_mos_wr8(m, buf + len, 0);
        qrx_mos_wr32(m, fr + 8, buf);
        qrx_mos_wr32(m, fr + 12, size);
        qrx_mos_wr32(m, fr, buf);                      /* frld_Line */
        qrx_mos_wr32(m, fr + 4, len);                  /* frld_LineLength */
        *r = len;
        return 1;
    }
    if (!strcmp(name, "GetFileSize") || !strcmp(name, "GetFilePosition")) {
        FILE *fp = fh_file(m, qrx_os4_arg(m, 1));
        int64_t v = -1;
        if (fp) {
            if (!strcmp(name, "GetFilePosition")) {
                v = ftell(fp);
            } else {
                struct stat st;
                fflush(fp);
                if (fstat(fileno(fp), &st) == 0)
                    v = st.st_size;
            }
        }
        m->ppc.cpu.gpr[4] = (uint32_t)v;               /* an int64 result is r3:r4 */
        *r = (uint32_t)((uint64_t)v >> 32);
        return 1;
    }
    if (!strcmp(name, "ChangeFilePosition")) {
        /* SysV: fh in r4, the int64 position in the aligned pair r5:r6, mode in r7 */
        FILE *fp = fh_file(m, qrx_os4_arg(m, 1));
        int64_t pos = (int64_t)((uint64_t)qrx_os4_arg(m, 2) << 32 | qrx_os4_arg(m, 3));
        int32_t mode = (int32_t)qrx_os4_arg(m, 4);
        int whence = mode < 0 ? SEEK_SET : mode > 0 ? SEEK_END : SEEK_CUR;   /* OFFSET_BEGINNING = -1 */
        *r = fp && fseek(fp, (long)pos, whence) == 0 ? (uint32_t)-1 : 0;   /* DOSTRUE */
        return 1;
    }
    if (!strcmp(name, "OBSOLETEExAll") || !strcmp(name, "ExAll")) {
        /* ExAll(lock, buffer, size, type, control): struct ExAllData records up to type
         * (ED_NAME 1 ... ED_OWNER 7); eac_LastKey counts the entries already given. DOSTRUE
         * while more follow, else DOSFALSE with ERROR_NO_MORE_ENTRIES. */
        static const uint32_t fixed[8] = { 0, 8, 12, 16, 20, 32, 36, 40 };
        uint32_t lock = qrx_os4_arg(m, 1), buf = qrx_os4_arg(m, 2), size = qrx_os4_arg(m, 3);
        uint32_t type = qrx_os4_arg(m, 4), eac = qrx_os4_arg(m, 5), key, skip, n = 0, at = buf, prev = 0;
        const char *dir = lock_hostpath(m, lock);
        DIR *dp;
        struct dirent *de;
        int more = 0;
        if (!dir || !eac || type < 1 || type > 7) {
            set_ioerr(m, ERROR_OBJECT_NOT_FOUND);
            *r = 0;
            return 1;
        }
        key = qrx_mos_rd32(m, eac + 4);
        skip = key;
        dp = opendir(dir);
        while (dp && (de = readdir(dp)) != NULL) {
            char full[QRX_MOS_PATH];
            struct stat st;
            uint32_t nl = (uint32_t)strlen(de->d_name), need, e;
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
                continue;
            if (skip) {
                skip--;
                continue;
            }
            dir_join(full, sizeof(full), dir, de->d_name);
            if (stat(full, &st) != 0)
                continue;
            need = (fixed[type] + nl + 1u + 3u) & ~3u;
            if (at + need > buf + size) {
                more = 1;
                break;
            }
            e = at;
            memset(m->mem + e, 0, need);
            qrx_mos_wr32(m, e + 4, e + fixed[type]);                       /* ed_Name */
            qrx_mos_put(m, e + fixed[type], de->d_name, nl + 1u);
            if (type >= 2)
                qrx_mos_wr32(m, e + 8, S_ISDIR(st.st_mode) ? 2u : (uint32_t)-3);   /* ST_USERDIR / ST_FILE */
            if (type >= 3)
                qrx_mos_wr32(m, e + 12, (uint32_t)st.st_size);
            if (type >= 5) {
                long t = (long)st.st_mtime - 252460800L;                    /* since 1978 */
                if (t < 0)
                    t = 0;
                qrx_mos_wr32(m, e + 20, (uint32_t)(t / 86400));
                qrx_mos_wr32(m, e + 24, (uint32_t)(t % 86400 / 60));
                qrx_mos_wr32(m, e + 28, (uint32_t)(t % 60 * 50));
            }
            if (prev)
                qrx_mos_wr32(m, prev, e);                                  /* ed_Next */
            prev = e;
            at += need;
            n++;
        }
        if (dp)
            closedir(dp);
        qrx_mos_wr32(m, eac, n);                                           /* eac_Entries */
        qrx_mos_wr32(m, eac + 4, key + n);
        if (!more) {
            set_ioerr(m, ERROR_NO_MORE_ENTRIES);
            qrx_mos_wr32(m, eac + 4, 0);
        }
        *r = more ? (uint32_t)-1 : 0;
        return 1;
    }
    if (!strcmp(name, "OBSOLETEExAllEnd") || !strcmp(name, "ExAllEnd")) {
        qrx_mos_wr32(m, qrx_os4_arg(m, 5), 0);
        *r = 0;
        return 1;
    }
    if (!strcmp(name, "FOpen") || !strcmp(name, "FClose") || !strcmp(name, "FOpenFromLock")) {
        /* the buffered opens of DOS 53: the classic Open (-30), Close (-36), OpenFromLock (-378);
         * the buffer size is the file system's business here */
        int32_t lvo = name[1] == 'C' ? -36 : name[5] == 'F' ? -378 : -30;
        uint32_t d[8] = { 0xFFFFFFFFu, qrx_os4_arg(m, 1), lvo == -30 ? qrx_os4_arg(m, 2) : 0xFFFFFFFFu,
                          0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
        *r = qrx_os4_mos_call(m, "dos.library", lvo, d, NULL);
        return 1;
    }
    if (!strcmp(name, "SystemTagList") || !strcmp(name, "System") || !strcmp(name, "SystemTags")) {
        /* (command, tags): SYS_Asynch (TAG_USER+32+3) runs it in the background */
        char cmd[2048];
        uint32_t tags = !strcmp(name, "SystemTags") ? qrx_os4_tags(m, 2) : qrx_os4_arg(m, 2);
        int async = qrx_os4_tag_value(m, tags, 0x80000023u, 0) != 0;
        uint32_t out = qrx_os4_tag_value(m, tags, 0x80000022u, 0);          /* SYS_Output */
        qrx_mos_str(m, qrx_os4_arg(m, 1), cmd, sizeof(cmd));
        if (!strcmp(name, "SystemTags") && tags)
            qrx_mos_dealloc(m, tags);
        *r = (uint32_t)qrx_os4_system(m, cmd, async, out);
        return 1;
    }
    if (!strcmp(name, "SetCurrentDir")) {
        /* the classic CurrentDir (-126): the old directory lock */
        uint32_t d[8] = { 0xFFFFFFFFu, qrx_os4_arg(m, 1), 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                          0xFFFFFFFFu, 0xFFFFFFFFu };
        *r = qrx_os4_mos_call(m, "dos.library", -126, d, NULL);
        return 1;
    }
    if (!strcmp(name, "OBSOLETEExamineFH") || !strcmp(name, "ExamineFH")) {
        /* the classic ExamineFH (-390): (fh, fib) */
        uint32_t d[8] = { 0xFFFFFFFFu, qrx_os4_arg(m, 1), qrx_os4_arg(m, 2), 0xFFFFFFFFu, 0xFFFFFFFFu,
                          0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
        *r = qrx_os4_mos_call(m, "dos.library", -390, d, NULL);
        return 1;
    }
    if (!strcmp(name, "GetDeviceProc") || !strcmp(name, "GetDeviceProcFlags")) {
        /* (name, prev): a struct DevProc whose port stands for QRXMorphOS' file system; DoPkt
         * on it does what a handler would (clib4's lstat/readlink locate objects this way).
         * No multi-assigns: a second call for the same name ends the list. */
        static uint32_t fsport;
        uint32_t dvp;
        if (qrx_os4_arg(m, 2)) {
            *r = 0;
            return 1;
        }
        if (!fsport)
            fsport = qrx_mos_perm(m, 34, 4);
        dvp = qrx_mos_alloc(m, 16, MEMF_CLEAR);
        if (dvp)
            qrx_mos_wr32(m, dvp, fsport);             /* dvp_Port; dvp_Lock 0, flags 0 */
        *r = dvp;
        return 1;
    }
    if (!strcmp(name, "FreeDeviceProc")) {
        if (qrx_os4_arg(m, 1) && qrx_mos_alloc_size(m, qrx_os4_arg(m, 1)))
            qrx_mos_dealloc(m, qrx_os4_arg(m, 1));
        *r = 0;
        return 1;
    }
    if (!strcmp(name, "DoPkt") || !strcmp(name, "DoPkt0") || !strcmp(name, "DoPkt1") || !strcmp(name, "DoPkt2") ||
        !strcmp(name, "DoPkt3") || !strcmp(name, "DoPkt4")) {
        /* (port, action, arg1..arg5): ACTION_LOCATE_OBJECT (8) as Lock(); others unknown */
        uint32_t action = qrx_os4_arg(m, 2);
        uint32_t d[8] = { 0xFFFFFFFFu, 0, 0, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
        if (action == 8) {
            uint32_t bname = qrx_os4_arg(m, 4) << 2, len = qrx_mos_rd8(m, bname), str, rel = qrx_os4_arg(m, 3), old = 0;
            str = qrx_mos_alloc(m, len + 1u, MEMF_CLEAR);
            if (!str) {
                *r = 0;
                return 1;
            }
            memcpy(m->mem + str, m->mem + bname + 1, len);
            if (rel) {
                d[1] = rel;
                old = qrx_os4_mos_call(m, "dos.library", -126, d, NULL);     /* CurrentDir */
            }
            d[1] = str;
            d[2] = qrx_os4_arg(m, 5);
            *r = qrx_os4_mos_call(m, "dos.library", -84, d, NULL);           /* Lock */
            if (rel) {
                uint32_t e[8] = { 0xFFFFFFFFu, old, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                                  0xFFFFFFFFu, 0xFFFFFFFFu };
                qrx_os4_mos_call(m, "dos.library", -126, e, NULL);
            }
            qrx_mos_dealloc(m, str);
            return 1;
        }
        d[1] = 209;                                                           /* ERROR_ACTION_NOT_KNOWN */
        qrx_os4_mos_call(m, "dos.library", -462, d, NULL);                    /* SetIoErr */
        *r = 0;
        return 1;
    }
    if (!strcmp(name, "ReadSoftLink")) {
        *r = (uint32_t)-1;                  /* no soft links here */
        return 1;
    }
    if (!strcmp(name, "OBSOLETESeek")) {
        /* the classic Seek (-66): (fh, position, mode) -> old position */
        /* (the registers set here: qrx_os4_mos_call takes 0xFFFFFFFF as "leave it", while
         * OFFSET_BEGINNING is -1; it went as OFFSET_END from the call before) */
        qrx_mos_setreg(m, QRX_MOS_EH_D(1), qrx_os4_arg(m, 1));
        qrx_mos_setreg(m, QRX_MOS_EH_D(2), qrx_os4_arg(m, 2));
        qrx_mos_setreg(m, QRX_MOS_EH_D(3), qrx_os4_arg(m, 3));
        *r = qrx_os4_mos_call(m, "dos.library", -66, NULL, NULL);
        return 1;
    }
    if (!strcmp(name, "DupFileHandle")) {
        /* a second handle for a process' stdin/out/err (clib4's pthread_create needs three):
         * NIL:, there is no second handle on one file here */
        static uint32_t nil;
        uint32_t d[8] = { 0xFFFFFFFFu, 0, 1005, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                          0xFFFFFFFFu };
        if (!nil)
            nil = qrx_mos_perm_str(m, "NIL:");
        d[1] = nil;
        *r = qrx_os4_mos_call(m, "dos.library", -30, d, NULL);         /* Open("NIL:", MODE_OLDFILE) */
        return 1;
    }
    if (!strcmp(name, "GetPID")) {
        /* (process, which): GPID_PROCESS 1, GPID_PARENT 2 - pr_ProcessID/pr_ParentID as
         * QRXOS4's CreateNewProc sets them; the first process is 1 */
        uint32_t pr = qrx_os4_arg(m, 1) ? qrx_os4_arg(m, 1) : m->process;
        if (!qrx_mos_rd32(m, m->process + 248))
            qrx_mos_wr32(m, m->process + 248, 1);
        *r = qrx_mos_rd32(m, pr + (qrx_os4_arg(m, 2) == 2 ? 244 : 248));
        if (!*r && qrx_os4_arg(m, 2) != 2)
            *r = 1;
        return 1;
    }
    if (!strcmp(name, "IsFileSystem")) {
        *r = (uint32_t)-1;              /* every volume and assign is a file system here */
        return 1;
    }
    if (!strcmp(name, "ScanVars")) {
        /* (hook, flags, userdata): the hook per variable with a ScanVarsMsg { size, flags, gdir,
         * name, var, varlen }, until it answers non-zero. The variables are the environment that
         * newlib's getenv reads here; SDL3 fills its hint table this way (SDL_RENDER_DRIVER). */
        extern char **environ;
        uint32_t hook = qrx_os4_arg(m, 1), flags = qrx_os4_arg(m, 2), ud = qrx_os4_arg(m, 3);
        uint32_t msg = hook ? qrx_mos_alloc(m, 24 + 1024 + 4096, MEMF_CLEAR) : 0, n = 0;
        *r = 0;
        for (char **e = environ; msg && e && *e && n < 512; e++) {
            const char *eq = strchr(*e, '=');
            size_t nl = eq ? (size_t)(eq - *e) : 0, vl = eq ? strlen(eq + 1) : 0;
            if (!nl || nl >= 1024 || vl >= 4096)
                continue;
            qrx_mos_put(m, msg + 24, *e, (uint32_t)nl);
            qrx_mos_wr8(m, msg + 24 + (uint32_t)nl, 0);
            qrx_mos_put(m, msg + 24 + 1024, eq + 1, (uint32_t)vl + 1);
            qrx_mos_wr32(m, msg, 24);
            qrx_mos_wr32(m, msg + 4, flags);
            qrx_mos_wr32(m, msg + 8, msg + 24 + (uint32_t)nl);     /* "": a local variable */
            qrx_mos_wr32(m, msg + 12, msg + 24);
            qrx_mos_wr32(m, msg + 16, msg + 24 + 1024);
            qrx_mos_wr32(m, msg + 20, (uint32_t)vl);
            n++;
            if ((*r = qrx_os4_call_hook(m, hook, ud, msg)) != 0)
                break;
        }
        if (msg)
            qrx_mos_dealloc(m, msg);
        return 1;
    }
    if (!strcmp(name, "ParentOfFH")) {
        /* QRXMorphOS' file handles keep no path: the program's drawer, where its files are */
        static const char progdir[] = "PROGDIR:";
        uint32_t s0 = qrx_mos_alloc(m, sizeof(progdir), MEMF_CLEAR);
        uint32_t d[8] = { 0xFFFFFFFFu, s0, (uint32_t)-2, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
        *r = 0;
        if (s0) {
            qrx_mos_put(m, s0, progdir, sizeof(progdir));
            *r = qrx_os4_mos_call(m, "dos.library", LVO_LOCK, d, NULL);
            qrx_mos_dealloc(m, s0);
        }
        return 1;
    }
    if (!strcmp(name, "Delete")) {
        /* AmigaOS 4's name for DeleteFile (-72) */
        uint32_t d[8] = { 0xFFFFFFFFu, qrx_os4_arg(m, 1), 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                          0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
        *r = qrx_os4_mos_call(m, "dos.library", -72, d, NULL);
        return 1;
    }
    if (!strcmp(name, "GetProcSegList")) {
        /* the program is no dos seglist here: clib2 then does without its ELF handle */
        *r = 0;
        return 1;
    }
    if (!strcmp(name, "GetCliProgramName")) {
        /* the classic GetProgramName(buffer, length) */
        uint32_t buf = qrx_os4_arg(m, 1), len = qrx_os4_arg(m, 2), i = 0;
        const char *pn = m->progname;
        if (!buf || !len) { *r = 0; return 1; }
        for (; pn[i] && i + 1 < len; i++)
            qrx_mos_wr8(m, buf + i, (uint8_t)pn[i]);
        qrx_mos_wr8(m, buf + i, 0);
        *r = (uint32_t)-1;
        return 1;
    }
    if (!strcmp(name, "ErrorOutput")) {
        /* pr_CES; QRXMorphOS's processes have none, so it is the output stream */
        qrx_os4_iface_t *f = NULL;
        for (uint32_t i = 0; i < o->nifaces; i++)
            if (o->ifaces[i].mos_lib >= 0 && !strcmp(o->ifaces[i].name, "dos.main"))
                f = &o->ifaces[i];
        *r = 0;
        if (f) {
            qrx_mos_setreg(m, QRX_MOS_EH_A(6), m->libs[f->mos_lib].base);
            *r = qrx_mos_lib_call(m, (uint32_t)f->mos_lib, -60);   /* Output() */
        }
        return 1;
    }
    if (!strcmp(name, "SetProcWindow")) {
        /* pr_WindowPtr: where requesters go; the old value is returned */
        static uint32_t winptr;
        *r = winptr;
        winptr = qrx_os4_arg(m, 1);
        return 1;
    }
    return 0;
}
