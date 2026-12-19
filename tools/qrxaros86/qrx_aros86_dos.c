/*
 * QRXAROS86: dos.library for AROS x86 programs, on the host's files (on QRX OS One 64 the host is
 * AROS itself, so Amiga paths pass through; on Linux, volumes and assigns map to directories).
 *
 * A file handle (BPTR, a plain pointer on x86 AROS) is a small guest block; the open file
 * behind it lives in the host table q->files, found by the block's address. Locks likewise.
 */
#include "qrx_aros86.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define A(i) qa_arg(q, (i))
#define L (q->L)

/* dos error codes */
#define ERROR_NO_FREE_STORE 103
#define ERROR_OBJECT_IN_USE 202
#define ERROR_OBJECT_NOT_FOUND 205
#define ERROR_REQUIRED_ARG_MISSING 116
#define ERROR_BAD_TEMPLATE 114
#define ERROR_TOO_MANY_ARGS 118
#define ERROR_BAD_NUMBER 115
#define ERROR_NO_MORE_ENTRIES 232
#define ERROR_WRITE_PROTECTED 214
#define ERROR_DIR_NOT_FOUND 204

static int32_t errno_to_dos(int e)
{
    switch (e) {
    case ENOENT: return ERROR_OBJECT_NOT_FOUND;
    case ENOTDIR: return ERROR_DIR_NOT_FOUND;
    case EACCES: case EROFS: return ERROR_WRITE_PROTECTED;
    case ENOMEM: return ERROR_NO_FREE_STORE;
    case EBUSY: return ERROR_OBJECT_IN_USE;
    default: return ERROR_OBJECT_NOT_FOUND;
    }
}

/* ------------------------------------------------------------------- paths */
int qa_host_path(qa_ctx *q, const char *amiga, char *out, size_t n)
{
    const char *colon = strchr(amiga, ':');
    int i;
#ifdef __AROS__
    if (!colon || strncmp(amiga, "PROGDIR:", 8)) {
        if (!colon && q->curdir[0])
            snprintf(out, n, "%s%s%s", q->curdir, q->curdir[strlen(q->curdir) - 1] == ':' ? "" : "/", amiga);
        else
            snprintf(out, n, "%s", amiga);
        return 1;
    }
#endif
    if (!colon) {                                      /* relative: the current directory */
        snprintf(out, n, "%s%s%s", q->curdir[0] ? q->curdir : ".", amiga[0] ? "/" : "", amiga);
        return 1;
    }
    {
        char vol[64];
        size_t vl = (size_t)(colon - amiga);
        const char *rest = colon + 1;
        if (vl >= sizeof(vol)) return 0;
        memcpy(vol, amiga, vl);
        vol[vl] = 0;
        if (!strcasecmp(vol, "PROGDIR")) {
            size_t pl = strlen(q->progdir);
            snprintf(out, n, "%s%s%s", q->progdir, *rest && pl && q->progdir[pl - 1] != ':' ? "/" : "", rest);
            return 1;
        }
        for (i = 0; i < q->nassign; i++)
            if (!strcasecmp(vol, q->assign_name[i])) { snprintf(out, n, "%s%s%s", q->assign_dir[i], *rest ? "/" : "", rest); return 1; }
#ifndef __AROS__
        if (!strcasecmp(vol, "T") || !strcasecmp(vol, "RAM")) { snprintf(out, n, "/tmp%s%s", *rest ? "/" : "", rest); return 1; }
        if (!strcasecmp(vol, "CON") || !strcasecmp(vol, "RAW") || !strcasecmp(vol, "*")) { snprintf(out, n, "/dev/tty"); return 1; }
        if (!strcasecmp(vol, "NIL")) { snprintf(out, n, "/dev/null"); return 1; }
        snprintf(out, n, "%s%s%s", vol, *rest ? "/" : "", rest);
        return 1;
#else
        snprintf(out, n, "%s", amiga);
        return 1;
#endif
    }
}

/* ---------------------------------------------------------- handles, locks */
static int new_slot(qa_ctx *q)
{
    int i;
    for (i = 0; i < QA_MAX_FILES; i++) if (!q->files[i].used) { memset(&q->files[i], 0, sizeof(q->files[i])); q->files[i].used = 1; return i; }
    return -1;
}

/* the guest block of slot i: 64 bytes, its address is the BPTR */
static uint64_t bptr_of(qa_ctx *q, int i)
{
    uint64_t b = qa_alloc(q, 64, 1);
    if (b) qa_wr32(q, b, 0x51A86000u | (uint32_t)i);      /* our marker and the slot */
    return b;
}

static int slot_of(qa_ctx *q, uint64_t bptr)
{
    uint32_t m;
    if (!bptr) return -1;
    m = qa_rd32(q, bptr);
    if ((m & 0xFFFFF000u) != 0x51A86000u || (m & 0xFFF) >= QA_MAX_FILES || !q->files[m & 0xFFF].used) return -1;
    return (int)(m & 0xFFF);
}

static uint64_t make_handle(qa_ctx *q, FILE *f, const char *host, const char *name, int is_dir)
{
    int i = new_slot(q);
    uint64_t b;
    if (i < 0) return 0;
    q->files[i].f = f;
    q->files[i].is_dir = is_dir;
    snprintf(q->files[i].host, sizeof(q->files[i].host), "%s", host);
    snprintf(q->files[i].name, sizeof(q->files[i].name), "%s", name);
    b = bptr_of(q, i);
    if (!b) q->files[i].used = 0;
    return b;
}

static void drop(qa_ctx *q, uint64_t bptr)
{
    int i = slot_of(q, bptr);
    if (i < 0) return;
    if (q->files[i].f && q->files[i].f != stdin && q->files[i].f != stdout && q->files[i].f != stderr) fclose(q->files[i].f);
    if (q->files[i].dir) closedir((DIR *)q->files[i].dir);
    q->files[i].used = 0;
    qa_wr32(q, bptr, 0);
    qa_free(q, bptr);
}

FILE *qa_dos_file(qa_ctx *q, uint64_t bptr) { int i = slot_of(q, bptr); return i >= 0 ? q->files[i].f : NULL; }
static FILE *fh(qa_ctx *q, uint64_t bptr)
{
    int i = slot_of(q, bptr);
    return i >= 0 ? q->files[i].f : NULL;
}

static uint64_t set_err(qa_ctx *q, int32_t e)
{
    q->ioerr = e;
    qa_wrptr(q, q->process + L->Process_pr_Result2, (uint64_t)(int64_t)e);
    return 0;
}

