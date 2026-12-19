/* QRXDarwin: Carbon natively on the host - Memory Manager (handles) and the File Manager (FSRef,
 * FSFindFolder, catalog information). An FSRef names a host path: "QDFR" + an index into a table
 * of host paths. The Mac domains (user, local, system) live under QRX_DARWIN_HOME
 * (default ~/.qrx-darwin): Users/<name>, Library, System/Library. */
#define _GNU_SOURCE
#include "qd.h"

#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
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
#define nsvErr (-35)
#define VOLUME_NAME "Macintosh HD"
#define DIRID_BASE 100              /* directory ids: path ids + 100 (1 and 2 are the volume's) */
#define VREFNUM ((uint16_t)-100)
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
/* the Mac directory id of a host directory: the host root is the volume's root directory (2),
 * whose parent is 1, so walks up the parent chain end */
static uint32_t dir_id(const char *p)
{
    return !strcmp(p, "/") ? 2 : path_id(p) + DIRID_BASE;
}

static void make_ref(qd_t *q, uint32_t ref, const char *path)
{
    if (!ref)
        return;
    char b[4096];
    size_t n = snprintf(b, sizeof b, "%s", path);
    while (n > 1 && n < sizeof b && b[n - 1] == '/') b[--n] = 0;   /* "dir/" names "dir" */
    memset(qd_ptr(q, ref), 0, 80);
    qd_w32(q, ref, FSREF_MAGIC);
    qd_w32(q, ref + 4, path_id(b));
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

static int find_folder(qd_t *q, int16_t domain, uint32_t type, int create, char *path);
static void put_spec(qd_t *q, uint32_t spec, const char *path);

/* FSFindFolder(vRefNum, folderType, createFolder, FSRef *) */
static void f_FSFindFolder(qd_t *q)
{
    char path[4096];
    int e = find_folder(q, (int16_t)A(0), A(1), (A(2) & 0xFF) != 0, path);
    if (!e)
        make_ref(q, A(3), path);
    else if (getenv("QRX_DARWIN_TRACE_FILES"))
        fprintf(stderr, "qrx-darwin: FSFindFolder %d '%c%c%c%c' -> %d\n", (int16_t)A(0), (char)(A(1) >> 24), (char)(A(1) >> 16),
                (char)(A(1) >> 8), (char)A(1), e);
    RET(e);
}

static int find_folder(qd_t *q, int16_t domain, uint32_t type, int create, char *path)
{
    char root[4096], dom[4096];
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
    case 0x7573726D: case 0xB5646F63: sub = "Music"; break;   /* 'µdoc' */
    case 0x6D646F63: sub = "Movies"; break;
    case 0x70646F63: sub = "Pictures"; break;
    case 0x646F776E: sub = "Downloads"; break;                   /* 'down' */
    case 0x73697465: sub = "Sites"; break;                       /* 'site' */
    case 0x63757372: sub = "."; break;                           /* 'cusr': the home folder */
    case 0x6672616D: sub = "Library/Frameworks"; break;          /* 'fram' */
    case 0x70756262: sub = "Public"; break;                      /* 'pubb' */
    case 0x75746D70: sub = "tmp"; break;                         /* 'utmp': temporary items */
    case 0xC46E6574: sub = "Library/Internet Plug-Ins"; break;   /* 'ƒnet' */
    case 0x7066726D: sub = "Library/PrivateFrameworks"; break;   /* 'pfrm' */
    case 0x74727368: sub = ".Trash"; break;                      /* 'trsh' */
    case 0x73646174:                                             /* 'sdat': /Users/Shared */
        snprintf(dom, sizeof dom, "%s/Users", root);
        sub = "Shared";
        break;
    default:
        if (!getenv("QRX_DARWIN_ANY_FOLDER")) return fnfErr;   /* an unknown type: no such folder (QRX_DARWIN_ANY_FOLDER: a Library folder by its code) */
        other[0] = (char)(type >> 24); other[1] = (char)(type >> 16); other[2] = (char)(type >> 8); other[3] = (char)type;
        other[4] = 0;
        for (int i = 0; i < 4; i++) if (other[i] == '/' || !other[i]) other[i] = '_';
        snprintf(path, 4096, "%s/Library/%s", dom, other);
        sub = NULL;
    }
    if (sub)
        snprintf(path, 4096, "%s/%s", dom, sub);
    struct stat st;
    (void)q;
    /* the system's frameworks: those a program's installer put into QRX_DARWIN_ROOT (CoreFP) */
    if ((type == 0x6672616D || type == 0x7066726D) && (domain == -32766 || domain == -32765) && getenv("QRX_DARWIN_ROOT")) {
        char sys[4096];
        snprintf(sys, sizeof sys, "%s/System/%s", getenv("QRX_DARWIN_ROOT"), sub);
        if (!stat(sys, &st)) { snprintf(path, 4096, "%s", sys); return noErr; }
    }
    if (stat(path, &st)) {
        /* the folders every Mac OS X user has are made on first use */
        /* user folders of an account (any type in the user domain): made too */
        if (domain != -32763 && domain != -32767 && !create && type != 0x646C6962 && type != 0x70726566 && type != 0x74656D70 && type != 0x646F6373 &&
            type != 0x61737570 && type != 0x63616368 && type != 0x6465736B && type != 0x64657363 && type != 0x666F6E74 &&
            type != 0x7573726D && type != 0x6D646F63 && type != 0x70646F63 && type != 0x646F776E && type != 0x63757372 &&
            type != 0x70756262 && type != 0x75746D70 && type != 0x74727368 && type != 0x73646174)
            return fnfErr;
        if (mkdirs(path))
            return oserr(errno);
    }
    return noErr;
}

/* FSPathMakeRef(const UInt8 *path, FSRef *ref, Boolean *isDirectory) */
static void f_FSPathMakeRef(qd_t *q)
{
    char b[4096];
    const char *p = qd_host_path(q, qd_str(q, A(0)), b, sizeof b);
    struct stat st;
    if (stat(p, &st)) {
        if (getenv("QRX_DARWIN_TRACE_FILES")) fprintf(stderr, "qrx-darwin: FSPathMakeRef %s: %s\n", p, strerror(errno));
        RET(oserr(errno));
        return;
    }
    make_ref(q, A(1), p);
    if (A(2))
        *qd_ptr(q, A(2)) = S_ISDIR(st.st_mode);
    RET(noErr);
}

