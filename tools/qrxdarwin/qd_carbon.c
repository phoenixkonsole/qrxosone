/* QRXDarwin: Carbon natively on the host - Memory Manager (handles) and the File Manager (FSRef,
 * FSFindFolder, catalog information). An FSRef names a host path: "QDFR" + an index into a table
 * of host paths. The Mac domains (user, local, system) live under QRX_DARWIN_HOME
 * (default ~/.qrx-darwin): Users/<name>, Library, System/Library. */
#define _GNU_SOURCE
#include "qd.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))

enum { noErr = 0, ioErr = -36, fnfErr = -43, dupFNErr = -48, paramErr = -50, memFullErr = -108,
       nilHandleErr = -109, dirNFErr = -120, errFSRefsDifferent = -1420 };

static int16_t oserr(int e)
{
    switch (e) {
    case ENOENT: return fnfErr;
    case EEXIST: return dupFNErr;
    case ENOTDIR: return dirNFErr;
    case ENOMEM: return memFullErr;
    case EINVAL: return paramErr;
    default: return ioErr;
    }
}

/* ---- Memory Manager: a handle is the address of a master pointer ---- */
static void f_NewHandle(qd_t *q)
{
    uint32_t mp = qd_malloc(q, 4), d = qd_malloc(q, A(0));
    qd_w32(q, mp, d);
    RET(mp);
}
static void f_NewHandleClear(qd_t *q)
{
    f_NewHandle(q);
    uint32_t h = q->p.cpu.gpr[3];
    memset(qd_ptr(q, qd_r32(q, h)), 0, qd_malloc_size(q, qd_r32(q, h)));
}
static void f_DisposeHandle(qd_t *q)
{
    uint32_t h = A(0);
    if (h) {
        qd_free(q, qd_r32(q, h));
        qd_free(q, h);
    }
}
static void f_GetHandleSize(qd_t *q) { RET(A(0) ? qd_malloc_size(q, qd_r32(q, A(0))) : 0); }
static void f_SetHandleSize(qd_t *q)
{
    uint32_t h = A(0), d = qd_realloc(q, qd_r32(q, h), A(1));
    if (d)
        qd_w32(q, h, d);
}
static void f_NewPtr(qd_t *q) { RET(qd_malloc(q, A(0))); }
static void f_NewPtrClear(qd_t *q) { uint32_t p = qd_malloc(q, A(0)); if (p) memset(qd_ptr(q, p), 0, A(0)); RET(p); }
static void f_DisposePtr(qd_t *q) { qd_free(q, A(0)); }
static void f_GetPtrSize(qd_t *q) { RET(qd_malloc_size(q, A(0))); }
static void f_BlockMove(qd_t *q) { memmove(qd_ptr(q, A(1)), qd_ptr(q, A(0)), A(2)); }
static void f_noop(qd_t *q) { (void)q; }
static void f_noErr(qd_t *q) { RET(0); }
static void f_MemError(qd_t *q) { RET(0); }
static void f_HandToHand(qd_t *q)
{
    uint32_t hp = A(0), h = qd_r32(q, hp), src = qd_r32(q, h), n = qd_malloc_size(q, src);
    uint32_t mp = qd_malloc(q, 4), d = qd_malloc(q, n);
    memcpy(qd_ptr(q, d), qd_ptr(q, src), n);
    qd_w32(q, mp, d);
    qd_w32(q, hp, mp);
    RET(0);
}

/* ---- FSRef ---- */
#define FSREF_MAGIC 0x51444652u    /* "QDFR" */
static char **paths;
static uint32_t npaths, cappaths;

static uint32_t path_id(const char *p)
{
    for (uint32_t i = 0; i < npaths; i++)       /* few distinct paths per program; a hash later */
        if (!strcmp(paths[i], p))
            return i;
    if (npaths == cappaths) {
        cappaths = cappaths ? 2 * cappaths : 64;
        paths = realloc(paths, cappaths * sizeof *paths);
    }
    paths[npaths] = strdup(p);
    return npaths++;
}

static void make_ref(qd_t *q, uint32_t ref, const char *path)
{
    if (!ref)
        return;
    memset(qd_ptr(q, ref), 0, 80);
    qd_w32(q, ref, FSREF_MAGIC);
    qd_w32(q, ref + 4, path_id(path));
}

static const char *ref_path(qd_t *q, uint32_t ref)
{
    if (!ref || qd_r32(q, ref) != FSREF_MAGIC || qd_r32(q, ref + 4) >= npaths)
        return NULL;
    return paths[qd_r32(q, ref + 4)];
}