/* -------------------------------------------------------------------- files */
static uint64_t d_open(qa_ctx *q)
{
    char name[QA_PATH], host[QA_PATH * 2];
    int32_t mode = (int32_t)A(1);
    FILE *f;
    qa_str(q, A(0), name, sizeof(name));
    if (!strcmp(name, "*") || !strcasecmp(name, "CONSOLE:")) return make_handle(q, mode == 1005 ? stdin : stdout, "", name, 0);
#ifndef __AROS__
    /* a console window (the Workbench start's output, CON:/RAW:) is the host's terminal */
    if (!strncasecmp(name, "CON:", 4) || !strncasecmp(name, "RAW:", 4)) return make_handle(q, stdout, "", name, 0);
#endif
    if (!qa_host_path(q, name, host, sizeof(host))) return set_err(q, ERROR_OBJECT_NOT_FOUND);
    f = fopen(host, mode == 1006 ? "w+b" : mode == 1004 ? "r+b" : "rb");
    if (!f && mode == 1004) f = fopen(host, "w+b");
    if (!f) {
        if (q->trace) qa_log(q, "Open(\"%s\" -> %s): %s", name, host, strerror(errno));
        return set_err(q, errno_to_dos(errno));
    }
    return make_handle(q, f, host, name, 0);
}
static uint64_t d_close(qa_ctx *q) { drop(q, A(0)); return 1; }
static uint64_t d_read(qa_ctx *q)
{
    FILE *f = fh(q, A(0));
    uint64_t buf = A(1), len = A(2) & 0xFFFFFFFFu, done = 0;
    uint8_t b[16384];
    if (!f) return (uint64_t)-1;
    if (f != stdin) fflush(f);
    while (done < len) {
        size_t k = fread(b, 1, len - done < sizeof(b) ? (size_t)(len - done) : sizeof(b), f);
        if (!k) break;
        qa_write(q, buf + done, b, k);
        done += k;
        if (f == stdin) break;
    }
    return done;
}
static uint64_t d_write(qa_ctx *q)
{
    FILE *f = fh(q, A(0));
    uint64_t buf = A(1), len = A(2) & 0xFFFFFFFFu, done = 0;
    uint8_t b[16384];
    if (!f) return (uint64_t)-1;
    while (done < len) {
        size_t k = len - done < sizeof(b) ? (size_t)(len - done) : sizeof(b);
        qa_read(q, buf + done, b, k);
        if (fwrite(b, 1, k, f) != k) break;
        done += k;
    }
    fflush(f);
    return done;
}
static uint64_t d_input(qa_ctx *q) { return qa_rdptr(q, q->process + L->Process_pr_CIS); }
static uint64_t d_output(qa_ctx *q) { return qa_rdptr(q, q->process + L->Process_pr_COS); }
static uint64_t d_selectinput(qa_ctx *q) { uint64_t o = d_input(q); qa_wrptr(q, q->process + L->Process_pr_CIS, A(0)); return o; }
/* ErrorOutput (FPC's arm-aros startup asks for it after Input and Output): pr_CES, else Output */
static uint64_t d_erroroutput(qa_ctx *q) { uint64_t e = qa_rdptr(q, q->process + L->Process_pr_CES); return e ? e : d_output(q); }
static uint64_t d_getargstr(qa_ctx *q) { return q->argstr; }
/* LoadSeg(name), InternalLoadSeg(fh, table, funcs, stack): an ELF as a segment list. InternalLoadSeg
 * reads through the caller's own read function (funcs[0]: fh, buffer, length, DOSBase) */
static uint64_t d_loadseg(qa_ctx *q)
{
    char name[QA_PATH], host[QA_PATH * 2];
    FILE *f;
    uint8_t *e = NULL;
    long n;
    uint64_t r = 0;
    qa_str(q, A(0), name, sizeof(name));
    if (!qa_host_path(q, name, host, sizeof(host)) || !(f = fopen(host, "rb"))) return set_err(q, ERROR_OBJECT_NOT_FOUND);
    if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 64 && n < (95L << 20) && fseek(f, 0, SEEK_SET) == 0 &&
        (e = (uint8_t *)malloc((size_t)n)) && fread(e, 1, (size_t)n, f) == (size_t)n) r = qa_loadseg_mem(q, e, (size_t)n);
    fclose(f);
    free(e);
    if (!r) set_err(q, 121);                                     /* ERROR_FILE_NOT_OBJECT */
    return r;
}
static uint64_t d_internalloadseg(qa_ctx *q)
{
    uint64_t fh = A(0), funcs = A(2), rd = funcs ? qa_rdptr(q, funcs) : 0, buf, args[4], r = 0;
    uint8_t *e = NULL;
    size_t n = 0, cap = 0;
    int ok = 1;
    if (!rd || !(buf = qa_alloc(q, 65536, 0))) return 0;
    for (;;) {
        int64_t got;
        args[0] = fh; args[1] = buf; args[2] = 65536; args[3] = qa_open_library(q, "dos.library", 0);
        got = (int64_t)(q->psize == 4 ? (int64_t)(int32_t)qa_call_guest(q, rd, 4, args, &ok) : (int64_t)qa_call_guest(q, rd, 4, args, &ok));
        if (!ok || got <= 0) break;
        if (n + (size_t)got > cap) {
            uint8_t *ne;
            cap = (n + (size_t)got) * 2;
            if (cap > (96u << 20) || !(ne = (uint8_t *)realloc(e, cap))) { ok = 0; break; }
            e = ne;
        }
        qa_read(q, buf, e + n, (uint64_t)got);
        n += (size_t)got;
    }
    qa_free(q, buf);
    if (ok && n > 64) r = qa_loadseg_mem(q, e, n);
    else qa_log(q, "InternalLoadSeg: read %lu bytes%s", (unsigned long)n, ok ? "" : ", the read function failed");
    free(e);
    return r;
}
static uint64_t d_unloadseg(qa_ctx *q) { (void)q; return 1; }   /* the memory stays (it is not reused) */