/* FSRefMakePath(const FSRef *, UInt8 *path, UInt32 maxPathSize) */
static void f_FSRefMakePath(qd_t *q)
{
    const char *p = ref_path(q, A(0));
    if (getenv("QRX_DARWIN_TRACE_FILES")) fprintf(stderr, "qrx-darwin: FSRefMakePath -> %s\n", p ? p : "(null)");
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
    if (stat(path, &st)) {
        if (getenv("QRX_DARWIN_TRACE_FILES")) fprintf(stderr, "qrx-darwin: FSMakeFSRefUnicode %s: %s\n", path, strerror(errno));
        RET(oserr(errno)); return;
    }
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
    {
        char par[4096];
        snprintf(par, sizeof par, "%s", path);
        char *sl = strrchr(par, '/');
        if (sl && sl != par) *sl = 0;
        qd_w32(q, ci + 4, dir_id(par));
        qd_w32(q, ci + 8, dir_id(path));
    }
    put_utc(q, ci + 16, st.st_ctime);
    put_utc(q, ci + 24, st.st_mtime);
    put_utc(q, ci + 32, st.st_ctime);
    put_utc(q, ci + 40, st.st_atime);
    qd_w32(q, ci + 56, st.st_uid);
    qd_w32(q, ci + 60, st.st_gid);
    qd_w32(q, ci + 64, st.st_mode & 07777);
    /* permissions.userAccess: what this user may do (kioACAccessOwner/UserWrite/UserRead/UserSearch) */
    *qd_ptr(q, ci + 65) = (uint8_t)((st.st_uid == getuid() ? 0x80 : 0) | (!access(path, W_OK) ? 0x04 : 0) |
                               (!access(path, R_OK) ? 0x02 : 0) | (!access(path, X_OK) ? 0x01 : 0));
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
    if (A(4))
        put_spec(q, A(4), p);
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

/* FSGetVolumeParms(volume, GetVolParmsInfoBuffer *, size): version 4, a local volume with file IDs, long names */
static void f_FSGetVolumeParms(qd_t *q)
{
    uint32_t b = A(1), n = A(2);
    if (!b) { RET(paramErr); return; }
    uint8_t tmp[32] = { 0 };
    tmp[1] = 4;                                                /* vMVersion */
    tmp[3] = 0x01;                                             /* vMAttrib: bHasFileIDs (1 << 16) */
    tmp[31] = 255;                                             /* vMMaxNameLength */
    memcpy(qd_ptr(q, b), tmp, n < sizeof tmp ? n : sizeof tmp);
    RET(noErr);
}

/* FSGetVolumeInfo(volume, index, FSVolumeRefNum *actual, whichInfo, FSVolumeInfo * (126 bytes), HFSUniStr255 *name,
 * FSRef *root): one writable HFS+ volume (-100) whose root is the mapped "/" */
static void f_FSGetVolumeInfo(qd_t *q)
{
    int16_t vol = (int16_t)A(0);
    if (A(1) > 1 || (!A(1) && vol != -100 && vol != 0 && vol != -1)) { RET((uint32_t)-35); return; }   /* nsvErr */
    if (A(2)) qd_w16(q, A(2), (uint16_t)-100);
    char b[4096];
    const char *root = qd_host_path(q, "/", b, sizeof b);
    if (A(4)) {
        uint32_t vi = A(4);
        memset(qd_ptr(q, vi), 0, 126);
        time_t t = time(NULL);
        put_utc(q, vi, t); put_utc(q, vi + 8, t);
        struct statvfs sv;
        uint64_t total = 64ull << 30, avail = 32ull << 30;
        if (root && !statvfs(root, &sv)) { total = (uint64_t)sv.f_blocks * sv.f_frsize; avail = (uint64_t)sv.f_bavail * sv.f_frsize; }
        put_u64(q, vi + 40, total);
        put_u64(q, vi + 48, avail);
        qd_w32(q, vi + 56, 4096);
        qd_w32(q, vi + 60, (uint32_t)(total / 4096));
        qd_w32(q, vi + 64, (uint32_t)(avail / 4096));
        qd_w32(q, vi + 80, 1000);                                /* nextCatalogID */
        qd_w16(q, vi + 116, 0);                                  /* flags: not locked */
        qd_w16(q, vi + 120, 0x482B);                             /* 'H+' */
        qd_w16(q, vi + 122, 1);
    }
    if (A(5)) put_unistr(q, A(5), "Macintosh HD");
    if (A(6) && root) make_ref(q, A(6), root);
    RET(noErr);
}

/* directory iterators: FSOpenIterator(container, options, FSIterator *), FSGetCatalogInfoBulk(iter, max,
 * ItemCount *actual, Boolean *changed, whichInfo, FSCatalogInfo[] (144 bytes), FSRef[] (80), FSSpec[] (70),
 * HFSUniStr255[] (512)), FSCloseIterator(iter); subtree iteration lists the first level only */
#define MAX_ITERS 64
static struct { DIR *d; char path[4096]; } iters[MAX_ITERS];
static void f_FSOpenIterator(qd_t *q)
{
    const char *p = ref_path(q, A(0));
    if (!p || !A(2)) { RET(paramErr); return; }
    for (int i = 0; i < MAX_ITERS; i++)
        if (!iters[i].d) {
            if (!(iters[i].d = opendir(p))) { RET(oserr(errno)); return; }
            snprintf(iters[i].path, sizeof iters[i].path, "%s", p);
            qd_w32(q, A(2), 0x49540000u + (uint32_t)i);
            RET(noErr);
            return;
        }
    RET((uint32_t)-108);                                       /* memFullErr */
}
static int iter_index(uint32_t it) { int i = (int)(it - 0x49540000u); return i >= 0 && i < MAX_ITERS && iters[i].d ? i : -1; }
static void f_FSCloseIterator(qd_t *q)
{
    int i = iter_index(A(0));
    if (i < 0) { RET(paramErr); return; }
    closedir(iters[i].d);
    iters[i].d = NULL;
    RET(noErr);
}
static void f_FSGetCatalogInfoBulk(qd_t *q)
{
    int i = iter_index(A(0));
    uint32_t max = A(1), n = 0, ci = A(5), refs = A(6), specs = A(7), names = qd_arg(q, 8);
    if (A(3)) *qd_ptr(q, A(3)) = 0;
    if (i < 0) { RET(paramErr); return; }
    struct dirent *de;
    while (n < max && (de = readdir(iters[i].d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char path[4096];
        snprintf(path, sizeof path, "%s/%s", iters[i].path, de->d_name);
        if (ci) put_catinfo(q, path, ci + 144 * n);
        if (refs) make_ref(q, refs + 80 * n, path);
        if (specs) put_spec(q, specs + 70 * n, path);
        if (names) put_unistr(q, names + 512 * n, de->d_name);
        n++;
    }
    if (A(2)) qd_w32(q, A(2), n);
    RET(n ? noErr : (uint32_t)-1417);                          /* errFSNoMoreItems */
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

/* FSMoveObject(const FSRef *ref, const FSRef *destDirectory, FSRef *newRef): within one host file system */
static void f_FSMoveObject(qd_t *q)
{
    const char *p = ref_path(q, A(0)), *d = ref_path(q, A(1));
    if (!p || !d) { RET(paramErr); return; }
    char src[4096], dst[4096];
    snprintf(src, sizeof src, "%s", p);
    const char *base = strrchr(src, '/');
    snprintf(dst, sizeof dst, "%s/%s", d, base ? base + 1 : src);
    if (getenv("QRX_DARWIN_TRACE_FILES")) fprintf(stderr, "qrx-darwin: FSMoveObject %s -> %s\n", src, dst);
    if (!access(dst, F_OK)) { RET(-48); return; }            /* dupFNErr */
    if (rename(src, dst)) { RET(oserr(errno)); return; }
    if (A(2)) make_ref(q, A(2), dst);
    RET(noErr);
}
/* FSRenameUnicode(ref, nameLength, name, textEncodingHint, FSRef *newRef): in its directory */
static void f_FSRenameUnicode(qd_t *q)
{
    const char *p = ref_path(q, A(0));
    if (!p) { RET(paramErr); return; }
    char src[4096], dst[4096], name[1024];
    snprintf(src, sizeof src, "%s", p);
    uni_to_utf8(q, A(2), A(1), name, sizeof name);
    if (!name[0] || strchr(name, '/')) { RET(-37); return; }  /* bdNamErr */
    char *slash = strrchr(src, '/');
    snprintf(dst, sizeof dst, "%.*s/%s", slash ? (int)(slash - src) : 0, src, name);
    if (getenv("QRX_DARWIN_TRACE_FILES")) fprintf(stderr, "qrx-darwin: FSRenameUnicode %s -> %s\n", src, dst);
    if (strcmp(src, dst) && !access(dst, F_OK)) { RET(-48); return; }   /* dupFNErr */
    if (rename(src, dst)) { RET(oserr(errno)); return; }
    if (A(4)) make_ref(q, A(4), dst);
    RET(noErr);
}
/* FSExchangeObjects(ref, destRef): the two files swap their contents, the names (and refs) stay;
 * iTunes saves its library like this. Atomic through renameat2(RENAME_EXCHANGE), else three renames. */
static void f_FSExchangeObjects(qd_t *q)
{
    const char *pa = ref_path(q, A(0)), *pb;
    if (!pa) { RET(paramErr); return; }
    char a[4096], b[4096], t[4200];
    snprintf(a, sizeof a, "%s", pa);
    pb = ref_path(q, A(1));
    if (!pb) { RET(paramErr); return; }
    snprintf(b, sizeof b, "%s", pb);
    if (getenv("QRX_DARWIN_TRACE_FILES")) fprintf(stderr, "qrx-darwin: FSExchangeObjects %s <-> %s\n", a, b);
#ifdef RENAME_EXCHANGE
    if (!renameat2(AT_FDCWD, a, AT_FDCWD, b, RENAME_EXCHANGE)) { RET(noErr); return; }
#endif
    snprintf(t, sizeof t, "%s.qrx-exchange", a);
    if (rename(a, t)) { RET(oserr(errno)); return; }
    if (rename(b, a)) { int e = errno; rename(t, a); RET(oserr(e)); return; }
    if (rename(t, b)) { RET(oserr(errno)); return; }
    RET(noErr);
}
/* FNNotify(const FSRef *, FNMessage, OptionBits): nobody watches folders here */
static void f_FNNotify(qd_t *q) { RET(noErr); }

/* aliases are not resolved yet: the reference stands for itself */

/* ---- for the other libraries ---- */
int qd_fsref_from_path(qd_t *q, uint32_t ref, const char *path)
{
    struct stat st;
    if (stat(path, &st))
        return fnfErr;
    make_ref(q, ref, path);
    return noErr;
}
const char *qd_fsref_path(qd_t *q, uint32_t ref) { return ref_path(q, ref); }
uint32_t qd_new_handle(qd_t *q, uint32_t size)
{
    uint32_t mp = qd_malloc(q, 4), d = qd_malloc(q, size ? size : 4);
    qd_w32(q, mp, d);
    return mp;
}

/* ---- FSSpec: vRefNum (16), parID (32), name (Str63); 70 bytes ---- */
static uint32_t default_dir;
static const char *dir_path(uint32_t dirid)
{
    if (dirid >= DIRID_BASE && dirid - DIRID_BASE < npaths)
        return paths[dirid - DIRID_BASE];
    if (dirid == 1 || dirid == 2)
        return "/";
    return NULL;
}

/* the default directory (vRefNum 0, dirID 0) is the application's folder, as the Finder sets it:
 * the folder holding a CFM program, or the one holding an .app bundle */
void qd_set_default_dir(const char *exe)
{
    char d[4096];
    snprintf(d, sizeof d, "%s", exe);
    char *m = strstr(d, ".app/Contents/MacOS/");
    if (m) m[4] = 0;
    char *sl = strrchr(d, '/');
    if (!sl) return;
    if (sl == d) sl[1] = 0; else *sl = 0;
    default_dir = dir_id(d);
}

/* Mac name (MacRoman Pascal string) -> UTF-8 host name */
static void mac_name(const uint8_t *p, int n, char *out, size_t size)
{
    static const uint16_t hi[128] = {
        0xC4, 0xC5, 0xC7, 0xC9, 0xD1, 0xD6, 0xDC, 0xE1, 0xE0, 0xE2, 0xE4, 0xE3, 0xE5, 0xE7, 0xE9, 0xE8,
        0xEA, 0xEB, 0xED, 0xEC, 0xEE, 0xEF, 0xF1, 0xF3, 0xF2, 0xF4, 0xF6, 0xF5, 0xFA, 0xF9, 0xFB, 0xFC,
        0x2020, 0xB0, 0xA2, 0xA3, 0xA7, 0x2022, 0xB6, 0xDF, 0xAE, 0xA9, 0x2122, 0xB4, 0xA8, 0x2260, 0xC6, 0xD8,
        0x221E, 0xB1, 0x2264, 0x2265, 0xA5, 0xB5, 0x2202, 0x2211, 0x220F, 0x3C0, 0x222B, 0xAA, 0xBA, 0x3A9, 0xE6, 0xF8,
        0xBF, 0xA1, 0xAC, 0x221A, 0x192, 0x2248, 0x2206, 0xAB, 0xBB, 0x2026, 0xA0, 0xC0, 0xC3, 0xD5, 0x152, 0x153,
        0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0xF7, 0x25CA, 0xFF, 0x178, 0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02,
        0x2021, 0xB7, 0x201A, 0x201E, 0x2030, 0xC2, 0xCA, 0xC1, 0xCB, 0xC8, 0xCD, 0xCE, 0xCF, 0xCC, 0xD3, 0xD4,
        0xF8FF, 0xD2, 0xDA, 0xDB, 0xD9, 0x131, 0x2C6, 0x2DC, 0xAF, 0x2D8, 0x2D9, 0x2DA, 0xB8, 0x2DD, 0x2DB, 0x2C7,
    };
    size_t o = 0;
    for (int i = 0; i < n && o + 4 < size; i++) {
        uint32_t c = p[i];
        if (c >= 0x80) c = hi[c - 0x80];
        if (c == '/') c = ':';
        if (c < 0x80) out[o++] = (char)c;
        else if (c < 0x800) { out[o++] = (char)(0xC0 | c >> 6); out[o++] = (char)(0x80 | (c & 63)); }
        else { out[o++] = (char)(0xE0 | c >> 12); out[o++] = (char)(0x80 | ((c >> 6) & 63)); out[o++] = (char)(0x80 | (c & 63)); }
    }
    out[o] = 0;
}

/* names longer than an FSSpec holds (63) are shortened the way Mac OS X does, "start#ID.ext", and
 * the shortened name leads back to the long one */
#define MAX_LONG_NAMES 4096
static char *long_names[MAX_LONG_NAMES];
static int nlong_names;
static void short_name(const char *leaf, char *out, size_t size)
{
    int id = -1;
    for (int i = 0; i < nlong_names; i++) if (!strcmp(long_names[i], leaf)) { id = i; break; }
    if (id < 0 && nlong_names < MAX_LONG_NAMES) { id = nlong_names; long_names[nlong_names++] = strdup(leaf); }
    const char *dot = strrchr(leaf, '.');
    size_t el = dot && strlen(dot) <= 8 ? strlen(dot) : 0;
    char tag[16];
    snprintf(tag, sizeof tag, "#%X", id + 0x1000);
    size_t keep = 63 - strlen(tag) - el;
    snprintf(out, size, "%.*s%s%s", (int)keep, leaf, tag, el ? dot : "");
}
static const char *long_name(const char *comp)
{
    const char *h = strrchr(comp, '#');
    if (!h) return comp;
    unsigned id = (unsigned)strtoul(h + 1, NULL, 16) - 0x1000;
    if (id < (unsigned)nlong_names) {
        char s[256];
        short_name(long_names[id], s, sizeof s);
        if (!strcmp(s, comp)) return long_names[id];
    }
    return comp;
}

/* a Mac path (Pascal string, ':'-separated, relative when it starts with ':') against a directory id */
static int resolve_mac_path(uint32_t dirid, const uint8_t *name, char *out, size_t size)
{
    if (!dirid) dirid = default_dir ? default_dir : 2;
    const char *base = dir_path(dirid);
    int n = name ? name[0] : 0;
    const uint8_t *p = name ? name + 1 : NULL;
    if (n && p[0] != ':' && memchr(p, ':', n)) {
        /* a full path "Volume:dir:file" when the first name is the volume's (the host root); programs
         * also pass "folder:file" relative to the directory, which the Mac resolves that way when no
         * volume has that name */
        const uint8_t *c = memchr(p, ':', n);
        if ((size_t)(c - p) == strlen(VOLUME_NAME) && !strncasecmp((const char *)p, VOLUME_NAME, c - p)) {
            base = "/";
            n -= (int)(c - p);
            p = c;
        }
    }
    if (!base)
        return -1;
    snprintf(out, size, "%s", base);
    int i = 0;
    if (n && p[0] == ':') i = 1;
    while (i < n) {
        int j = i;
        while (j < n && p[j] != ':') j++;
        if (j == i) {                                  /* "::" goes up */
            char *sl = strrchr(out, '/');
            if (sl && sl != out) *sl = 0;
        } else {
            char comp[1024];
            mac_name(p + i, j - i, comp, sizeof comp);
            size_t l = strlen(out);
            snprintf(out + l, size - l, "%s%s", l && out[l - 1] == '/' ? "" : "/", long_name(comp));
        }
        i = j + 1;
    }
    qd_fold_case(out);
    return 0;
}

static void put_spec(qd_t *q, uint32_t spec, const char *path)
{
    char par[4096];
    snprintf(par, sizeof par, "%s", path);
    char *sl = strrchr(par, '/');
    const char *leaf = sl ? sl + 1 : par;
    char leafb[256];
    snprintf(leafb, sizeof leafb, "%s", leaf);
    if (sl && sl != par) *sl = 0;
    else snprintf(par, sizeof par, "/");
    memset(qd_ptr(q, spec), 0, 70);
    qd_w16(q, spec, VREFNUM);
    qd_w32(q, spec + 2, dir_id(par));
    /* UTF-8 -> MacRoman is not needed for the ASCII names of game data */
    if (strlen(leafb) > 63) {
        char sh[64];
        short_name(leaf, sh, sizeof sh);
        snprintf(leafb, sizeof leafb, "%s", sh);
    }
    size_t n = strlen(leafb);
    *qd_ptr(q, spec + 6) = (uint8_t)n;
    for (size_t i = 0; i < n; i++)
        *qd_ptr(q, spec + 7 + i) = leafb[i] == ':' ? '/' : (uint8_t)leafb[i];
}

const char *qd_fsspec_path(qd_t *q, uint32_t spec, char *buf, size_t size)
{
    if (!spec || resolve_mac_path(qd_r32(q, spec + 2), qd_ptr(q, spec + 6), buf, size))
        return NULL;
    return buf;
}

/* FSMakeFSSpec(vRefNum, dirID, fileName, FSSpec *) */
static void f_FSMakeFSSpec(qd_t *q)
{
    char path[4096];
    uint32_t dir = A(1);
    if (!dir) dir = default_dir ? default_dir : 2;
    if (resolve_mac_path(dir, A(2) ? qd_ptr(q, A(2)) : NULL, path, sizeof path)) { RET(dirNFErr); return; }
    put_spec(q, A(3), path);
    struct stat st;
    int r = stat(path, &st) ? fnfErr : noErr;
    if (getenv("QRX_DARWIN_TRACE_FILES")) {
        const uint8_t *nm = A(2) ? qd_ptr(q, A(2)) : NULL;
        fprintf(stderr, "qrx-darwin: FSMakeFSSpec %u \"%.*s\" -> %s%s\n", A(1), nm ? nm[0] : 0, nm ? (const char *)nm + 1 : "", path, r ? " (missing)" : "");
    }
    RET(r);
}
static void f_FSpMakeFSRef(qd_t *q)
{
    char path[4096];
    if (!qd_fsspec_path(q, A(0), path, sizeof path)) { RET(paramErr); return; }
    RET(qd_fsref_from_path(q, A(1), path));
}

/* open files: refNum = index + 1 */
#define MAX_FILES 256
static int fds[MAX_FILES];
static int new_ref(int fd)
{
    for (int i = 0; i < MAX_FILES; i++)
        if (!fds[i]) { fds[i] = fd + 1; return i + 1; }
    close(fd);
    return 0;
}
static int ref_fd(int16_t r) { return r > 0 && r <= MAX_FILES && fds[r - 1] ? fds[r - 1] - 1 : -1; }

static int open_path(const char *path, int perm)
{
    int fl = perm == 1 ? O_RDONLY : perm == 2 ? O_WRONLY : O_RDWR;
    int fd = open(path, fl);
    if (fd < 0 && perm == 0)
        fd = open(path, O_RDONLY);
    return fd;
}
/* FSpOpenDF(spec, permission, short *refNum) */
static void f_FSpOpenDF(qd_t *q)
{
    char path[4096];
    if (!qd_fsspec_path(q, A(0), path, sizeof path)) { RET(dirNFErr); return; }
    int fd = open_path(path, (int8_t)A(1));
    if (fd < 0) { RET(oserr(errno)); return; }
    int r = new_ref(fd);
    if (!r) { RET(-42); return; }                    /* tmfoErr */
    qd_w16(q, A(2), (uint16_t)r);
    RET(noErr);
}
/* FSOpenFork(ref, forkNameLength, forkName, permissions, SInt16 *refNum) */
static void f_FSOpenFork(qd_t *q)
{
    const char *p = ref_path(q, A(0));
    if (!p) { RET(paramErr); return; }
    int fd = open_path(p, (int8_t)A(3));
    if (fd < 0) { RET(oserr(errno)); return; }
    qd_w16(q, A(4), (uint16_t)new_ref(fd));
    RET(noErr);
}
static void f_FSClose(qd_t *q)
{
    int16_t r = (int16_t)A(0);
    int fd = ref_fd(r);
    if (fd < 0) { RET(-51); return; }                /* rfNumErr */
    close(fd);
    fds[r - 1] = 0;
    RET(noErr);
}
/* FSRead(refNum, long *count, void *buffer) */
static void f_FSRead(qd_t *q)
{
    int fd = ref_fd((int16_t)A(0));
    if (fd < 0) { RET(-51); return; }
    uint32_t want = qd_r32(q, A(1));
    ssize_t n = read(fd, qd_ptr(q, A(2)), want);
    if (n < 0) { qd_w32(q, A(1), 0); RET(ioErr); return; }
    qd_w32(q, A(1), (uint32_t)n);
    RET((uint32_t)n < want ? -39 : noErr);           /* eofErr */
}
static void f_FSWrite(qd_t *q)
{
    int fd = ref_fd((int16_t)A(0));
    if (fd < 0) { RET(-51); return; }
    ssize_t n = write(fd, qd_ptr(q, A(2)), qd_r32(q, A(1)));
    qd_w32(q, A(1), n < 0 ? 0 : (uint32_t)n);
    RET(n < 0 ? ioErr : noErr);
}
/* FSReadFork(refNum, positionMode, positionOffset (64), requestCount, buffer, ByteCount *actual) */
static void f_FSReadFork(qd_t *q)
{
    int fd = ref_fd((int16_t)A(0));
    if (fd < 0) { RET(-51); return; }
    int mode = A(1) & 3;
    int64_t off = (int64_t)((uint64_t)A(2) << 32 | A(3));
    if (mode == 1) lseek(fd, off, SEEK_SET);
    else if (mode == 2) lseek(fd, off, SEEK_END);
    else if (mode == 3) lseek(fd, off, SEEK_CUR);
    ssize_t n = read(fd, qd_ptr(q, A(5)), A(4));
    if (A(6)) qd_w32(q, A(6), n < 0 ? 0 : (uint32_t)n);
    RET(n < 0 ? ioErr : (uint32_t)n < A(4) ? -39 : noErr);
}
static void f_FSCloseFork(qd_t *q) { f_FSClose(q); }
/* the fork calls around FSOpenFork: positions and sizes are SInt64 (two argument words) */
static int fork_seek(int fd, int mode, int64_t off)
{
    if (mode == 1) return lseek(fd, off, SEEK_SET) < 0 ? -1 : 0;
    if (mode == 2) return lseek(fd, off, SEEK_END) < 0 ? -1 : 0;
    if (mode == 3) return lseek(fd, off, SEEK_CUR) < 0 ? -1 : 0;
    return 0;
}
static void f_FSGetForkSize(qd_t *q)            /* (forkRefNum, SInt64 *size) */
{
    int fd = ref_fd((int16_t)A(0));
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) { RET(-51); return; }
    qd_w32(q, A(1), (uint32_t)((uint64_t)st.st_size >> 32)); qd_w32(q, A(1) + 4, (uint32_t)st.st_size);
    RET(noErr);
}
static void f_FSGetForkPosition(qd_t *q)        /* (forkRefNum, SInt64 *position) */
{
    int fd = ref_fd((int16_t)A(0));
    if (fd < 0) { RET(-51); return; }
    off_t o = lseek(fd, 0, SEEK_CUR);
    qd_w32(q, A(1), (uint32_t)((uint64_t)o >> 32)); qd_w32(q, A(1) + 4, (uint32_t)o);
    RET(noErr);
}
static void f_FSSetForkPosition(qd_t *q)        /* (forkRefNum, positionMode, SInt64 offset) */
{
    int fd = ref_fd((int16_t)A(0));
    if (fd < 0) { RET(-51); return; }
    RET(fork_seek(fd, A(1) & 3, (int64_t)((uint64_t)A(2) << 32 | A(3))) ? -40 : noErr);   /* posErr */
}
/* FSWriteFork(forkRefNum, positionMode, SInt64 offset, requestCount, buffer, *actualCount) */
static void f_FSWriteFork(qd_t *q)
{
    int fd = ref_fd((int16_t)A(0));
    if (fd < 0) { RET(-51); return; }
    fork_seek(fd, A(1) & 3, (int64_t)((uint64_t)A(2) << 32 | A(3)));
    ssize_t n = write(fd, qd_ptr(q, A(5)), A(4));
    if (A(6)) qd_w32(q, A(6), n < 0 ? 0 : (uint32_t)n);
    RET(n < 0 ? ioErr : noErr);
}
static void f_FSFlushFork(qd_t *q) { int fd = ref_fd((int16_t)A(0)); RET(fd < 0 ? -51 : (fsync(fd), noErr)); }
/* FSGetDataForkName / FSGetResourceForkName(HFSUniStr255 *): an empty name / "RESOURCE_FORK" */
static void fork_name(qd_t *q, const char *n)
{
    size_t l = strlen(n);
    qd_w16(q, A(0), (uint16_t)l);
    for (size_t i = 0; i < l; i++) qd_w16(q, A(0) + 2 + 2 * (uint32_t)i, (uint8_t)n[i]);
    RET(noErr);
}
static void f_FSGetDataForkName(qd_t *q) { fork_name(q, ""); }
static void f_FSGetResourceForkName(qd_t *q) { fork_name(q, "RESOURCE_FORK"); }
static void f_SetFPos(qd_t *q)
{
    int fd = ref_fd((int16_t)A(0));
    int mode = A(1) & 3;
    int32_t off = (int32_t)A(2);
    if (fd < 0) { RET(-51); return; }
    off_t r = mode == 1 ? lseek(fd, off, SEEK_SET) : mode == 2 ? lseek(fd, off, SEEK_END) : mode == 3 ? lseek(fd, off, SEEK_CUR) : 0;
    RET(r < 0 ? -40 : noErr);                        /* posErr */
}
static void f_GetFPos(qd_t *q)
{
    int fd = ref_fd((int16_t)A(0));
    if (fd < 0) { RET(-51); return; }
    qd_w32(q, A(1), (uint32_t)lseek(fd, 0, SEEK_CUR));
    RET(noErr);
}
static void f_GetEOF(qd_t *q)
{
    int fd = ref_fd((int16_t)A(0));
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) { RET(-51); return; }
    qd_w32(q, A(1), (uint32_t)st.st_size);
    RET(noErr);
}
static void f_SetEOF(qd_t *q)
{
    int fd = ref_fd((int16_t)A(0));
    if (fd < 0) { RET(-51); return; }
    RET(ftruncate(fd, A(1)) ? ioErr : noErr);
}
/* FSpCreate(spec, creator, fileType, scriptTag) */
static void f_FSpCreate(qd_t *q)
{
    char path[4096];
    if (!qd_fsspec_path(q, A(0), path, sizeof path)) { RET(dirNFErr); return; }
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0644);
    if (fd < 0) { RET(oserr(errno)); return; }
    close(fd);
    RET(noErr);
}
static void f_FSpDelete(qd_t *q)
{
    char path[4096];
    if (!qd_fsspec_path(q, A(0), path, sizeof path)) { RET(dirNFErr); return; }
    RET(remove(path) ? oserr(errno) : noErr);
}
static void f_FSpDirCreate(qd_t *q)
{
    char path[4096];
    if (!qd_fsspec_path(q, A(0), path, sizeof path)) { RET(dirNFErr); return; }
    if (mkdir(path, 0755)) { RET(oserr(errno)); return; }
    if (A(2)) qd_w32(q, A(2), dir_id(path));
    RET(noErr);
}
/* DirCreate(vRefNum, parentDirID, directoryName, long *createdDirID) */
static void f_DirCreate(qd_t *q)
{
    char path[4096];
    if (resolve_mac_path(A(1), qd_ptr(q, A(2)), path, sizeof path)) { RET(dirNFErr); return; }
    if (mkdir(path, 0755) && errno != EEXIST) { RET(oserr(errno)); return; }
    if (A(3)) qd_w32(q, A(3), dir_id(path));
    RET(errno == EEXIST ? dupFNErr : noErr);
}
static void f_FSpGetFInfo(qd_t *q)
{
    char path[4096];
    struct stat st;
    if (!qd_fsspec_path(q, A(0), path, sizeof path) || stat(path, &st)) { RET(fnfErr); return; }
    memset(qd_ptr(q, A(1)), 0, 16);
    RET(noErr);
}
/* FindFolder(vRefNum, folderType, createFolder, short *foundVRefNum, long *foundDirID) */
static void f_FindFolder(qd_t *q)
{
    char path[4096];
    int e = find_folder(q, (int16_t)A(0), A(1), (A(2) & 0xFF) != 0, path);
    if (!e) {
        if (A(3)) qd_w16(q, A(3), VREFNUM);
        if (A(4)) qd_w32(q, A(4), dir_id(path));
    }
    if (getenv("QRX_DARWIN_TRACE_FILES"))
        fprintf(stderr, "qrx-darwin: FindFolder '%.4s' -> %s (%d, dir %u)\n", (char *)&(uint32_t){ __builtin_bswap32(A(1)) },
                e ? "-" : path, e, e ? 0 : dir_id(path));
    RET(e);
}
/* alias records (version 2): the target's name at 50, its parent's name (tag 0) and its full Mac path
 * (tag 2) in the tagged data from 150. The target is looked for next to fromFile, then by its path's
 * last components from fromFile's directory upwards, then by the full path under the host root. */
static int resolve_alias(qd_t *q, const char *from_dir, uint32_t alias, char *out, size_t size)
{
    uint32_t h = alias ? qd_r32(q, alias) : 0;
    if (!h) return paramErr;
    const uint8_t *r = qd_ptr(q, h);
    uint16_t rs = (uint16_t)(r[4] << 8 | r[5]), ver = (uint16_t)(r[6] << 8 | r[7]);
    if (ver != 2 || rs < 150) return paramErr;
    char leaf[256], path[1024] = "";
    mac_name(r + 51, r[50] > 63 ? 63 : r[50], leaf, sizeof leaf);
    for (uint32_t o = 150; o + 4 <= rs;) {
        int16_t tag = (int16_t)(r[o] << 8 | r[o + 1]);
        uint16_t len = (uint16_t)(r[o + 2] << 8 | r[o + 3]);
        if (tag == -1) break;
        if (tag == 2) mac_name(r + o + 4, len, path, sizeof path);
        if (tag == 18 && len < size) {   /* the POSIX path, as written by FSNewAlias */
            struct stat ps;
            memcpy(out, r + o + 4, len);
            out[len] = 0;
            if (!stat(out, &ps)) return noErr;
        }
        o += 4 + ((len + 1) & ~1u);
    }
    struct stat st;
    char dir[4096];
    snprintf(dir, sizeof dir, "%s", from_dir ? from_dir : "/");
    for (;;) {
        snprintf(out, size, "%s/%s", dir, leaf);
        qd_fold_case(out);
        if (!stat(out, &st)) return noErr;
        /* "Vol:a:b:file" -> try "b/file", "a/b/file" below dir */
        for (char *c = strchr(path, ':'); c; c = strchr(c + 1, ':')) {
            snprintf(out, size, "%s/%s", dir, c + 1);
            for (char *k = out + strlen(dir) + 1; *k; k++) if (*k == ':') *k = '/';
            qd_fold_case(out);
            if (!stat(out, &st)) return noErr;
        }
        char *sl = strrchr(dir, '/');
        if (!sl || sl == dir) break;
        *sl = 0;
    }
    return fnfErr;
}
/* a version 2 alias record for a host path: the leaf name at 50, then tag 2 (the Mac path "Volume:a:b")
 * and tag 18 (the POSIX path), as the Alias Manager writes them */
static uint32_t alias_new(qd_t *q, const char *path)
{
    const char *leaf = strrchr(path, '/');
    leaf = leaf && leaf[1] ? leaf + 1 : path;
    size_t pl = strlen(path), ll = strlen(leaf);
    if (pl > 1000) pl = 1000;
    if (ll > 63) ll = 63;
    char mac[1100];
    snprintf(mac, sizeof mac, "QRX%.*s", (int)pl, path);
    for (char *c = mac + 3; *c; c++) if (*c == '/') *c = ':';
    size_t ml = strlen(mac);
    uint32_t size = 150 + 4 + (uint32_t)((ml + 1) & ~1u) + 4 + (uint32_t)((pl + 1) & ~1u) + 4;
    uint32_t h = qd_new_handle(q, size);
    if (!h) return 0;
    uint8_t *r = qd_ptr(q, qd_r32(q, h));
    memset(r, 0, size);
    struct stat st;
    int dir = !stat(path, &st) && S_ISDIR(st.st_mode);
    r[4] = (uint8_t)(size >> 8); r[5] = (uint8_t)size; r[7] = 2; r[9] = (uint8_t)dir;
    r[10] = 3; memcpy(r + 11, "QRX", 3);
    r[50] = (uint8_t)ll; memcpy(r + 51, leaf, ll);
    uint32_t o = 150;
    r[o] = 0; r[o + 1] = 2; r[o + 2] = (uint8_t)(ml >> 8); r[o + 3] = (uint8_t)ml; memcpy(r + o + 4, mac, ml); o += 4 + (uint32_t)((ml + 1) & ~1u);
    r[o] = 0; r[o + 1] = 18; r[o + 2] = (uint8_t)(pl >> 8); r[o + 3] = (uint8_t)pl; memcpy(r + o + 4, path, pl); o += 4 + (uint32_t)((pl + 1) & ~1u);
    r[o] = 0xFF; r[o + 1] = 0xFF;
    return h;
}
/* FSNewAlias(const FSRef *fromFile, const FSRef *target, AliasHandle *) and FSNewAliasMinimal(target, AliasHandle *) */
static void alias_out(qd_t *q, uint32_t target, uint32_t out)
{
    const char *p = target ? ref_path(q, target) : NULL;
    if (getenv("QRX_DARWIN_TRACE_FILES")) fprintf(stderr, "qrx-darwin: FSNewAlias %s\n", p ? p : "(null)");
    if (!p || !out) { if (out) qd_w32(q, out, 0); RET(paramErr); return; }
    uint32_t h = alias_new(q, p);
    qd_w32(q, out, h);
    RET(h ? noErr : memFullErr);
}
static void f_FSNewAlias(qd_t *q) { alias_out(q, A(1), A(2)); }
static void f_FSNewAliasMinimal(qd_t *q) { alias_out(q, A(0), A(1)); }
/* FSNewAliasFromPath(const char *fromFilePath, const char *targetPath, OptionBits, AliasHandle *, Boolean *isDirectory) */
static void f_FSNewAliasFromPath(qd_t *q)
{
    char b[4096];
    const char *p = A(1) ? qd_host_path(q, qd_str(q, A(1)), b, sizeof b) : NULL;
    struct stat st;
    if (!p || stat(p, &st)) { if (A(3)) qd_w32(q, A(3), 0); RET(fnfErr); return; }
    if (A(3)) qd_w32(q, A(3), alias_new(q, p));
    if (A(4)) *qd_ptr(q, A(4)) = S_ISDIR(st.st_mode);
    RET(noErr);
}
/* FSUpdateAlias(fromFile, target, AliasHandle, Boolean *wasChanged): rewrite the record in place */
static void f_FSUpdateAlias(qd_t *q)
{
    const char *p = A(1) ? ref_path(q, A(1)) : NULL;
    uint32_t h = A(2);
    if (!p || !h) { RET(paramErr); return; }
    uint32_t n = alias_new(q, p);
    if (!n) { RET(memFullErr); return; }
    uint32_t old = qd_r32(q, h);
    qd_w32(q, h, qd_r32(q, n));   /* take over the new block; the old one is left to the allocator */
    qd_w32(q, n, old);
    if (A(3)) *qd_ptr(q, A(3)) = 1;
    RET(noErr);
}
static void f_GetAliasSize(qd_t *q)
{
    uint32_t h = A(0), p = h ? qd_r32(q, h) : 0;
    RET(p ? (uint32_t)(qd_ptr(q, p)[4] << 8 | qd_ptr(q, p)[5]) : 0);
}

/* ResolveAlias(const FSSpec *fromFile, AliasHandle, FSSpec *target, Boolean *wasChanged) */
static void f_ResolveAlias(qd_t *q)
{
    char from[4096], *dir = NULL, path[4096];
    if (A(0) && qd_fsspec_path(q, A(0), from, sizeof from)) {
        char *sl = strrchr(from, '/');
        if (sl && sl != from) *sl = 0;
        dir = from;
    }
    int r = resolve_alias(q, dir, A(1), path, sizeof path);
    if (getenv("QRX_DARWIN_TRACE_FILES")) fprintf(stderr, "qrx-darwin: ResolveAlias -> %s\n", r ? "(not found)" : path);
    if (!r) put_spec(q, A(2), path);
    if (A(3)) *qd_ptr(q, A(3)) = 0;
    RET(r);
}
/* FSResolveAlias(const FSRef *fromFile, AliasHandle, FSRef *target, Boolean *wasChanged) */
static void f_FSResolveAlias(qd_t *q)
{
    char from[4096], *dir = NULL, path[4096];
    const char *fp = A(0) ? ref_path(q, A(0)) : NULL;
    if (fp) {
        snprintf(from, sizeof from, "%s", fp);
        struct stat st;
        if (!stat(from, &st) && !S_ISDIR(st.st_mode)) { char *sl = strrchr(from, '/'); if (sl && sl != from) *sl = 0; }
        dir = from;
    }
    int r = resolve_alias(q, dir, A(1), path, sizeof path);
    if (!r) make_ref(q, A(2), path);
    if (A(3)) *qd_ptr(q, A(3)) = 0;
    RET(r);
}

/* ======== classic parameter-block calls (CFM programs): run at once; the Async forms then call
 * ioCompletion(pb) like an interrupt-time completion would ======== */
#define MAC_EPOCH 2082844800u            /* 1904 -> 1970 */
static void pb_done(qd_t *q, uint32_t pb, int16_t err, int async)
{
    qd_w16(q, pb + 16, (uint16_t)err);
    RET(err);
    uint32_t done = async ? qd_r32(q, pb + 12) : 0;
    if (done) {
        uint32_t a[1] = { pb };
        qd_call(q, done, 1, a);
        RET(err);
    }
}
static off_t seek_mode(int fd, int mode, int64_t off)
{
    switch (mode & 3) {
    case 1: return lseek(fd, off, SEEK_SET);
    case 2: return lseek(fd, off, SEEK_END);
    case 3: return lseek(fd, off, SEEK_CUR);
    default: return lseek(fd, 0, SEEK_CUR);
    }
}
/* IOParam: ioRefNum 24, ioBuffer 32, ioReqCount 36, ioActCount 40, ioPosMode 44, ioPosOffset 46 */
static void pb_rw(qd_t *q, int write_, int async)
{
    uint32_t pb = A(0);
    int fd = ref_fd((int16_t)qd_r16(q, pb + 24));
    if (fd < 0) { pb_done(q, pb, -51, async); return; }
    seek_mode(fd, qd_r16(q, pb + 44), (int32_t)qd_r32(q, pb + 46));
    uint32_t want = qd_r32(q, pb + 36);
    ssize_t n = write_ ? write(fd, qd_ptr(q, qd_r32(q, pb + 32)), want) : read(fd, qd_ptr(q, qd_r32(q, pb + 32)), want);
    qd_w32(q, pb + 40, n < 0 ? 0 : (uint32_t)n);
    qd_w32(q, pb + 46, (uint32_t)lseek(fd, 0, SEEK_CUR));
    pb_done(q, pb, n < 0 ? ioErr : (!write_ && (uint32_t)n < want) ? -39 : noErr, async);
}
static void f_PBReadSync(qd_t *q) { pb_rw(q, 0, 0); }
static void f_PBReadAsync(qd_t *q) { pb_rw(q, 0, 1); }
static void f_PBWriteSync(qd_t *q) { pb_rw(q, 1, 0); }
static void f_PBWriteAsync(qd_t *q) { pb_rw(q, 1, 1); }
static void f_PBCloseSync(qd_t *q)
{
    uint32_t pb = A(0);
    int16_t r = (int16_t)qd_r16(q, pb + 24);
    int fd = ref_fd(r);
    if (fd < 0) { pb_done(q, pb, -51, 0); return; }
    close(fd);
    fds[r - 1] = 0;
    pb_done(q, pb, noErr, 0);
}
static void pb_geteof(qd_t *q, int async)
{
    uint32_t pb = A(0);
    struct stat st;
    int fd = ref_fd((int16_t)qd_r16(q, pb + 24));
    if (fd < 0 || fstat(fd, &st)) { pb_done(q, pb, -51, async); return; }
    qd_w32(q, pb + 28, (uint32_t)st.st_size);
    pb_done(q, pb, noErr, async);
}
static void f_PBGetEOFSync(qd_t *q) { pb_geteof(q, 0); }
static void f_PBGetEOFAsync(qd_t *q) { pb_geteof(q, 1); }
static void pb_seteof(qd_t *q, int async)
{
    uint32_t pb = A(0);
    int fd = ref_fd((int16_t)qd_r16(q, pb + 24));
    if (fd < 0) { pb_done(q, pb, -51, async); return; }
    pb_done(q, pb, ftruncate(fd, qd_r32(q, pb + 28)) ? ioErr : noErr, async);
}
static void f_PBSetEOFSync(qd_t *q) { pb_seteof(q, 0); }
static void f_PBSetEOFAsync(qd_t *q) { pb_seteof(q, 1); }
static void pb_setfpos(qd_t *q, int async)
{
    uint32_t pb = A(0);
    int fd = ref_fd((int16_t)qd_r16(q, pb + 24));
    if (fd < 0) { pb_done(q, pb, -51, async); return; }
    off_t r = seek_mode(fd, qd_r16(q, pb + 44), (int32_t)qd_r32(q, pb + 46));
    if (r >= 0) qd_w32(q, pb + 46, (uint32_t)r);
    pb_done(q, pb, r < 0 ? -40 : noErr, async);
}
static void f_PBSetFPosSync(qd_t *q) { pb_setfpos(q, 0); }
static void f_PBSetFPosAsync(qd_t *q) { pb_setfpos(q, 1); }

/* the object a HFileParam/CInfoPBRec names: ioNamePtr 18, ioVRefNum 22, ioDirID 48 */
static int pb_path(qd_t *q, uint32_t pb, char *out, size_t size)
{
    uint32_t name = qd_r32(q, pb + 18);
    return resolve_mac_path(qd_r32(q, pb + 48), name ? qd_ptr(q, name) : NULL, out, size);
}
/* HOpenDF(vRefNum, dirID, name, permission, short *refNum) */
static void f_HOpenDF(qd_t *q)
{
    char path[4096];
    if (resolve_mac_path(A(1), qd_ptr(q, A(2)), path, sizeof path)) { RET(dirNFErr); return; }
    int fd = open_path(path, (int8_t)A(3));
    if (fd < 0) { RET(oserr(errno)); return; }
    int r = new_ref(fd);
    if (!r) { RET(-42); return; }
    qd_w16(q, A(4), (uint16_t)r);
    RET(noErr);
}
static void f_PBHOpenDFSync(qd_t *q)
{
    uint32_t pb = A(0);
    char path[4096];
    if (pb_path(q, pb, path, sizeof path)) { pb_done(q, pb, dirNFErr, 0); return; }
    int fd = open_path(path, (int8_t)*qd_ptr(q, pb + 27));
    if (fd < 0) { pb_done(q, pb, oserr(errno), 0); return; }
    int r = new_ref(fd);
    qd_w16(q, pb + 24, (uint16_t)r);
    pb_done(q, pb, r ? noErr : -42, 0);
}
static void f_PBHCreateSync(qd_t *q)
{
    uint32_t pb = A(0);
    char path[4096];
    if (pb_path(q, pb, path, sizeof path)) { pb_done(q, pb, dirNFErr, 0); return; }
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0644);
    if (fd >= 0) close(fd);
    pb_done(q, pb, fd < 0 ? oserr(errno) : noErr, 0);
}
static void f_PBHDeleteSync(qd_t *q)
{
    uint32_t pb = A(0);
    char path[4096];
    if (pb_path(q, pb, path, sizeof path)) { pb_done(q, pb, dirNFErr, 0); return; }
    pb_done(q, pb, remove(path) ? oserr(errno) : noErr, 0);
}
static void f_PBDirCreateSync(qd_t *q)
{
    uint32_t pb = A(0);
    char path[4096];
    if (pb_path(q, pb, path, sizeof path)) { pb_done(q, pb, dirNFErr, 0); return; }
    int e = mkdir(path, 0755) ? (errno == EEXIST ? dupFNErr : oserr(errno)) : noErr;
    if (!e) qd_w32(q, pb + 48, dir_id(path));
    pb_done(q, pb, (int16_t)e, 0);
}