/* UTF-16 big-endian name -> UTF-8; '/' in Mac names becomes ':' on the host */
static void uni_to_utf8(qd_t *q, uint32_t uni, uint32_t len, char *out, size_t size)
{
    size_t o = 0;
    for (uint32_t i = 0; i < len && o + 4 < size; i++) {
        uint32_t c = qd_r16(q, uni + 2 * i);
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < len) {
            uint32_t d = qd_r16(q, uni + 2 * (i + 1));
            c = 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00);
            i++;
        }
        if (c == '/')
            c = ':';
        if (c < 0x80) out[o++] = (char)c;
        else if (c < 0x800) { out[o++] = (char)(0xC0 | c >> 6); out[o++] = (char)(0x80 | (c & 63)); }
        else if (c < 0x10000) { out[o++] = (char)(0xE0 | c >> 12); out[o++] = (char)(0x80 | ((c >> 6) & 63)); out[o++] = (char)(0x80 | (c & 63)); }
        else { out[o++] = (char)(0xF0 | c >> 18); out[o++] = (char)(0x80 | ((c >> 12) & 63)); out[o++] = (char)(0x80 | ((c >> 6) & 63)); out[o++] = (char)(0x80 | (c & 63)); }
    }
    out[o] = 0;
}

/* UTF-8 -> HFSUniStr255 (length word + 255 UTF-16 units) */
static void put_unistr(qd_t *q, uint32_t dst, const char *s)
{
    uint32_t n = 0;
    const uint8_t *p = (const uint8_t *)s;
    while (*p && n < 255) {
        uint32_t c = *p++;
        if (c >= 0xF0) { c = (c & 7) << 18; c |= (*p++ & 63u) << 12; c |= (*p++ & 63u) << 6; c |= *p++ & 63u; }
        else if (c >= 0xE0) { c = (c & 15) << 12; c |= (*p++ & 63u) << 6; c |= *p++ & 63u; }
        else if (c >= 0xC0) { c = (c & 31) << 6; c |= *p++ & 63u; }
        if (c == ':') c = '/';
        if (c >= 0x10000 && n < 254) {
            c -= 0x10000;
            qd_w16(q, dst + 2 + 2 * n++, (uint16_t)(0xD800 + (c >> 10)));
            qd_w16(q, dst + 2 + 2 * n++, (uint16_t)(0xDC00 + (c & 1023)));
        } else {
            qd_w16(q, dst + 2 + 2 * n++, (uint16_t)c);
        }
    }
    qd_w16(q, dst, (uint16_t)n);
}

static const char *home_root(char *buf, size_t size)
{
    const char *h = getenv("QRX_DARWIN_HOME");
    if (h)
        snprintf(buf, size, "%s", h);
    else
        snprintf(buf, size, "%s/.qrx-darwin", getenv("HOME") ? getenv("HOME") : "/tmp");
    return buf;
}

static int mkdirs(const char *path)
{
    char tmp[4096];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            mkdir(tmp, 0755);
            *p = '/';
        }
    return mkdir(tmp, 0755) == 0 || errno == EEXIST ? 0 : -1;
}

/* FSFindFolder(vRefNum, folderType, createFolder, FSRef *) */
static void f_FSFindFolder(qd_t *q)
{
    int16_t domain = (int16_t)A(0);
    uint32_t type = A(1);
    int create = (A(2) & 0xFF) != 0;
    char root[4096], dom[4096], path[4096];
    home_root(root, sizeof root);
    const char *user = getenv("USER") ? getenv("USER") : "qrx";
    switch (domain) {
    case -32766: snprintf(dom, sizeof dom, "%s/System", root); break;          /* kSystemDomain */
    case -32765: case -32764: snprintf(dom, sizeof dom, "%s", root); break;     /* local, network */
    default: snprintf(dom, sizeof dom, "%s/Users/%s", root, user); break;       /* user, on app disk */
    }
    const char *sub;
    char other[8];
    switch (type) {
    case 0x646C6962: sub = "Library"; break;                     /* 'dlib' */
    case 0x70726566: sub = "Library/Preferences"; break;         /* 'pref' */
    case 0x61737570: sub = "Library/Application Support"; break; /* 'asup' */
    case 0x63616368: sub = "Library/Caches"; break;              /* 'cach' */
    case 0x666F6E74: sub = "Library/Fonts"; break;               /* 'font' */
    case 0x64657363: case 0x6465736B: sub = "Desktop"; break;    /* 'desk' */
    case 0x646F6373: sub = "Documents"; break;                   /* 'docs' */
    case 0x74656D70: case 0x63686E67: sub = "tmp"; break;        /* 'temp', 'chng' */
    case 0x6170707A: case 0x61707073: sub = "Applications"; break; /* 'appz', 'apps' */
    case 0x6D616373: sub = "System"; break;                      /* 'macs' */
    case 0x7573726D: sub = "Music"; break;
    case 0x6D646F63: sub = "Movies"; break;
    case 0x70646F63: sub = "Pictures"; break;
    default:
        other[0] = (char)(type >> 24); other[1] = (char)(type >> 16); other[2] = (char)(type >> 8); other[3] = (char)type;
        other[4] = 0;
        for (int i = 0; i < 4; i++) if (other[i] == '/' || !other[i]) other[i] = '_';
        snprintf(path, sizeof path, "%s/Library/%s", dom, other);
        sub = NULL;
    }
    if (sub)
        snprintf(path, sizeof path, "%s/%s", dom, sub);
    struct stat st;
    if (stat(path, &st)) {
        if (!create && type != 0x646C6962 && type != 0x70726566 && type != 0x74656D70) {
            RET(fnfErr);
            return;
        }
        if (mkdirs(path)) { RET(oserr(errno)); return; }
    }
    make_ref(q, A(3), path);
    RET(noErr);
}