static uint64_t d_getprogramdir(qa_ctx *q)
{
    static uint64_t dir;
    if (!dir) dir = qa_dos_lock_path(q, "PROGDIR:");
    return dir;
}
static uint64_t d_selectoutput(qa_ctx *q) { uint64_t o = d_output(q); qa_wrptr(q, q->process + L->Process_pr_COS, A(0)); return o; }
static uint64_t d_seek(qa_ctx *q)
{
    FILE *f = fh(q, A(0));
    long old;
    int32_t mode = (int32_t)A(2);
    if (!f) return (uint64_t)-1;
    old = ftell(f);
    if (fseek(f, (long)(int32_t)A(1), mode < 0 ? SEEK_SET : mode > 0 ? SEEK_END : SEEK_CUR)) return set_err(q, 219), (uint64_t)-1;
    return (uint64_t)(int64_t)old;
}
static uint64_t d_fputc(qa_ctx *q) { FILE *f = fh(q, A(0)); if (!f) return (uint64_t)-1; fputc((int)(A(1) & 0xFF), f); if (f == stdout) fflush(f); return A(1) & 0xFF; }
static uint64_t d_fgetc(qa_ctx *q) { FILE *f = fh(q, A(0)); int c = f ? fgetc(f) : EOF; return c == EOF ? (uint64_t)-1 : (uint64_t)c; }
static uint64_t d_ungetc(qa_ctx *q) { FILE *f = fh(q, A(0)); if (f && (int32_t)A(1) >= 0) ungetc((int)A(1), f); return 1; }
static uint64_t d_fputs(qa_ctx *q)
{
    char s[8192];
    FILE *f = fh(q, A(0));
    qa_str(q, A(1), s, sizeof(s));
    if (!f) return (uint64_t)-1;
    fputs(s, f);
    if (f == stdout) fflush(f);
    return 0;
}
static uint64_t d_fgets(qa_ctx *q)
{
    char s[8192];
    FILE *f = fh(q, A(0));
    uint64_t n = A(2) & 0xFFFFFFFFu;
    if (!f || !n || !fgets(s, (int)(n < sizeof(s) ? n : sizeof(s)), f)) return 0;
    qa_write(q, A(1), s, strlen(s) + 1);
    return A(1);
}
static uint64_t d_fread(qa_ctx *q)
{
    FILE *f = fh(q, A(0));
    uint64_t n = (A(2) & 0xFFFFFFFFu) * (A(3) & 0xFFFFFFFFu), got;
    uint8_t *b;
    if (!f || !n || n > (64u << 20) || !(b = (uint8_t *)malloc((size_t)n))) return 0;
    got = fread(b, 1, (size_t)n, f);
    qa_write(q, A(1), b, got);
    free(b);
    return A(2) ? got / (A(2) & 0xFFFFFFFFu) : 0;
}
static uint64_t d_fwrite(qa_ctx *q)
{
    FILE *f = fh(q, A(0));
    uint64_t n = (A(2) & 0xFFFFFFFFu) * (A(3) & 0xFFFFFFFFu), put;
    uint8_t *b;
    if (!f || !n || n > (64u << 20) || !(b = (uint8_t *)malloc((size_t)n))) return 0;
    qa_read(q, A(1), b, n);
    put = fwrite(b, 1, (size_t)n, f);
    free(b);
    if (f == stdout) fflush(f);
    return A(2) ? put / (A(2) & 0xFFFFFFFFu) : 0;
}
static uint64_t d_flush(qa_ctx *q) { FILE *f = fh(q, A(0)); if (f) fflush(f); return 1; }
static uint64_t d_isinteractive(qa_ctx *q) { FILE *f = fh(q, A(0)); return f && isatty(fileno(f)); }

/* ----------------------------------------------------------- formatted out */
static uint64_t fmt_out(qa_ctx *q, FILE *f, uint64_t fmt, uint64_t data)
{
    char fm[2048], out[16384];
    size_t n;
    if (!f) return (uint64_t)-1;
    qa_str(q, fmt, fm, sizeof(fm));
    n = qa_rawdofmt(q, fm, data, out, sizeof(out), NULL);
    if (n >= sizeof(out)) n = sizeof(out) - 1;
    fwrite(out, 1, n, f);
    fflush(f);
    return n;
}
static uint64_t d_putstr(qa_ctx *q)
{
    char s[8192];
    FILE *f = fh(q, d_output(q));
    qa_str(q, A(0), s, sizeof(s));
    if (!f) return (uint64_t)-1;
    fputs(s, f);
    fflush(f);
    return 0;
}
static uint64_t d_vprintf(qa_ctx *q) { return fmt_out(q, fh(q, d_output(q)), A(0), A(1)); }
static uint64_t d_vfprintf(qa_ctx *q) { return fmt_out(q, fh(q, A(0)), A(1), A(2)); }
static uint64_t d_printfault(qa_ctx *q)
{
    char s[512];
    FILE *f = fh(q, d_output(q));
    qa_str(q, A(1), s, sizeof(s));
    if (f) fprintf(f, "%s%serror %d\n", s, s[0] ? ": " : "", (int)(int32_t)A(0));
    return 1;
}

/* ------------------------------------------------------- locks, directories */
/* AssignLock/AssignAdd (name, lock) and AssignLate/AssignPath (name, path): the assign joins the
 * table the paths resolve through (the first directory only: AssignAdd's further ones are not
 * searched); a lock passed in belongs to the assign then, so it is not freed here. A lock of 0
 * removes the assign. */
static int assign_set(qa_ctx *q, const char *name, const char *host)
{
    int i;
    char n[32];
    size_t l = strcspn(name, ":");
    if (!l || l >= sizeof(n)) return 0;
    memcpy(n, name, l); n[l] = 0;
    for (i = 0; i < q->nassign; i++)
        if (!strcasecmp(n, q->assign_name[i])) break;
    if (!host) {                                       /* remove */
        if (i < q->nassign) { q->nassign--; if (i < q->nassign) { memcpy(q->assign_name[i], q->assign_name[q->nassign], sizeof(q->assign_name[0])); memcpy(q->assign_dir[i], q->assign_dir[q->nassign], sizeof(q->assign_dir[0])); } }
        return 1;
    }
    if (i == q->nassign) {
        if (q->nassign >= 16) return 0;
        q->nassign++;
    } else if (q->assign_dir[i][0]) return 1;          /* AssignAdd to an existing one: keep the first */
    snprintf(q->assign_name[i], sizeof(q->assign_name[0]), "%s", n);
    snprintf(q->assign_dir[i], sizeof(q->assign_dir[0]), "%s", host);
    return 1;
}
static uint64_t d_assignlock(qa_ctx *q)
{
    char name[64];
    int i = slot_of(q, A(1));
    qa_str(q, A(0), name, sizeof(name));
    if (!A(1)) return assign_set(q, name, NULL) ? 1 : 0;
    if (i < 0) return 0;
    return assign_set(q, name, q->files[i].host) ? 1 : 0;
}
static uint64_t d_assignpath(qa_ctx *q)
{
    char name[64], path[QA_PATH], host[QA_PATH * 2];
    qa_str(q, A(0), name, sizeof(name));
    qa_str(q, A(1), path, sizeof(path));
    if (!qa_host_path(q, path, host, sizeof(host))) return 0;
    return assign_set(q, name, host) ? 1 : 0;
}