static int ci_cmp(const struct dirent **a, const struct dirent **b) { return strcasecmp((*a)->d_name, (*b)->d_name); }
static int visible(const struct dirent *d)
{
    return d->d_name[0] != '.' && !strstr(d->d_name, ":rsrc");
}
/* the index-th entry (1-based, Finder order) of a directory */
static int dir_entry(const char *dir, int index, char *out, size_t size)
{
    struct dirent **list;
    int n = scandir(dir, &list, visible, ci_cmp), r = -1;
    if (n < 0) return -1;
    if (index >= 1 && index <= n) { snprintf(out, size, "%s/%s", dir, list[index - 1]->d_name); r = 0; }
    for (int i = 0; i < n; i++) free(list[i]);
    free(list);
    return r;
}
static int dir_count(const char *dir)
{
    struct dirent **list;
    int n = scandir(dir, &list, visible, NULL);
    for (int i = 0; i < n; i++) free(list[i]);
    if (n >= 0) free(list);
    return n < 0 ? 0 : n;
}
static void put_pname(qd_t *q, uint32_t dst, const char *path)
{
    if (!dst) return;
    const char *leaf = strrchr(path, '/');
    leaf = leaf && leaf[1] ? leaf + 1 : path;
    if (!strcmp(path, "/")) leaf = VOLUME_NAME;
    char sh[64];
    if (strlen(leaf) > 63) { short_name(leaf, sh, sizeof sh); leaf = sh; }
    size_t n = strlen(leaf);
    *qd_ptr(q, dst) = (uint8_t)n;
    for (size_t i = 0; i < n; i++) *qd_ptr(q, dst + 1 + i) = leaf[i] == ':' ? '/' : (uint8_t)leaf[i];
}
static uint32_t rsrc_size(const char *path)
{
    char r[4200];
    struct stat st;
    snprintf(r, sizeof r, "%s:rsrc", path);
    if (!stat(r, &st)) return (uint32_t)st.st_size;
    snprintf(r, sizeof r, "%s/..namedfork/rsrc", path);
    if (!stat(r, &st)) return (uint32_t)st.st_size;
    return 0;
}
/* CInfoPBRec (also HFileParam for PBHGetFInfo): ioFDirIndex 28: >0 the n-th entry of ioDirID,
 * 0 the named object, <0 the directory ioDirID itself */