/* FSPathMakeRef(const UInt8 *path, FSRef *ref, Boolean *isDirectory) */
static void f_FSPathMakeRef(qd_t *q)
{
    char b[4096];
    const char *p = qd_host_path(q, qd_str(q, A(0)), b, sizeof b);
    struct stat st;
    if (stat(p, &st)) { RET(oserr(errno)); return; }
    make_ref(q, A(1), p);
    if (A(2))
        *qd_ptr(q, A(2)) = S_ISDIR(st.st_mode);
    RET(noErr);
}

/* FSRefMakePath(const FSRef *, UInt8 *path, UInt32 maxPathSize) */
static void f_FSRefMakePath(qd_t *q)
{
    const char *p = ref_path(q, A(0));
    if (!p) { RET(paramErr); return; }
    size_t n = strlen(p);
    if (n + 1 > A(2)) { RET(-2110); return; }   /* buffersTooSmall */
    memcpy(qd_ptr(q, A(1)), p, n + 1);
    RET(noErr);
}

static void f_FSCompareFSRefs(qd_t *q)
{
    const char *a = ref_path(q, A(0)), *b = ref_path(q, A(1));
    if (!a || !b) { RET(paramErr); return; }
    RET(strcmp(a, b) ? errFSRefsDifferent : noErr);
}

static void child_path(qd_t *q, uint32_t parent, uint32_t len, uint32_t uni, char *out, size_t size, int *ok)
{
    const char *p = ref_path(q, parent);
    char name[1024];
    *ok = p != NULL;
    if (!p)
        return;
    uni_to_utf8(q, uni, len, name, sizeof name);
    snprintf(out, size, "%s/%s", p, name);
}

/* FSMakeFSRefUnicode(parent, nameLength, name, textEncodingHint, FSRef *newRef) */
static void f_FSMakeFSRefUnicode(qd_t *q)
{
    char path[4096];
    int ok;
    child_path(q, A(0), A(1), A(2), path, sizeof path, &ok);
    if (!ok) { RET(paramErr); return; }
    struct stat st;
    if (stat(path, &st)) { RET(oserr(errno)); return; }
    make_ref(q, A(4), path);
    RET(noErr);
}

/* UTCDateTime: highSeconds (16), lowSeconds (32), fraction (16); seconds since 1904 */
static void put_utc(qd_t *q, uint32_t a, time_t t)
{
    uint64_t s = (uint64_t)t + 2082844800ull;
    qd_w16(q, a, (uint16_t)(s >> 32));
    qd_w32(q, a + 2, (uint32_t)s);
    qd_w16(q, a + 6, 0);
}

static void put_u64(qd_t *q, uint32_t a, uint64_t v) { qd_w32(q, a, (uint32_t)(v >> 32)); qd_w32(q, a + 4, (uint32_t)v); }

/* FSCatalogInfo (144 bytes) for a host path; all fields, whatever whichInfo asks */
static int put_catinfo(qd_t *q, const char *path, uint32_t ci)
{
    struct stat st;
    if (stat(path, &st))
        return oserr(errno);
    if (!ci)
        return noErr;
    memset(qd_ptr(q, ci), 0, 144);
    qd_w16(q, ci, S_ISDIR(st.st_mode) ? 0x10 : 0);           /* nodeFlags: kFSNodeIsDirectoryMask */
    qd_w16(q, ci + 2, (uint16_t)-100);                        /* volume */
    qd_w32(q, ci + 4, 2);
    qd_w32(q, ci + 8, (uint32_t)st.st_ino);
    put_utc(q, ci + 16, st.st_ctime);
    put_utc(q, ci + 24, st.st_mtime);
    put_utc(q, ci + 32, st.st_ctime);
    put_utc(q, ci + 40, st.st_atime);
    qd_w32(q, ci + 56, st.st_uid);
    qd_w32(q, ci + 60, st.st_gid);
    qd_w32(q, ci + 64, st.st_mode & 07777);
    if (!S_ISDIR(st.st_mode)) {
        put_u64(q, ci + 104, (uint64_t)st.st_size);
        put_u64(q, ci + 112, (uint64_t)st.st_blocks * 512);
        /* the resource fork as AppleDouble/._ is not looked at yet */
    } else {
        uint32_t n = 0;
        char cmd[4200];
        (void)cmd;
        qd_w32(q, ci + 136, n);                               /* valence: not counted */
    }
    return noErr;
}