static uint64_t d_lock(qa_ctx *q)
{
    char name[QA_PATH], host[QA_PATH * 2];
    struct stat st;
    qa_str(q, A(0), name, sizeof(name));
    if (!qa_host_path(q, name, host, sizeof(host)) || stat(host, &st)) return set_err(q, errno_to_dos(errno));
    return make_handle(q, NULL, host, name, S_ISDIR(st.st_mode));
}
static uint64_t d_unlock(qa_ctx *q) { drop(q, A(0)); return 0; }
static uint64_t d_duplock(qa_ctx *q)
{
    int i = slot_of(q, A(0));
    if (i < 0) return A(0) ? 0 : make_handle(q, NULL, q->curdir[0] ? q->curdir : ".", "", 1);
    return make_handle(q, NULL, q->files[i].host, q->files[i].name, q->files[i].is_dir);
}
/* ParentDir(lock): the directory above; 0 at a volume's root */
static uint64_t d_parentdir(qa_ctx *q)
{
    int i = slot_of(q, A(0));
    char host[QA_PATH * 2], name[QA_PATH], *p;
    if (i < 0) snprintf(host, sizeof(host), "%s", q->curdir[0] ? q->curdir : ".");
    else snprintf(host, sizeof(host), "%s", q->files[i].host);
    snprintf(name, sizeof(name), "%s", i >= 0 ? q->files[i].name : "");
    if (name[0] && name[strlen(name) - 1] == ':') return 0;          /* a volume's root */
    while (strlen(host) > 1 && host[strlen(host) - 1] == '/') host[strlen(host) - 1] = 0;
    if (!(p = strrchr(host, '/')) || p == host) return 0;
    *p = 0;
    if ((p = strrchr(name, '/')) != NULL) *p = 0;
    else if ((p = strchr(name, ':')) != NULL) p[1] = 0;
    else name[0] = 0;
    return make_handle(q, NULL, host, name, 1);
}
static uint64_t d_currentdir(qa_ctx *q)
{
    int i = slot_of(q, A(0));
    uint64_t old = qa_rdptr(q, q->process + L->Process_pr_CurrentDir);
    qa_wrptr(q, q->process + L->Process_pr_CurrentDir, A(0));
    if (i >= 0) snprintf(q->curdir, sizeof(q->curdir), "%s", q->files[i].host);
    return old;
}

static void fill_fib(qa_ctx *q, uint64_t fib, const char *name, struct stat *st)
{
    time_t t = st->st_mtime - 252460800;              /* 1978-01-01 */
    int dir = S_ISDIR(st->st_mode);
    char nm[108];
    snprintf(nm, sizeof(nm), "%s", name);
    qa_wr32(q, fib + L->FileInfoBlock_fib_DirEntryType, dir ? 2u : (uint32_t)-3);
    qa_wr32(q, fib + L->FileInfoBlock_fib_EntryType, dir ? 2u : (uint32_t)-3);
    qa_write(q, fib + L->FileInfoBlock_fib_FileName, nm, strlen(nm) + 1);
    qa_wr32(q, fib + L->FileInfoBlock_fib_Protection, 0);
    qa_wr32(q, fib + L->FileInfoBlock_fib_Size, (uint32_t)st->st_size);
    qa_wr32(q, fib + L->FileInfoBlock_fib_NumBlocks, (uint32_t)((st->st_size + 511) / 512));
    qa_wr32(q, fib + L->FileInfoBlock_fib_Date + L->DateStamp_ds_Days, (uint32_t)(t / 86400));
    qa_wr32(q, fib + L->FileInfoBlock_fib_Date + L->DateStamp_ds_Minute, (uint32_t)(t % 86400 / 60));
    qa_wr32(q, fib + L->FileInfoBlock_fib_Date + L->DateStamp_ds_Tick, (uint32_t)(t % 60 * 50));
    qa_wr8(q, fib + L->FileInfoBlock_fib_Comment, 0);
}
/* dir + "/" + name, without the slash after "vol:" or "dir/" (on AROS "vol:/x" is the parent's x) */
static void join_path(char *out, size_t n, const char *dir, const char *name)
{
    size_t l = strlen(dir);
    snprintf(out, n, "%s%s%s", dir, l && dir[l - 1] != ':' && dir[l - 1] != '/' ? "/" : "", name);
}
static uint64_t d_examine(qa_ctx *q)
{
    int i = slot_of(q, A(0));
    struct stat st;
    const char *b;
    if (i < 0 || stat(q->files[i].host, &st)) return set_err(q, ERROR_OBJECT_NOT_FOUND);
    b = strrchr(q->files[i].host, '/');
    fill_fib(q, A(1), b ? b + 1 : q->files[i].host, &st);
    if (q->files[i].dir) { closedir((DIR *)q->files[i].dir); q->files[i].dir = NULL; }
    return 1;
}
static uint64_t d_exnext(qa_ctx *q)
{
    int i = slot_of(q, A(0));
    struct dirent *de;
    if (i < 0) return set_err(q, ERROR_OBJECT_NOT_FOUND);
    if (!q->files[i].dir && !(q->files[i].dir = opendir(q->files[i].host))) return set_err(q, ERROR_NO_MORE_ENTRIES);
    while ((de = readdir((DIR *)q->files[i].dir)) != NULL) {
        char p[QA_PATH * 2 + 300];
        struct stat st;
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        join_path(p, sizeof(p), q->files[i].host, de->d_name);
        if (stat(p, &st)) continue;
        fill_fib(q, A(1), de->d_name, &st);
        return 1;
    }
    closedir((DIR *)q->files[i].dir);
    q->files[i].dir = NULL;
    return set_err(q, ERROR_NO_MORE_ENTRIES);
}
/* MatchFirst/MatchNext/MatchEnd (pattern, AnchorPath): the last part of the path may hold an
 * AmigaDOS pattern (#?, ?, #c, (a|b), ~ not supported); the directories before it are taken as
 * they are. The state lives here, keyed by the anchor; ap_Info gets the entry, ap_Buf (when
 * ap_Strlen is set) its full Amiga path. */