static void pb_catinfo(qd_t *q, uint32_t pb, int hfile)
{
    char path[4096];
    int16_t index = (int16_t)qd_r16(q, pb + 28);
    uint32_t dirid = qd_r32(q, pb + 48), name = qd_r32(q, pb + 18);
    if (index > 0) {
        const char *d = dir_path(dirid ? dirid : (default_dir ? default_dir : 2));
        int bad = !d || dir_entry(d, index, path, sizeof path);
        if (getenv("QRX_DARWIN_TRACE_FILES"))
            fprintf(stderr, "qrx-darwin: catinfo dir %u (%s) #%d -> %s\n", dirid, d ? d : "?", index, bad ? "none" : path);
        if (bad) { pb_done(q, pb, fnfErr, 0); return; }
        put_pname(q, name, path);
    } else if (index < 0 && !hfile) {
        const char *d = dir_path(dirid ? dirid : (default_dir ? default_dir : 2));
        if (!d) { pb_done(q, pb, dirNFErr, 0); return; }
        snprintf(path, sizeof path, "%s", d);
        put_pname(q, name, path);
    } else if (pb_path(q, pb, path, sizeof path)) {
        pb_done(q, pb, dirNFErr, 0);
        return;
    }
    struct stat st;
    if (stat(path, &st)) { pb_done(q, pb, fnfErr, 0); return; }
    char par[4096];
    snprintf(par, sizeof par, "%s", path);
    char *sl = strrchr(par, '/');
    if (sl && sl != par) *sl = 0; else snprintf(par, sizeof par, "/");
    uint32_t parid = !strcmp(path, "/") ? 1 : dir_id(par), id = dir_id(path);
    uint32_t mdate = (uint32_t)st.st_mtime + MAC_EPOCH;
    memset(qd_ptr(q, pb + 30), 0, hfile ? 50 : 78);
    qd_w16(q, pb + 22, VREFNUM);
    if (S_ISDIR(st.st_mode)) {
        *qd_ptr(q, pb + 30) = 0x10;                       /* ioFlAttrib: directory */
        qd_w32(q, pb + 48, id);                           /* ioDrDirID */
        qd_w16(q, pb + 52, (uint16_t)dir_count(path));   /* ioDrNmFls */
        qd_w32(q, pb + 72, mdate);
        qd_w32(q, pb + 76, mdate);
        if (!hfile) qd_w32(q, pb + 100, parid);           /* ioDrParID */
    } else {
        if (!hfile) qd_w32(q, pb + 48, id);               /* ioDirID: the file number */
        qd_w32(q, pb + 54, (uint32_t)st.st_size);         /* ioFlLgLen */
        qd_w32(q, pb + 58, (uint32_t)st.st_size);
        uint32_t rs = rsrc_size(path);
        qd_w32(q, pb + 64, rs);
        qd_w32(q, pb + 68, rs);
        qd_w32(q, pb + 72, mdate);
        qd_w32(q, pb + 76, mdate);
        if (!hfile) qd_w32(q, pb + 100, parid);           /* ioFlParID */
    }
    pb_done(q, pb, noErr, 0);
}
static void f_PBGetCatInfoSync(qd_t *q) { pb_catinfo(q, A(0), 0); }
static void f_PBHGetFInfoSync(qd_t *q) { pb_catinfo(q, A(0), 1); }
static void f_PBSetCatInfoSync(qd_t *q) { pb_done(q, A(0), noErr, 0); }
/* volume info: one large volume */
static void f_PBHGetVInfoSync(qd_t *q)
{
    uint32_t pb = A(0);
    if ((int16_t)qd_r16(q, pb + 28) > 1) { pb_done(q, pb, nsvErr, 0); return; }   /* ioVolIndex: one volume */
    put_pname(q, qd_r32(q, pb + 18), VOLUME_NAME);
    uint16_t index = qd_r16(q, pb + 28);
    memset(qd_ptr(q, pb + 24), 0, 98);
    qd_w16(q, pb + 28, index);             /* ioVolIndex is an input */
    qd_w16(q, pb + 22, VREFNUM);
    qd_w32(q, pb + 30, MAC_EPOCH);
    qd_w16(q, pb + 46, 65535);             /* ioVNmAlBlks */
    qd_w32(q, pb + 48, 65536);             /* ioVAlBlkSiz */
    qd_w16(q, pb + 62, 60000);             /* ioVFrBlk */
    qd_w16(q, pb + 64, 0x482B);            /* ioVSigWord: H+ */
    qd_w16(q, pb + 68, VREFNUM);
    pb_done(q, pb, noErr, 0);
}
static void f_PBXGetVolInfoSync(qd_t *q)
{
    uint32_t pb = A(0);
    f_PBHGetVInfoSync(q);
    if (qd_r16(q, pb + 16)) return;        /* no such volume */
    uint64_t total = 64ull << 30, fre = 32ull << 30;
    qd_w32(q, pb + 122, (uint32_t)(total >> 32)); qd_w32(q, pb + 126, (uint32_t)total);
    qd_w32(q, pb + 130, (uint32_t)(fre >> 32)); qd_w32(q, pb + 134, (uint32_t)fre);
    RET(noErr);
}
/* FSForkIOParam: ioResult 16, forkRefNum 26, ref 30, buffer 34, requestCount 38, actualCount 42,
 * positionMode 46, positionOffset 48 (64 bits) */