/* FSGetCatalogInfo(ref, whichInfo, FSCatalogInfo *, HFSUniStr255 *outName, FSSpec *, FSRef *parent) */
static void f_FSGetCatalogInfo(qd_t *q)
{
    const char *p = ref_path(q, A(0));
    if (!p) { RET(paramErr); return; }
    int e = put_catinfo(q, p, A(2));
    if (e) { RET(e); return; }
    if (A(3)) {
        const char *slash = strrchr(p, '/');
        put_unistr(q, A(3), slash ? slash + 1 : p);
    }
    if (A(5)) {
        char par[4096];
        snprintf(par, sizeof par, "%s", p);
        char *slash = strrchr(par, '/');
        if (slash && slash != par) *slash = 0;
        else snprintf(par, sizeof par, "/");
        make_ref(q, A(5), par);
    }
    RET(noErr);
}

/* FSCreateFileUnicode(parent, nameLength, name, whichInfo, catalogInfo, FSRef *newRef, FSSpec *newSpec) */
static void f_FSCreateFileUnicode(qd_t *q)
{
    char path[4096];
    int ok;
    child_path(q, A(0), A(1), A(2), path, sizeof path, &ok);
    if (!ok) { RET(paramErr); return; }
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0644);
    if (fd < 0) { RET(oserr(errno)); return; }
    close(fd);
    make_ref(q, A(5), path);
    RET(noErr);
}

/* FSCreateDirectoryUnicode(parent, nameLength, name, whichInfo, catalogInfo, newRef, newSpec, UInt32 *newDirID) */
static void f_FSCreateDirectoryUnicode(qd_t *q)
{
    char path[4096];
    int ok;
    child_path(q, A(0), A(1), A(2), path, sizeof path, &ok);
    if (!ok) { RET(paramErr); return; }
    if (mkdir(path, 0755)) { RET(oserr(errno)); return; }
    make_ref(q, A(5), path);
    if (A(7)) {
        struct stat st;
        stat(path, &st);
        qd_w32(q, A(7), (uint32_t)st.st_ino);
    }
    RET(noErr);
}

/* FSDeleteObject(const FSRef *) */
static void f_FSDeleteObject(qd_t *q)
{
    const char *p = ref_path(q, A(0));
    if (!p) { RET(paramErr); return; }
    RET(remove(p) ? oserr(errno) : noErr);
}

/* aliases are not resolved yet: the reference stands for itself */
static void f_FSResolveAlias(qd_t *q) { RET(fnfErr); }

const qd_export_t qd_carbon_files[] = {
    { "_NewHandle", f_NewHandle }, { "_NewHandleClear", f_NewHandleClear }, { "_DisposeHandle", f_DisposeHandle },
    { "_GetHandleSize", f_GetHandleSize }, { "_SetHandleSize", f_SetHandleSize }, { "_HLock", f_noop },
    { "_HUnlock", f_noop }, { "_HPurge", f_noop }, { "_HNoPurge", f_noop }, { "_MoveHHi", f_noop },
    { "_HLockHi", f_noop }, { "_NewPtr", f_NewPtr }, { "_NewPtrClear", f_NewPtrClear }, { "_NewPtrSys", f_NewPtr },
    { "_NewPtrSysClear", f_NewPtrClear }, { "_DisposePtr", f_DisposePtr }, { "_GetPtrSize", f_GetPtrSize },
    { "_BlockMove", f_BlockMove }, { "_BlockMoveData", f_BlockMove }, { "_MemError", f_MemError },
    { "_HandToHand", f_HandToHand },
    { "_FSFindFolder", f_FSFindFolder }, { "_FSPathMakeRef", f_FSPathMakeRef }, { "_FSRefMakePath", f_FSRefMakePath },
    { "_FSCompareFSRefs", f_FSCompareFSRefs }, { "_FSMakeFSRefUnicode", f_FSMakeFSRefUnicode },
    { "_FSGetCatalogInfo", f_FSGetCatalogInfo }, { "_FSCreateFileUnicode", f_FSCreateFileUnicode },
    { "_FSCreateDirectoryUnicode", f_FSCreateDirectoryUnicode }, { "_FSDeleteObject", f_FSDeleteObject },
    { "_FSResolveAlias", f_FSResolveAlias },
    { NULL, NULL, 0, NULL }
};