static int amatch(const char *p, const char *s)
{
    if (!*p) return !*s;
    if (p[0] == '#' && p[1] == '?') { for (;; s++) { if (amatch(p + 2, s)) return 1; if (!*s) return 0; } }
    if (p[0] == '#' && p[1]) { for (;; s++) { if (amatch(p + 2, s)) return 1; if (!*s || tolower((unsigned char)*s) != tolower((unsigned char)p[1])) return 0; } }
    if (p[0] == '(') {   /* (a|b|c)rest */
        const char *e = strchr(p, ')'), *a = p + 1;
        char alt[256];
        if (!e) return 0;
        while (a <= e) {
            const char *b = a;
            size_t n;
            while (b < e && *b != '|') b++;
            n = (size_t)(b - a);
            if (n + strlen(e + 1) < sizeof(alt)) {
                memcpy(alt, a, n); strcpy(alt + n, e + 1);
                if (amatch(alt, s)) return 1;
            }
            a = b + 1;
        }
        return 0;
    }
    if (!*s) return 0;
    if (*p == '?' || tolower((unsigned char)*p) == tolower((unsigned char)*s)) return amatch(p + 1, s + 1);
    return 0;
}
typedef struct { uint64_t anchor; DIR *dir; char host[QA_PATH * 2]; char amiga[QA_PATH]; char pat[256]; } match_t;
static match_t matches[8];
static uint64_t ap_info(qa_ctx *q) { unsigned o = 2 * q->psize + 12; return (o + q->psize - 1) & ~(q->psize - 1); }
static void match_found(qa_ctx *q, match_t *m, uint64_t ap, const char *name, struct stat *st)
{
    uint64_t info = ap + ap_info(q);
    int len = (int16_t)qa_rd16(q, ap + 2 * q->psize + 10);
    fill_fib(q, info, name, st);
    if (len > 0) {
        char full[QA_PATH * 2];
        size_t al = strlen(m->amiga), i;
        snprintf(full, sizeof(full), "%s%s%s", m->amiga, al && m->amiga[al - 1] != ':' && m->amiga[al - 1] != '/' ? "/" : "", name);
        for (i = 0; full[i] && (int)i < len - 1; i++) qa_wr8(q, info + L->FileInfoBlock_SIZE + i, (uint8_t)full[i]);
        qa_wr8(q, info + L->FileInfoBlock_SIZE + i, 0);
    }
}
static uint64_t d_matchnext_at(qa_ctx *q, uint64_t ap)
{
    int k;
    for (k = 0; k < 8 && matches[k].anchor != ap; k++) ;
    if (k == 8 || !matches[k].dir) { set_err(q, ERROR_NO_MORE_ENTRIES); return ERROR_NO_MORE_ENTRIES; }
    {
        match_t *m = &matches[k];
        struct dirent *de;
        while ((de = readdir(m->dir)) != NULL) {
            char p[QA_PATH * 2 + 300];
            struct stat st;
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") || !amatch(m->pat, de->d_name)) continue;
            join_path(p, sizeof(p), m->host, de->d_name);
            if (stat(p, &st)) continue;
            match_found(q, m, ap, de->d_name, &st);
            return 0;
        }
        closedir(m->dir); m->dir = NULL;
    }
    set_err(q, ERROR_NO_MORE_ENTRIES);
    return ERROR_NO_MORE_ENTRIES;
}
static uint64_t d_matchnext(qa_ctx *q) { return d_matchnext_at(q, A(0)); }
static uint64_t d_matchfirst(qa_ctx *q)
{
    char pat[QA_PATH], dir[QA_PATH], host[QA_PATH * 2];
    const char *last;
    uint64_t ap = A(1);
    match_t *m;
    struct stat st;
    int k;
    qa_str(q, A(0), pat, sizeof(pat));
    for (k = 0; k < 8 && matches[k].anchor != ap; k++) ;
    if (k == 8) for (k = 0; k < 8 && matches[k].anchor; k++) ;
    if (k == 8) { set_err(q, 103); return 103; }       /* ERROR_NO_FREE_STORE */
    m = &matches[k];
    if (m->dir) closedir(m->dir);
    memset(m, 0, sizeof(*m));
    m->anchor = ap;
    last = strrchr(pat, '/');
    if (!last) last = strchr(pat, ':');
    snprintf(dir, sizeof(dir), "%.*s", last ? (int)(last - pat + (*last == ':')) : 0, pat);
    snprintf(m->pat, sizeof(m->pat), "%s", last ? last + 1 : pat);
    snprintf(m->amiga, sizeof(m->amiga), "%s", dir);
    if (!qa_host_path(q, dir, host, sizeof(host))) { set_err(q, ERROR_OBJECT_NOT_FOUND); return ERROR_OBJECT_NOT_FOUND; }
    snprintf(m->host, sizeof(m->host), "%s", host[0] ? host : ".");
    if (!strpbrk(m->pat, "#?(|")) {                     /* no pattern: the one object */
        char p[QA_PATH * 3];
        join_path(p, sizeof(p), m->host, m->pat);
        if (stat(p, &st)) { m->anchor = 0; set_err(q, ERROR_OBJECT_NOT_FOUND); return ERROR_OBJECT_NOT_FOUND; }
        match_found(q, m, ap, m->pat, &st);
        return 0;
    }
    if (!(m->dir = opendir(m->host))) { m->anchor = 0; set_err(q, ERROR_OBJECT_NOT_FOUND); return ERROR_OBJECT_NOT_FOUND; }
    return d_matchnext_at(q, ap);
}
static uint64_t d_matchend(qa_ctx *q)
{
    int k;
    for (k = 0; k < 8; k++)
        if (matches[k].anchor == A(0)) { if (matches[k].dir) closedir(matches[k].dir); memset(&matches[k], 0, sizeof(matches[k])); }
    return 0;
}
static uint64_t d_examinefh(qa_ctx *q)
{
    int i = slot_of(q, A(0));
    struct stat st;
    if (i < 0 || !q->files[i].f || fstat(fileno(q->files[i].f), &st)) return 0;
    fill_fib(q, A(1), q->files[i].name, &st);
    return 1;
}
static uint64_t d_namefromlock(qa_ctx *q)
{
    int i = slot_of(q, A(0));
    const char *n = i >= 0 ? q->files[i].name : (q->curdir[0] ? q->curdir : "SYS:");
    size_t len = strlen(n), max = A(2) & 0xFFFFFFFFu;
    if (len + 1 > max) return set_err(q, 120);
    qa_write(q, A(1), n, len + 1);
    return 1;
}
static uint64_t d_createdir(qa_ctx *q)
{
    char name[QA_PATH], host[QA_PATH * 2];
    qa_str(q, A(0), name, sizeof(name));
    if (!qa_host_path(q, name, host, sizeof(host)) || mkdir(host, 0755)) return set_err(q, errno_to_dos(errno));
    return make_handle(q, NULL, host, name, 1);
}
static uint64_t d_deletefile(qa_ctx *q)
{
    char name[QA_PATH], host[QA_PATH * 2];
    qa_str(q, A(0), name, sizeof(name));
    if (!qa_host_path(q, name, host, sizeof(host)) || remove(host)) return set_err(q, errno_to_dos(errno));
    return 1;
}
static uint64_t d_rename(qa_ctx *q)
{
    char a[QA_PATH], b[QA_PATH], ha[QA_PATH * 2], hb[QA_PATH * 2];
    qa_str(q, A(0), a, sizeof(a));
    qa_str(q, A(1), b, sizeof(b));
    if (!qa_host_path(q, a, ha, sizeof(ha)) || !qa_host_path(q, b, hb, sizeof(hb)) || rename(ha, hb)) return set_err(q, errno_to_dos(errno));
    return 1;
}