static void pb_fork_rw(qd_t *q, int write_, int async)
{
    uint32_t pb = A(0);
    int fd = ref_fd((int16_t)qd_r16(q, pb + 26));
    if (fd < 0) { pb_done(q, pb, -51, async); return; }
    int64_t off = (int64_t)((uint64_t)qd_r32(q, pb + 48) << 32 | qd_r32(q, pb + 52));
    seek_mode(fd, qd_r16(q, pb + 46), off);
    uint32_t want = qd_r32(q, pb + 38), buf = qd_r32(q, pb + 34);
    ssize_t n = write_ ? write(fd, qd_ptr(q, buf), want) : read(fd, qd_ptr(q, buf), want);
    qd_w32(q, pb + 42, n < 0 ? 0 : (uint32_t)n);
    uint64_t pos = (uint64_t)lseek(fd, 0, SEEK_CUR);
    qd_w32(q, pb + 48, (uint32_t)(pos >> 32));
    qd_w32(q, pb + 52, (uint32_t)pos);
    pb_done(q, pb, n < 0 ? ioErr : (!write_ && (uint32_t)n < want) ? -39 : noErr, async);
}
static void f_PBReadForkSync(qd_t *q) { pb_fork_rw(q, 0, 0); }
static void f_PBReadForkAsync(qd_t *q) { pb_fork_rw(q, 0, 1); }
static void f_PBWriteForkSync(qd_t *q) { pb_fork_rw(q, 1, 0); }
static void f_PBWriteForkAsync(qd_t *q) { pb_fork_rw(q, 1, 1); }
static void pb_fork_size(qd_t *q, int set, int async)
{
    uint32_t pb = A(0);
    int fd = ref_fd((int16_t)qd_r16(q, pb + 26));
    struct stat st;
    if (fd < 0 || fstat(fd, &st)) { pb_done(q, pb, -51, async); return; }
    if (set) {
        int64_t off = (int64_t)((uint64_t)qd_r32(q, pb + 48) << 32 | qd_r32(q, pb + 52));
        int mode = qd_r16(q, pb + 46) & 3;
        int64_t sz = mode == 2 ? st.st_size + off : mode == 3 ? lseek(fd, 0, SEEK_CUR) + off : off;
        pb_done(q, pb, ftruncate(fd, sz) ? ioErr : noErr, async);
        return;
    }
    qd_w32(q, pb + 48, (uint32_t)((uint64_t)st.st_size >> 32));
    qd_w32(q, pb + 52, (uint32_t)st.st_size);
    pb_done(q, pb, noErr, async);
}
static void f_PBGetForkSizeSync(qd_t *q) { pb_fork_size(q, 0, 0); }
static void f_PBGetForkSizeAsync(qd_t *q) { pb_fork_size(q, 0, 1); }
static void f_PBSetForkSizeSync(qd_t *q) { pb_fork_size(q, 1, 0); }
static void f_PBSetForkSizeAsync(qd_t *q) { pb_fork_size(q, 1, 1); }
static void pb_fork_pos(qd_t *q, int async)
{
    uint32_t pb = A(0);
    int fd = ref_fd((int16_t)qd_r16(q, pb + 26));
    if (fd < 0) { pb_done(q, pb, -51, async); return; }
    int64_t off = (int64_t)((uint64_t)qd_r32(q, pb + 48) << 32 | qd_r32(q, pb + 52));
    pb_done(q, pb, seek_mode(fd, qd_r16(q, pb + 46), off) < 0 ? -40 : noErr, async);
}
static void f_PBSetForkPositionSync(qd_t *q) { pb_fork_pos(q, 0); }
static void f_PBSetForkPositionAsync(qd_t *q) { pb_fork_pos(q, 1); }
/* FSSetForkSize(forkRefNum, positionMode, positionOffset (64 bits)) */
static void f_FSSetForkSize(qd_t *q)
{
    int fd = ref_fd((int16_t)A(0));
    if (fd < 0) { RET(-51); return; }
    int64_t off = (int64_t)((uint64_t)A(2) << 32 | A(3));
    struct stat st;
    fstat(fd, &st);
    int mode = A(1) & 3;
    int64_t sz = mode == 2 ? st.st_size + off : mode == 3 ? lseek(fd, 0, SEEK_CUR) + off : off;
    RET(ftruncate(fd, sz) ? ioErr : noErr);
}
/* FSRefParam: ioNamePtr 18, ioVRefNum 22, ioDirID 48, newRef 60 */
static void f_PBMakeFSRefSync(qd_t *q)
{
    uint32_t pb = A(0);
    char path[4096];
    if (pb_path(q, pb, path, sizeof path)) { pb_done(q, pb, dirNFErr, 0); return; }
    pb_done(q, pb, (int16_t)qd_fsref_from_path(q, qd_r32(q, pb + 60), path), 0);
}
/* ResolveAliasFile(FSSpec *, resolveChains, Boolean *targetIsFolder, Boolean *wasAliased) */
static void f_ResolveAliasFile(qd_t *q)
{
    char path[4096];
    struct stat st;
    if (!qd_fsspec_path(q, A(0), path, sizeof path) || stat(path, &st)) { RET(fnfErr); return; }
    if (A(2)) *qd_ptr(q, A(2)) = S_ISDIR(st.st_mode);
    if (A(3)) *qd_ptr(q, A(3)) = 0;
    RET(noErr);
}
/* FSResolveAliasFileWithMountFlags(FSRef *, resolveChains, Boolean *isFolder, Boolean *wasAliased, flags) */
static void f_FSResolveAliasFileWithMountFlags(qd_t *q)
{
    const char *p = ref_path(q, A(0));
    struct stat st;
    if (!p || stat(p, &st)) { RET(fnfErr); return; }
    if (A(2)) *qd_ptr(q, A(2)) = S_ISDIR(st.st_mode);
    if (A(3)) *qd_ptr(q, A(3)) = 0;
    RET(noErr);
}
/* FSpCreateResFile(spec, creator, type, script): the data file, resource writing is not kept */
static void f_FSpCreateResFile(qd_t *q)
{
    char path[4096];
    if (!qd_fsspec_path(q, A(0), path, sizeof path)) return;
    int fd = open(path, O_CREAT | O_WRONLY, 0644);
    if (fd >= 0) close(fd);
}