/* -------------------------------------------------------------- misc, vars */
static uint64_t d_ioerr(qa_ctx *q) { return (uint64_t)(int64_t)q->ioerr; }
static uint64_t d_setioerr(qa_ctx *q) { int32_t o = q->ioerr; q->ioerr = (int32_t)A(0); return (uint64_t)(int64_t)o; }
static uint64_t d_delay(qa_ctx *q)
{
    qa_gui_poll(q);                    /* a program that waits with Delay in its main loop: windows and input go on */
    if (qa_task_many(q) && qa_task_delay(q, (uint32_t)A(0))) return 0;
    usleep((useconds_t)((A(0) & 0xFFFFFFFFu) * 20000));
    qa_gui_poll(q);
    return 0;
}
/* the DOS list, as far as programs look into it: LockDosList gives a head, FindDosEntry finds a
 * name the paths here resolve (an assign, a volume, a device: "NAME:") and makes an entry for it
 * with a lock (DLT_DIRECTORY for assigns), NextDosEntry walks nothing. BPTR and BSTR are plain
 * pointers on AROS x86 and ARM. */
static uint64_t dl_head;
/* file notification: accepted, nothing is reported (the program rereads its file when it likes) */
static uint64_t d_startnotify(qa_ctx *q) { (void)q; return 1; }
static uint64_t d_endnotify(qa_ctx *q) { (void)q; return 0; }
static uint64_t d_lockdoslist(qa_ctx *q) { (void)q; if (!dl_head) dl_head = qa_alloc(q, 128, 1); return dl_head; }
static uint64_t d_finddosentry(qa_ctx *q)
{
    char name[128], path[132];
    uint32_t flags = (uint32_t)A(2);
    uint64_t lk, e, P = q->psize;
    size_t n;
    qa_str(q, A(1), name, sizeof(name));
    n = strlen(name);
    if (n && name[n - 1] == ':') name[--n] = 0;
    if (!n || !(flags & 0x1C)) return 0;               /* LDF_DEVICES|LDF_VOLUMES|LDF_ASSIGNS */
    snprintf(path, sizeof(path), "%s:", name);
    if (!(lk = qa_dos_lock_path(q, path))) return 0;
    e = qa_alloc(q, 4 * P + (P == 8 ? 40 : 24) + P + n + 1, 1);
    if (!e) { drop(q, lk); return 0; }
    qa_wr32(q, e + P, (flags & 0x10) ? 1u : (flags & 0x08) ? 2u : 0u);   /* DLT_DIRECTORY, DLT_VOLUME, DLT_DEVICE */
    qa_wrptr(q, e + 3 * P, lk);                                         /* dol_Lock */
    qa_write(q, e + 5 * P + (P == 8 ? 40 : 24), name, n + 1);
    qa_wrptr(q, e + 4 * P + (P == 8 ? 40 : 24), e + 5 * P + (P == 8 ? 40 : 24));   /* dol_Name */
    return e;
}
static uint64_t d_nextdosentry(qa_ctx *q) { (void)q; return 0; }
static uint64_t d_unlockdoslist(qa_ctx *q) { (void)q; return 0; }
static uint64_t d_datestamp(qa_ctx *q)
{
    uint64_t us = qa_now_us(), t = us / 1000000;      /* since 1978, ticks of 1/50 s */
    uint64_t ds = A(0);
    qa_wr32(q, ds + L->DateStamp_ds_Days, (uint32_t)(t / 86400));
    qa_wr32(q, ds + L->DateStamp_ds_Minute, (uint32_t)(t % 86400 / 60));
    qa_wr32(q, ds + L->DateStamp_ds_Tick, (uint32_t)(t % 60 * 50 + us % 1000000 / 20000));
    return ds;
}
static uint64_t d_exit(qa_ctx *q) { q->exited = 1; q->exit_code = (int32_t)A(0); return 0; }
static uint64_t d_cli(qa_ctx *q) { return q->cli; }
static uint64_t d_getprogramname(qa_ctx *q)
{
    size_t n = strlen(q->progname), max = A(1) & 0xFFFFFFFFu;
    if (n + 1 > max) return 0;
    qa_write(q, A(0), q->progname, n + 1);
    return 1;
}
static uint64_t d_getcurrentdirname(qa_ctx *q)
{
    const char *n = q->curdir[0] ? q->curdir : "SYS:";
    size_t len = strlen(n), max = A(1) & 0xFFFFFFFFu;
    if (len + 1 > max) return 0;
    qa_write(q, A(0), n, len + 1);
    return 1;
}
static uint64_t d_getvar(qa_ctx *q)
{
    char name[256];
    const char *v;
    size_t len, max = A(2) & 0xFFFFFFFFu;
    qa_str(q, A(0), name, sizeof(name));
    v = getenv(name);
    if (!v || !max) return set_err(q, ERROR_OBJECT_NOT_FOUND), (uint64_t)-1;
    len = strlen(v);
    if (len >= max) len = max - 1;
    qa_write(q, A(1), v, len);
    qa_wr8(q, A(1) + len, 0);
    return len;
}
static uint64_t d_setvar(qa_ctx *q)
{
    char name[256], val[1024];
    qa_str(q, A(0), name, sizeof(name));
    qa_str(q, A(1), val, sizeof(val));
    setenv(name, val, 1);
    return 1;
}
static uint64_t d_deletevar(qa_ctx *q) { char name[256]; qa_str(q, A(0), name, sizeof(name)); unsetenv(name); return 1; }
static uint64_t d_filepart(qa_ctx *q)
{
    char s[QA_PATH];
    size_t n = qa_str(q, A(0), s, sizeof(s)), i = n;
    while (i > 0 && s[i - 1] != '/' && s[i - 1] != ':') i--;
    return A(0) + i;
}
static uint64_t d_pathpart(qa_ctx *q)
{
    char s[QA_PATH];
    size_t n = qa_str(q, A(0), s, sizeof(s)), i = n;
    while (i > 0 && s[i - 1] != '/' && s[i - 1] != ':') i--;
    if (i > 0 && s[i - 1] == '/') i--;
    return A(0) + i;
}
static uint64_t d_addpart(qa_ctx *q)
{
    char a[QA_PATH], b[QA_PATH], r[QA_PATH * 2 + 2];
    size_t n = qa_str(q, A(0), a, sizeof(a)), max = A(2) & 0xFFFFFFFFu;
    qa_str(q, A(1), b, sizeof(b));
    if (strchr(b, ':')) snprintf(r, sizeof(r), "%s", b);
    else snprintf(r, sizeof(r), "%s%s%s", a, n && a[n - 1] != ':' && a[n - 1] != '/' ? "/" : "", b);
    if (strlen(r) + 1 > max) return 0;
    qa_write(q, A(0), r, strlen(r) + 1);
    return 1;
}
static uint64_t d_allocdosobject(qa_ctx *q)
{
    uint32_t type = (uint32_t)A(0);
    if (type == 2) return qa_alloc(q, L->FileInfoBlock_SIZE, 1);   /* DOS_FIB */
    if (type == 3) return qa_alloc(q, L->RDArgs_SIZE, 1);           /* DOS_RDARGS */
    return qa_alloc(q, 512, 1);
}
static uint64_t d_freedosobject(qa_ctx *q) { if (A(1)) qa_free(q, A(1)); return 0; }

/* ------------------------------------------------------------------ ReadArgs */
/* The array holds one IPTR per template item: /S and /K strings and plain items as pointers,
 * /N a pointer to a LONG, /M a pointer to a NULL-terminated array of pointers. */
static uint64_t d_readargs(qa_ctx *q)
{
    char tmpl[512], line[2048], *tok[128], items[32][64];
    int ntok = 0, nitems = 0, i, flags[32], used[128];
    uint64_t array = A(1), rda = A(2), strings;
    const char *p;
    size_t len;
    enum { F_A = 1, F_K = 2, F_S = 4, F_N = 8, F_M = 16, F_F = 32 };
    qa_str(q, A(0), tmpl, sizeof(tmpl));
    if (rda && qa_rdptr(q, rda + L->RDArgs_RDA_Source + L->CSource_CS_Buffer)) {
        uint64_t src = rda + L->RDArgs_RDA_Source;
        qa_str(q, qa_rdptr(q, src + L->CSource_CS_Buffer), line, sizeof(line));
    } else {
        qa_str(q, q->argstr, line, sizeof(line));
    }
    len = strlen(line);
    while (len && (line[len - 1] == '\n' || line[len - 1] == ' ')) line[--len] = 0;
    /* template */
    for (p = tmpl; *p && nitems < 32;) {
        char *d = items[nitems];
        int k = 0;
        flags[nitems] = 0;
        while (*p && *p != '/' && *p != ',' && k < 63) d[k++] = *p++;
        d[k] = 0;
        while (*p == '/') {
            char c = (char)toupper((unsigned char)p[1]);
            flags[nitems] |= c == 'A' ? F_A : c == 'K' ? F_K : c == 'S' ? F_S : c == 'N' ? F_N : c == 'M' ? F_M : c == 'F' ? F_F : 0;
            p += 2;
        }
        if (*p == ',') p++;
        nitems++;
    }
    /* tokens (quotes keep spaces) */
    {
        char *s = line;
        while (*s && ntok < 128) {
            while (*s == ' ' || *s == '\t') s++;
            if (!*s) break;
            if (*s == '"') { tok[ntok++] = ++s; while (*s && *s != '"') s++; }
            else { tok[ntok++] = s; while (*s && *s != ' ' && *s != '\t' && *s != '=') s++; if (*s == '=') { *s++ = 0; continue; } }
            if (*s) *s++ = 0;
        }
    }
    memset(used, 0, sizeof(used));
    strings = qa_alloc(q, 4096 + 1024 * q->psize, 1);
    if (!strings) return set_err(q, ERROR_NO_FREE_STORE);
    {
        uint64_t sp = strings, mp = strings + 4096;
#define SAVE(s) ({ uint64_t _a = sp; size_t _n = strlen(s) + 1; qa_write(q, sp, (s), _n); sp += _n; _a; })
        /* keywords and switches */
        for (i = 0; i < nitems; i++) {
            int t;
            if (flags[i] & F_M) continue;
            for (t = 0; t < ntok; t++) {
                if (used[t] || strcasecmp(tok[t], items[i])) continue;
                used[t] = 1;
                if (flags[i] & F_S) { qa_wrptr(q, array + (uint64_t)i * q->psize, (uint64_t)-1 & (q->is64 ? ~0ull : 0xFFFFFFFFull)); break; }
                if (t + 1 < ntok) {
                    used[t + 1] = 1;
                    if (flags[i] & F_N) { uint64_t nv = qa_alloc(q, 4, 1); qa_wr32(q, nv, (uint32_t)strtol(tok[t + 1], NULL, 10)); qa_wrptr(q, array + (uint64_t)i * q->psize, nv); }
                    else qa_wrptr(q, array + (uint64_t)i * q->psize, SAVE(tok[t + 1]));
                }
                break;
            }
        }
        /* positional items */
        for (i = 0; i < nitems; i++) {
            int t;
            if (flags[i] & (F_S | F_K)) continue;
            if (qa_rdptr(q, array + (uint64_t)i * q->psize)) continue;
            if (flags[i] & F_M) {
                uint64_t list = mp;
                int n = 0;
                for (t = 0; t < ntok; t++) if (!used[t]) { used[t] = 1; qa_wrptr(q, mp, SAVE(tok[t])); mp += q->psize; n++; }
                qa_wrptr(q, mp, 0); mp += q->psize;
                if (n) qa_wrptr(q, array + (uint64_t)i * q->psize, list);
                continue;
            }
            if (flags[i] & F_F) {
                char rest[2048] = "";
                for (t = 0; t < ntok; t++) if (!used[t]) { used[t] = 1; if (rest[0]) strcat(rest, " "); strncat(rest, tok[t], sizeof(rest) - strlen(rest) - 2); }
                if (rest[0]) qa_wrptr(q, array + (uint64_t)i * q->psize, SAVE(rest));
                continue;
            }
            for (t = 0; t < ntok; t++)
                if (!used[t]) {
                    used[t] = 1;
                    if (flags[i] & F_N) { uint64_t nv = qa_alloc(q, 4, 1); qa_wr32(q, nv, (uint32_t)strtol(tok[t], NULL, 10)); qa_wrptr(q, array + (uint64_t)i * q->psize, nv); }
                    else qa_wrptr(q, array + (uint64_t)i * q->psize, SAVE(tok[t]));
                    break;
                }
        }
#undef SAVE
    }
    for (i = 0; i < ntok; i++) if (!used[i]) { qa_free(q, strings); return set_err(q, ERROR_TOO_MANY_ARGS); }
    for (i = 0; i < nitems; i++)
        if ((flags[i] & F_A) && !qa_rdptr(q, array + (uint64_t)i * q->psize)) { qa_free(q, strings); return set_err(q, ERROR_REQUIRED_ARG_MISSING); }
    if (!rda) rda = qa_alloc(q, L->RDArgs_SIZE, 1);
    qa_wrptr(q, rda + L->RDArgs_RDA_DAList, strings);
    return rda;
}
static uint64_t d_freeargs(qa_ctx *q)
{
    uint64_t s;
    if (!A(0)) return 0;
    s = qa_rdptr(q, A(0) + L->RDArgs_RDA_DAList);
    if (s) qa_free(q, s);
    qa_wrptr(q, A(0) + L->RDArgs_RDA_DAList, 0);
    return 0;
}

static uint64_t d_setvbuf(qa_ctx *q) { (void)q; return 0; }   /* the host streams buffer themselves */
static uint64_t d_setconsoletask(qa_ctx *q)
{
    uint64_t old = qa_rdptr(q, q->process + L->Process_pr_ConsoleTask);
    qa_wrptr(q, q->process + L->Process_pr_ConsoleTask, A(0));
    return old;
}