/* ======== Resource Manager ======== */
/* the resource fork of a host file: name:rsrc (as 7-Zip extracts it), AppleDouble ._name, or
 * name/..namedfork/rsrc */
static uint8_t *read_all(const char *path, uint32_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = n > 0 ? malloc(n) : NULL;
    if (b && fread(b, 1, n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    *len = b ? (uint32_t)n : 0;
    return b;
}
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }

static uint8_t *resource_fork(const char *path, uint32_t *len)
{
    char b[4200];
    snprintf(b, sizeof b, "%s:rsrc", path);
    uint8_t *f = read_all(b, len);
    if (f) return f;
    snprintf(b, sizeof b, "%s/..namedfork/rsrc", path);
    if ((f = read_all(b, len)) && *len) return f;
    free(f);
    const char *sl = strrchr(path, '/');
    snprintf(b, sizeof b, "%.*s._%s", sl ? (int)(sl - path + 1) : 0, path, sl ? sl + 1 : path);
    f = read_all(b, len);
    if (f && *len > 26 && be32(f) == 0x00051607) {
        uint16_t n = be16(f + 24);
        for (int i = 0; i < n && 26 + 12 * (i + 1) <= (int)*len; i++) {
            const uint8_t *e = f + 26 + 12 * i;
            if (be32(e) == 2 && be32(e + 4) + be32(e + 8) <= *len) {
                uint32_t off = be32(e + 4), l = be32(e + 8);
                memmove(f, f + off, l);
                *len = l;
                return f;
            }
        }
    }
    free(f);
    return NULL;
}

typedef struct { uint32_t type; int16_t id; int16_t name; uint32_t data; uint32_t handle; uint8_t attrs; } res_t;
typedef struct { int open; uint8_t *fork; uint32_t len; res_t *res; int nres; uint32_t names; } rfile_t;
#define MAX_RFILES 64
static rfile_t rfiles[MAX_RFILES];
static char rpaths[MAX_RFILES][1024];  /* the file each resource map came from (FSGetForkCBInfo) */
static int cur_res = -1;          /* index of the current resource file */
static int16_t res_error;

static int parse_fork(rfile_t *f)
{
    if (f->len < 16) return -1;
    uint32_t doff = be32(f->fork), moff = be32(f->fork + 4);
    if (moff + 30 > f->len || doff > f->len) return -1;
    const uint8_t *m = f->fork + moff;
    uint32_t tl = moff + be16(m + 24), nl = moff + be16(m + 26);
    if (tl + 2 > f->len) return -1;
    int ntypes = (int16_t)be16(f->fork + tl) + 1;
    f->names = nl;
    for (int t = 0; t < ntypes; t++) {
        const uint8_t *te = f->fork + tl + 2 + 8 * t;
        if (tl + 2 + 8 * (t + 1) > f->len) return -1;
        uint32_t type = be32(te);
        int n = be16(te + 4) + 1;
        uint32_t rl = tl + be16(te + 6);
        f->res = realloc(f->res, (f->nres + n) * sizeof *f->res);
        for (int i = 0; i < n && rl + 12 * (i + 1) <= f->len; i++) {
            const uint8_t *re = f->fork + rl + 12 * i;
            res_t *r = &f->res[f->nres++];
            r->type = type;
            r->id = (int16_t)be16(re);
            r->name = (int16_t)be16(re + 2);
            r->attrs = re[4];
            r->data = doff + (be32(re + 4) & 0xFFFFFF);
            r->handle = 0;
        }
    }
    return 0;
}

static int open_res_file(const char *path)
{
    uint32_t len;
    uint8_t *fork = resource_fork(path, &len);
    if (!fork) return -1;
    for (int i = 0; i < MAX_RFILES; i++)
        if (!rfiles[i].open) {
            rfile_t *f = &rfiles[i];
            memset(f, 0, sizeof *f);
            f->fork = fork;
            f->len = len;
            f->open = 1;
            if (parse_fork(f)) { free(fork); f->open = 0; return -1; }
            snprintf(rpaths[i], sizeof rpaths[i], "%s", path);
            return i;
        }
    free(fork);
    return -1;
}
/* the application's own resource fork is open (and current) when it starts, as on the Mac */
int qd_open_app_resources(const char *path)
{
    int i = open_res_file(path);
    if (i >= 0) cur_res = i;
    return i >= 0 ? 1000 + i : -1;
}
/* a bundled Mach-O application's Contents/Resources/<executable>.rsrc (resources in the data fork)
 * is its resource file, open and current at launch as Carbon does */
int qd_open_app_rsrc_file(const char *path)
{
    uint32_t len;
    uint8_t *d = read_all(path, &len);
    if (!d) return -1;
    for (int k = 0; k < MAX_RFILES; k++)
        if (!rfiles[k].open) {
            rfiles[k] = (rfile_t){ 1, d, len, NULL, 0, 0 };
            if (parse_fork(&rfiles[k])) { rfiles[k].open = 0; break; }
            snprintf(rpaths[k], sizeof rpaths[k], "%s", path);
            cur_res = k;
            return 1000 + k;
        }
    free(d);
    return -1;
}
/* FSpOpenResFile(spec, permission) -> refNum (1000 + index) or -1 */
static void f_FSpOpenResFile(qd_t *q)
{
    char path[4096];
    int i = qd_fsspec_path(q, A(0), path, sizeof path) ? open_res_file(path) : -1;
    if (i < 0) { res_error = fnfErr; RET((uint32_t)-1); return; }
    cur_res = i;
    res_error = noErr;
    RET(1000 + i);
}
/* FSOpenResourceFile(ref, forkNameLength, forkName, permissions, ResFileRefNum *) */
static void f_FSOpenResourceFile(qd_t *q)
{
    const char *p = ref_path(q, A(0));
    int i = -1;
    if (p) {
        if (A(1)) {          /* the data fork (empty fork name means the data fork in practice: .rsrc files) */
            uint32_t len;
            uint8_t *d = read_all(p, &len);
            for (int k = 0; d && k < MAX_RFILES; k++)
                if (!rfiles[k].open) {
                    rfiles[k] = (rfile_t){ 1, d, len, NULL, 0, 0 };
                    if (parse_fork(&rfiles[k])) { rfiles[k].open = 0; free(d); }
                    else { i = k; snprintf(rpaths[k], sizeof rpaths[k], "%s", p); }
                    break;
                }
        } else {
            i = open_res_file(p);
        }
    }
    if (i < 0) { RET(fnfErr); return; }
    cur_res = i;
    qd_w16(q, A(4), (uint16_t)(1000 + i));
    RET(noErr);
}
static void f_FSOpenResFile(qd_t *q)
{
    const char *p = ref_path(q, A(0));
    int i = p ? open_res_file(p) : -1;
    if (i < 0) { res_error = fnfErr; RET((uint32_t)-1); return; }
    cur_res = i;
    RET(1000 + i);
}
static void f_CloseResFile(qd_t *q)
{
    int i = (int16_t)A(0) - 1000;
    if (i < 0 || i >= MAX_RFILES || !rfiles[i].open) return;
    rfiles[i].open = 0;
    free(rfiles[i].fork);
    free(rfiles[i].res);
    if (cur_res == i) {
        cur_res = -1;
        for (int k = MAX_RFILES - 1; k >= 0; k--) if (rfiles[k].open) { cur_res = k; break; }
    }
}
static void f_UseResFile(qd_t *q)
{
    int i = (int16_t)A(0) - 1000;
    if (i >= 0 && i < MAX_RFILES && rfiles[i].open) cur_res = i;
    res_error = noErr;
}
static void f_CurResFile(qd_t *q) { RET(cur_res >= 0 ? 1000 + cur_res : 0); }
/* FSGetForkCBInfo(desiredRefNum, volume, short *iterator, FSIORefNum *actualRefNum, FSForkInfo *,
 * FSRef *, HFSUniStr255 *forkName): what an open fork is (a data fork's file via /proc, a resource map's
 * file as it was opened); with refNum 0 it iterates over them (*iterator: the last refNum) */
static void f_FSGetForkCBInfo(qd_t *q)
{
    int16_t r = (int16_t)A(0);
    char path[1024] = "";
    off_t eof = 0;
    int res = 0;
    if (!r) {                                  /* iterate: the data forks, then the resource maps */
        if (!A(2)) { RET(paramErr); return; }
        int16_t it = (int16_t)qd_r16(q, A(2));
        for (int k = it < 1000 ? (it > 0 ? it + 1 : 1) : MAX_FILES + 1; !r && k <= MAX_FILES; k++)
            if (ref_fd((int16_t)k) >= 0) r = (int16_t)k;
        for (int k = it >= 1000 ? it - 1000 + 1 : 0; !r && k < MAX_RFILES; k++)
            if (rfiles[k].open && rpaths[k][0]) r = (int16_t)(1000 + k);
        if (!r) { RET((uint32_t)-1417); return; }   /* errFSNoMoreItems */
        qd_w16(q, A(2), (uint16_t)r);
    }
    if (r >= 1000 && r < 1000 + MAX_RFILES && rfiles[r - 1000].open) {
        snprintf(path, sizeof path, "%s", rpaths[r - 1000]);
        eof = rfiles[r - 1000].len;
        res = 1;
    } else if (ref_fd(r) >= 0) {
        char lnk[64];
        snprintf(lnk, sizeof lnk, "/proc/self/fd/%d", ref_fd(r));
        ssize_t n = readlink(lnk, path, sizeof path - 1);
        path[n > 0 ? n : 0] = 0;
        struct stat st;
        if (!fstat(ref_fd(r), &st)) eof = st.st_size;
    }
    if (!r || !path[0]) { RET(r ? (uint32_t)-51 : (uint32_t)-1417); return; }   /* rfNumErr / errFSNoMoreItems */
    if (A(3)) qd_w16(q, A(3), (uint16_t)r);
    if (A(4)) {
        memset(qd_ptr(q, A(4)), 0, 48);
        qd_w16(q, A(4) + 2, (uint16_t)-100);                  /* volume */
        qd_w32(q, A(4) + 28, (uint32_t)eof);                  /* logicalEOF (low word) */
        qd_w32(q, A(4) + 36, (uint32_t)eof);                  /* physicalEOF */
    }
    if (A(5)) make_ref(q, A(5), path);
    if (A(6)) {
        static const char rf[] = "RESOURCE_FORK";
        int n = res ? (int)strlen(rf) : 0;
        qd_w16(q, A(6), (uint16_t)n);
        for (int i = 0; i < n; i++) qd_w16(q, A(6) + 2 + 2 * i, (uint8_t)rf[i]);
    }
    RET(noErr);
}
static void f_ResError(qd_t *q) { RET((uint32_t)(int32_t)res_error); }

static uint32_t load_res(qd_t *q, rfile_t *f, res_t *r)
{
    if (!r->handle) {
        uint32_t n = r->data + 4 <= f->len ? be32(f->fork + r->data) : 0;
        if (r->data + 4 + n > f->len) n = 0;
        r->handle = qd_new_handle(q, n);
        memcpy(qd_ptr(q, qd_r32(q, r->handle)), f->fork + r->data + 4, n);
    }
    return r->handle;
}
/* search from the current file down to the oldest (one file for Get1Resource) */
static void get_resource(qd_t *q, int one, int by_name)
{
    uint32_t type = A(0);
    int16_t id = (int16_t)A(1);
    const uint8_t *name = by_name ? qd_ptr(q, A(1)) : NULL;
    for (int i = cur_res; i >= 0; i--) {
        rfile_t *f = &rfiles[i];
        if (!f->open) continue;
        for (int k = 0; k < f->nres; k++) {
            res_t *r = &f->res[k];
            if (r->type != type) continue;
            if (by_name) {
                if (r->name < 0) continue;
                const uint8_t *rn = f->fork + f->names + r->name;
                if (memcmp(rn, name, name[0] + 1)) continue;
            } else if (r->id != id) continue;
            res_error = noErr;
            RET(load_res(q, f, r));
            return;
        }
        if (one) break;
    }
    res_error = -192;                                 /* resNotFound */
    RET(0);
}
static void f_GetResource(qd_t *q) { get_resource(q, 0, 0); }
/* for the other libraries: a resource handle (0 if none), searching the open resource files */
uint32_t qd_get_resource(qd_t *q, uint32_t type, int16_t id)
{
    for (int i = cur_res; i >= 0; i--) {
        rfile_t *f = &rfiles[i];
        if (!f->open) continue;
        for (int k = 0; k < f->nres; k++)
            if (f->res[k].type == type && f->res[k].id == id) return load_res(q, f, &f->res[k]);
    }
    return 0;
}
static void f_Get1Resource(qd_t *q) { get_resource(q, 1, 0); }
static void f_GetNamedResource(qd_t *q) { get_resource(q, 0, 1); }
static void f_Get1NamedResource(qd_t *q) { get_resource(q, 1, 1); }
static int count_res(uint32_t type, int one)
{
    int n = 0;
    for (int i = cur_res; i >= 0; i--) {
        if (!rfiles[i].open) continue;
        for (int k = 0; k < rfiles[i].nres; k++)
            if (rfiles[i].res[k].type == type) n++;
        if (one) break;
    }
    return n;
}
static void f_Count1Resources(qd_t *q) { RET(count_res(A(0), 1)); }
static void f_CountResources(qd_t *q) { RET(count_res(A(0), 0)); }
static void ind_resource(qd_t *q, int one)
{
    uint32_t type = A(0);
    int idx = (int16_t)A(1);
    for (int i = cur_res; i >= 0; i--) {
        if (!rfiles[i].open) continue;
        for (int k = 0; k < rfiles[i].nres; k++)
            if (rfiles[i].res[k].type == type && --idx == 0) {
                res_error = noErr;
                RET(load_res(q, &rfiles[i], &rfiles[i].res[k]));
                return;
            }
        if (one) break;
    }
    res_error = -192;
    RET(0);
}
static void f_Get1IndResource(qd_t *q) { ind_resource(q, 1); }
static void f_GetIndResource(qd_t *q) { ind_resource(q, 0); }
static res_t *find_handle(uint32_t h, rfile_t **file)
{
    for (int i = 0; i < MAX_RFILES; i++) {
        if (!rfiles[i].open) continue;
        for (int k = 0; k < rfiles[i].nres; k++)
            if (rfiles[i].res[k].handle == h) { if (file) *file = &rfiles[i]; return &rfiles[i].res[k]; }
    }
    return NULL;
}
static void f_ReleaseResource(qd_t *q)
{
    res_t *r = find_handle(A(0), NULL);
    if (r) {
        qd_free(q, qd_r32(q, r->handle));
        qd_free(q, r->handle);
        r->handle = 0;
    }
}
static void f_DetachResource(qd_t *q)
{
    res_t *r = find_handle(A(0), NULL);
    if (r) r->handle = 0;
}
/* GetResInfo(handle, short *id, ResType *type, Str255 name) */
static void f_GetResInfo(qd_t *q)
{
    rfile_t *f;
    res_t *r = find_handle(A(0), &f);
    if (!r) { res_error = -192; return; }
    if (A(1)) qd_w16(q, A(1), (uint16_t)r->id);
    if (A(2)) qd_w32(q, A(2), r->type);
    if (A(3)) {
        if (r->name >= 0) { const uint8_t *n = f->fork + f->names + r->name; memcpy(qd_ptr(q, A(3)), n, n[0] + 1); }
        else *qd_ptr(q, A(3)) = 0;
    }
}
static void f_HomeResFile(qd_t *q)
{
    rfile_t *f;
    RET(find_handle(A(0), &f) ? 1000 + (int)(f - rfiles) : (uint32_t)-1);
}
static void f_GetResourceSizeOnDisk(qd_t *q)
{
    rfile_t *f;
    res_t *r = find_handle(A(0), &f);
    RET(r ? be32(f->fork + r->data) : 0);
}
static void f_LoadResource(qd_t *q) { (void)q; }
static void f_SetResLoad(qd_t *q) { (void)q; }
static void f_TempNewHandle(qd_t *q)
{
    uint32_t h = qd_new_handle(q, A(0));
    if (A(1)) qd_w16(q, A(1), 0);
    RET(h);
}
/* PBHSetVolSync(WDPBPtr): the default directory (ioWDDirID at 48) for dirID 0 */
static void f_PBHSetVolSync(qd_t *q)
{
    uint32_t d = qd_r32(q, A(0) + 48);
    if (dir_path(d)) default_dir = d;
    RET(noErr);
}
static void f_HSetVol(qd_t *q) { if (dir_path(A(2))) default_dir = A(2); RET(noErr); }
static void f_HGetVol(qd_t *q)
{
    if (A(1)) qd_w16(q, A(1), VREFNUM);
    if (A(2)) qd_w32(q, A(2), default_dir ? default_dir : 2);
    RET(noErr);
}
void qd_make_fsspec(qd_t *q, uint32_t spec, const char *path) { put_spec(q, spec, path); }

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
    { "_FSGetCatalogInfo", f_FSGetCatalogInfo }, { "_FSGetVolumeInfo", f_FSGetVolumeInfo }, { "_FSGetVolumeParms", f_FSGetVolumeParms }, { "_FSOpenIterator", f_FSOpenIterator }, { "_FSCloseIterator", f_FSCloseIterator }, { "_FSGetCatalogInfoBulk", f_FSGetCatalogInfoBulk }, { "_FSCreateFileUnicode", f_FSCreateFileUnicode },
    { "_FSCreateDirectoryUnicode", f_FSCreateDirectoryUnicode }, { "_FSDeleteObject", f_FSDeleteObject },
    { "_FSMoveObject", f_FSMoveObject }, { "_FNNotify", f_FNNotify }, { "_FSRenameUnicode", f_FSRenameUnicode },
    { "_FSExchangeObjects", f_FSExchangeObjects },
    { "_FSResolveAlias", f_FSResolveAlias }, { "_FSNewAlias", f_FSNewAlias }, { "_FSNewAliasMinimal", f_FSNewAliasMinimal },
    { "_FSNewAliasFromPath", f_FSNewAliasFromPath }, { "_FSUpdateAlias", f_FSUpdateAlias }, { "_GetAliasSize", f_GetAliasSize },
#define P(n) { "_" #n, f_##n }
    P(PBReadSync), P(PBReadAsync), P(PBWriteSync), P(PBWriteAsync), P(PBCloseSync), P(PBGetEOFSync), P(PBGetEOFAsync),
    P(PBSetEOFSync), P(PBSetEOFAsync), P(PBSetFPosSync), P(PBSetFPosAsync), P(HOpenDF), P(PBHOpenDFSync),
    P(PBHCreateSync), P(PBHDeleteSync), P(PBDirCreateSync), P(PBGetCatInfoSync), P(PBHGetFInfoSync),
    P(PBSetCatInfoSync), P(PBHGetVInfoSync), P(PBXGetVolInfoSync), P(PBReadForkSync), P(PBReadForkAsync),
    P(PBWriteForkSync), P(PBWriteForkAsync), P(PBGetForkSizeSync), P(PBGetForkSizeAsync), P(PBSetForkSizeSync),
    P(PBSetForkSizeAsync), P(PBSetForkPositionSync), P(PBSetForkPositionAsync), P(FSSetForkSize), P(PBMakeFSRefSync),
    P(ResolveAliasFile), P(FSResolveAliasFileWithMountFlags), P(FSpCreateResFile),
    { "_HSetFInfo", f_noErr }, { "_HSetFLock", f_noErr }, { "_HRstFLock", f_noErr }, { "_FlushVol", f_noErr },
    { "_FSSetCatalogInfo", f_noErr },
#undef P
    { "_FSMakeFSSpec", f_FSMakeFSSpec }, { "_FSpMakeFSRef", f_FSpMakeFSRef }, { "_FSpOpenDF", f_FSpOpenDF },
    { "_FSOpenFork", f_FSOpenFork }, { "_FSClose", f_FSClose }, { "_FSRead", f_FSRead }, { "_FSWrite", f_FSWrite },
    { "_FSReadFork", f_FSReadFork }, { "_FSCloseFork", f_FSCloseFork }, { "_FSGetForkSize", f_FSGetForkSize },
    { "_FSGetForkPosition", f_FSGetForkPosition }, { "_FSSetForkPosition", f_FSSetForkPosition },
    { "_FSWriteFork", f_FSWriteFork }, { "_FSFlushFork", f_FSFlushFork }, { "_FSGetDataForkName", f_FSGetDataForkName },
    { "_FSGetResourceForkName", f_FSGetResourceForkName }, { "_SetFPos", f_SetFPos },
    { "_GetFPos", f_GetFPos }, { "_GetEOF", f_GetEOF }, { "_SetEOF", f_SetEOF }, { "_FSpCreate", f_FSpCreate },
    { "_FSpDelete", f_FSpDelete }, { "_FSpDirCreate", f_FSpDirCreate }, { "_DirCreate", f_DirCreate },
    { "_FSpGetFInfo", f_FSpGetFInfo }, { "_FindFolder", f_FindFolder }, { "_ResolveAlias", f_ResolveAlias },
    { "_PBHSetVolSync", f_PBHSetVolSync }, { "_HSetVol", f_HSetVol }, { "_HGetVol", f_HGetVol }, { "_TempNewHandle", f_TempNewHandle },
    { "_FSpOpenResFile", f_FSpOpenResFile }, { "_FSOpenResourceFile", f_FSOpenResourceFile },
    { "_FSOpenResFile", f_FSOpenResFile }, { "_CloseResFile", f_CloseResFile }, { "_UseResFile", f_UseResFile },
    { "_CurResFile", f_CurResFile }, { "_FSGetForkCBInfo", f_FSGetForkCBInfo }, { "_ResError", f_ResError }, { "_GetResource", f_GetResource },
    { "_Get1Resource", f_Get1Resource }, { "_GetNamedResource", f_GetNamedResource },
    { "_Get1NamedResource", f_Get1NamedResource }, { "_Count1Resources", f_Count1Resources },
    { "_CountResources", f_CountResources }, { "_Get1IndResource", f_Get1IndResource },
    { "_GetIndResource", f_GetIndResource }, { "_ReleaseResource", f_ReleaseResource },
    { "_DetachResource", f_DetachResource }, { "_GetResInfo", f_GetResInfo }, { "_HomeResFile", f_HomeResFile },
    { "_GetResourceSizeOnDisk", f_GetResourceSizeOnDisk }, { "_GetMaxResourceSize", f_GetResourceSizeOnDisk },
    { "_LoadResource", f_LoadResource }, { "_SetResLoad", f_SetResLoad },
    { NULL, NULL, 0, NULL }
};