static const qa_func dos_funcs[] = {
    { -30, "Open", d_open }, { -36, "Close", d_close }, { -42, "Read", d_read }, { -48, "Write", d_write },
    { -54, "Input", d_input }, { -60, "Output", d_output }, { -66, "Seek", d_seek }, { -72, "DeleteFile", d_deletefile },
    { -78, "Rename", d_rename }, { -84, "Lock", d_lock }, { -90, "UnLock", d_unlock }, { -96, "DupLock", d_duplock }, { -210, "ParentDir", d_parentdir },
    { -102, "Examine", d_examine }, { -108, "ExNext", d_exnext }, { -120, "CreateDir", d_createdir },
    { -126, "CurrentDir", d_currentdir }, { -132, "IoErr", d_ioerr }, { -144, "Exit", d_exit },
    { -192, "DateStamp", d_datestamp }, { -654, "LockDosList", d_lockdoslist }, { -888, "StartNotify", d_startnotify }, { -894, "EndNotify", d_endnotify }, { -660, "UnLockDosList", d_unlockdoslist },
    { -666, "AttemptLockDosList", d_lockdoslist }, { -684, "FindDosEntry", d_finddosentry }, { -690, "NextDosEntry", d_nextdosentry }, { -198, "Delay", d_delay }, { -498, "CreateNewProc", qa_d_createnewproc }, { -216, "IsInteractive", d_isinteractive },
    { -228, "AllocDosObject", d_allocdosobject }, { -234, "FreeDosObject", d_freedosobject },
    { -294, "SelectInput", d_selectinput }, { -300, "SelectOutput", d_selectoutput },
    { -306, "FGetC", d_fgetc }, { -312, "FPutC", d_fputc }, { -318, "UnGetC", d_ungetc },
    { -324, "FRead", d_fread }, { -330, "FWrite", d_fwrite }, { -336, "FGets", d_fgets }, { -342, "FPuts", d_fputs },
    { -354, "VFPrintf", d_vfprintf }, { -360, "Flush", d_flush }, { -366, "SetVBuf", d_setvbuf }, { -390, "ExamineFH", d_examinefh },
    { -402, "NameFromLock", d_namefromlock }, { -462, "SetIoErr", d_setioerr }, { -474, "PrintFault", d_printfault },
    { -492, "Cli", d_cli }, { -516, "SetConsoleTask", d_setconsoletask }, { -564, "GetCurrentDirName", d_getcurrentdirname }, { -576, "GetProgramName", d_getprogramname }, { -852, "ErrorOutput", d_erroroutput }, { -534, "GetArgStr", d_getargstr }, { -600, "GetProgramDir", d_getprogramdir },
    { -612, "AssignLock", d_assignlock }, { -618, "AssignLate", d_assignpath }, { -624, "AssignPath", d_assignpath }, { -630, "AssignAdd", d_assignlock },
    { -150, "LoadSeg", d_loadseg }, { -156, "UnLoadSeg", d_unloadseg }, { -756, "InternalLoadSeg", d_internalloadseg },
    { -762, "InternalUnLoadSeg", d_unloadseg },
    { -798, "ReadArgs", d_readargs }, { -822, "MatchFirst", d_matchfirst }, { -828, "MatchNext", d_matchnext }, { -834, "MatchEnd", d_matchend }, { -858, "FreeArgs", d_freeargs },
    { -870, "FilePart", d_filepart }, { -876, "PathPart", d_pathpart }, { -882, "AddPart", d_addpart },
    { -900, "SetVar", d_setvar }, { -906, "GetVar", d_getvar }, { -912, "DeleteVar", d_deletevar },
    { -948, "PutStr", d_putstr }, { -954, "VPrintf", d_vprintf },
};
const qa_libdef qa_dos_lib = { "dos.library", 51, dos_funcs, sizeof(dos_funcs) / sizeof(dos_funcs[0]), 64 };

/* a shared lock on an Amiga path (the WBStartup message's drawer) */
uint64_t qa_dos_lock_path(qa_ctx *q, const char *name)
{
    char host[QA_PATH * 2];
    struct stat st;
    if (!qa_host_path(q, name, host, sizeof(host)) || stat(host, &st)) return 0;
    return make_handle(q, NULL, host, name, S_ISDIR(st.st_mode));
}

/* the process, its CLI and the standard streams */
void qa_dos_init(qa_ctx *q)
{
    uint64_t p = qa_alloc(q, L->Process_SIZE, 1), cli = qa_alloc(q, L->CommandLineInterface_SIZE, 1);
    uint64_t in, out, err;
    q->process = p;
    q->cli = cli;
    qa_wr8(q, p + L->Process_pr_Task + L->Task_tc_Node + L->Node_ln_Type, 13);   /* NT_PROCESS */
    qa_wrptr(q, p + L->Process_pr_Task + L->Task_tc_Node + L->Node_ln_Name, qa_strdup(q, "aros86"));
    qa_wrptr(q, p + L->Process_pr_Task + L->Task_tc_SPLower, QA_STACK_TOP - QA_STACK_SIZE);
    qa_wrptr(q, p + L->Process_pr_Task + L->Task_tc_SPUpper, QA_STACK_TOP);
    qa_wr8(q, p + L->Process_pr_MsgPort + L->MsgPort_mp_Node + L->Node_ln_Type, 4);
    qa_wr8(q, p + L->Process_pr_MsgPort + L->MsgPort_mp_SigBit, 8);             /* SIGB_DOS */
    qa_wrptr(q, p + L->Process_pr_MsgPort + L->MsgPort_mp_SigTask, p);
    qa_newlist(q, p + L->Process_pr_MsgPort + L->MsgPort_mp_MsgList);
    qa_newlist(q, p + L->Process_pr_Task + L->Task_tc_MemEntry);
    qa_wr32(q, p + L->Process_pr_StackSize, QA_STACK_SIZE);
    q->sig_alloc = 0xFFFFu;
    in = make_handle(q, stdin, "", "*", 0);
    out = make_handle(q, stdout, "", "*", 0);
    err = make_handle(q, stderr, "", "*", 0);
    qa_wrptr(q, p + L->Process_pr_CIS, in);
    qa_wrptr(q, p + L->Process_pr_COS, out);
    qa_wrptr(q, p + L->Process_pr_CES, err);
    qa_wrptr(q, p + L->Process_pr_CLI, cli);                                        /* BPTR = pointer on x86 */
    qa_wrptr(q, cli + L->CommandLineInterface_cli_StandardInput, in);
    qa_wrptr(q, cli + L->CommandLineInterface_cli_CurrentInput, in);
    qa_wrptr(q, cli + L->CommandLineInterface_cli_StandardOutput, out);
    qa_wrptr(q, cli + L->CommandLineInterface_cli_CurrentOutput, out);
    qa_wr32(q, cli + L->CommandLineInterface_cli_DefaultStack, QA_STACK_SIZE / 4);
}
