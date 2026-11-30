/* QRX OS One - Linux x86-64 user-mode personality for qrx64core (qrx-x64).
 * Static and dynamically linked (PT_INTERP: ld-linux-x86-64.so.2 below ROOT) ELF64
 * programs, the SYSCALL ABI of x86-64 Linux on portable POSIX host calls (Linux host
 * for the tests, AROS posixc on the m68k/68100EC64 target, the ARMithlon hosts).
 *
 * One process, one thread for now: clone/fork return -ENOSYS, a futex wait that could
 * never be woken returns at once, signals are accepted but never delivered. */
#define _DEFAULT_SOURCE
#define _BSD_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include "qrx64linux.h"

#define L_EPERM 1
#define L_ENOENT 2
#define L_EINTR 4
#define L_EIO 5
#define L_EBADF 9
#define L_ECHILD 10
#define L_EAGAIN 11
#define L_ENOMEM 12
#define L_EACCES 13
#define L_EFAULT 14
#define L_EEXIST 17
#define L_ENOTDIR 20
#define L_EISDIR 21
#define L_EINVAL 22
#define L_EMFILE 24
#define L_ENOTTY 25
#define L_ENOSPC 28
#define L_ESPIPE 29
#define L_EPIPE 32
#define L_ERANGE 34
#define L_ENAMETOOLONG 36
#define L_ENOSYS 38
#define L_ENOTEMPTY 39
#define L_ETIMEDOUT 110

#define LX_MAXFD 256
#define LX_STACK_TOP  0x7FFFFFFFF000ull
#define LX_STACK_SIZE (8ull << 20)
#define LX_MMAP_BASE  0x7F0000000000ull
#define LX_EXEC_BIAS  0x555555554000ull
#define LX_INTERP_BIAS 0x7FFFF7DC0000ull

enum { F_FREE, F_HOST, F_DIR, F_NULL };
typedef struct { int kind, hfd, cloexec, zero; DIR *dir; char *path, *gpath; } l64file;
typedef struct l64resv { uint64_t a, b; struct l64resv *next; } l64resv;
typedef struct {
    x64cpu cpu;
    const lx64opts *o;
    l64file fd[LX_MAXFD];
    char cwd[1024], exe[1024];
    uint64_t brk_base, brk_cur, mmap_next;
    l64resv *resv;
    int exited, status;
    uint32_t umask_v;
    uint64_t tid_addr;
} l64proc;

#define NEG(e) ((uint64_t)-(int64_t)(e))
static int lerr(int e)
{
    switch (e) {
    case EPERM: return L_EPERM; case ENOENT: return L_ENOENT; case EINTR: return L_EINTR; case EBADF: return L_EBADF;
    case EAGAIN: return L_EAGAIN; case ENOMEM: return L_ENOMEM; case EACCES: return L_EACCES; case EEXIST: return L_EEXIST;
    case ENOTDIR: return L_ENOTDIR; case EISDIR: return L_EISDIR; case EINVAL: return L_EINVAL; case EMFILE: return L_EMFILE;
    case ENOSPC: return L_ENOSPC; case EPIPE: return L_EPIPE; case ERANGE: return L_ERANGE;
#ifdef ENOTTY
    case ENOTTY: return L_ENOTTY;
#endif
#ifdef ESPIPE
    case ESPIPE: return L_ESPIPE;
#endif
#ifdef ENAMETOOLONG
    case ENAMETOOLONG: return L_ENAMETOOLONG;
#endif
#ifdef ENOTEMPTY
    case ENOTEMPTY: return L_ENOTEMPTY;
#endif
    default: return L_EIO;
    }
}
#define HERR() NEG(lerr(errno))

/* ---------------------------------------------------------------- paths */
static int gstr(l64proc *p, uint64_t a, char *buf, size_t n)
{
    size_t i;
    if (!a) return 0;
    for (i = 0; i + 1 < n; i++) {
        uint8_t *h = x64_host_ptr(&p->cpu, a + i);
        if (!h) return 0;
        buf[i] = (char)*h;
        if (!buf[i]) return 1;
    }
    buf[n - 1] = 0;
    return 1;
}
static void normalize(char *out, size_t n, const char *cwd, const char *path)
{
    char tmp[2048], *seg, *save = NULL;
    size_t len = 0;
    if (path[0] == '/') snprintf(tmp, sizeof(tmp), "%s", path);
    else snprintf(tmp, sizeof(tmp), "%s/%s", cwd, path);
    out[0] = 0;
    for (seg = strtok_r(tmp, "/", &save); seg; seg = strtok_r(NULL, "/", &save)) {
        if (!strcmp(seg, ".")) continue;
        if (!strcmp(seg, "..")) { char *s = strrchr(out, '/'); if (s) { *s = 0; len = (size_t)(s - out); } continue; }
        if (len + strlen(seg) + 2 >= n) break;
        out[len++] = '/'; strcpy(out + len, seg); len += strlen(seg);
    }
    if (!out[0]) strcpy(out, "/");
}
static void guest_to_host(const lx64opts *o, const char *ab, char *h, size_t n)
{
#ifdef __AROS__
    if (o->root && o->root[0]) {
        size_t L = strlen(o->root);
        if (!ab[1]) snprintf(h, n, "%s", o->root);
        else if (o->root[L - 1] == ':' || o->root[L - 1] == '/') snprintf(h, n, "%s%s", o->root, ab + 1);
        else snprintf(h, n, "%s/%s", o->root, ab + 1);
        return;
    }
    {
        const char *v = ab + 1, *sl = strchr(v, '/');
        if (!*v) { snprintf(h, n, "SYS:"); return; }
        if (!sl) snprintf(h, n, "%s:", v);
        else snprintf(h, n, "%.*s:%s", (int)(sl - v), v, sl + 1);
    }
#else
    if (o->root && o->root[0]) snprintf(h, n, "%s%s", o->root, strcmp(ab, "/") ? ab : "/");
    else snprintf(h, n, "%s", ab);
#endif
}
static void hostpath(l64proc *p, const char *g, char *h, size_t n)
{
    char ab[1536];
    normalize(ab, sizeof(ab), p->cwd, g);
    if (!strcmp(ab, "/proc/self/exe")) normalize(ab, sizeof(ab), "/", p->exe);
    guest_to_host(p->o, ab, h, n);
}

/* ---------------------------------------------------------------- files */
static int falloc(l64proc *p, int from)
{
    int i;
    for (i = from; i < LX_MAXFD; i++) if (p->fd[i].kind == F_FREE) return i;
    return -1;
}
static l64file *fget(l64proc *p, uint64_t fd) { return fd < LX_MAXFD && p->fd[fd].kind != F_FREE ? &p->fd[fd] : NULL; }
static void fclose_(l64file *f)
{
    if (f->kind == F_HOST && f->hfd > 2) close(f->hfd);
    if (f->dir) closedir(f->dir);
    free(f->path); free(f->gpath);
    memset(f, 0, sizeof(*f));
}
static uint32_t lmode(const struct stat *st)
{
    uint32_t m = (uint32_t)st->st_mode & 07777u;
    if (S_ISDIR(st->st_mode)) m |= 0040000u;
    else if (S_ISREG(st->st_mode)) m |= 0100000u;
#ifdef S_ISLNK
    else if (S_ISLNK(st->st_mode)) m |= 0120000u;
#endif
    else if (S_ISCHR(st->st_mode)) m |= 0020000u;
#ifdef S_ISFIFO
    else if (S_ISFIFO(st->st_mode)) m |= 0010000u;
#endif
    else m |= 0100000u;
    return m;
}
static void wle(uint8_t *b, unsigned o, uint64_t v, int n) { int i; for (i = 0; i < n; i++) b[o + i] = (uint8_t)(v >> (8 * i)); }
/* struct stat of x86-64 Linux: 144 bytes */
static void put_stat(l64proc *p, uint64_t a, const struct stat *st)
{
    uint8_t b[144];
    memset(b, 0, sizeof(b));
    wle(b, 0, (uint64_t)st->st_dev, 8); wle(b, 8, (uint64_t)st->st_ino, 8); wle(b, 16, (uint64_t)st->st_nlink, 8);
    wle(b, 24, lmode(st), 4); wle(b, 28, st->st_uid, 4); wle(b, 32, st->st_gid, 4);
    wle(b, 48, (uint64_t)st->st_size, 8); wle(b, 56, 4096, 8); wle(b, 64, ((uint64_t)st->st_size + 511) / 512, 8);
    wle(b, 72, (uint64_t)(int64_t)st->st_atime, 8); wle(b, 88, (uint64_t)(int64_t)st->st_mtime, 8); wle(b, 104, (uint64_t)(int64_t)st->st_ctime, 8);
    x64_write_mem(&p->cpu, a, b, sizeof(b));
}
static void put_statx(l64proc *p, uint64_t a, const struct stat *st)
{
    uint8_t b[256];
    memset(b, 0, sizeof(b));
    wle(b, 0, 0x7FFu, 4); wle(b, 4, 4096, 4); wle(b, 16, st->st_nlink, 4); wle(b, 20, st->st_uid, 4); wle(b, 24, st->st_gid, 4);
    wle(b, 28, lmode(st), 2); wle(b, 32, (uint64_t)st->st_ino, 8); wle(b, 40, (uint64_t)st->st_size, 8);
    wle(b, 48, ((uint64_t)st->st_size + 511) / 512, 8);
    wle(b, 64, (uint64_t)(int64_t)st->st_atime, 8); wle(b, 80, (uint64_t)(int64_t)st->st_mtime, 8);
    wle(b, 96, (uint64_t)(int64_t)st->st_ctime, 8); wle(b, 112, (uint64_t)(int64_t)st->st_mtime, 8);
    wle(b, 136, (uint64_t)(st->st_dev >> 8), 4); wle(b, 140, (uint64_t)(st->st_dev & 0xFF), 4);
    x64_write_mem(&p->cpu, a, b, sizeof(b));
}
static uint64_t do_open(l64proc *p, const char *g, uint64_t fl, uint64_t mode)
{
    char hp[1600], ab[1536];
    struct stat st;
    int hfl, hf, fd;
    normalize(ab, sizeof(ab), p->cwd, g);
    fd = falloc(p, 0);
    if (fd < 0) return NEG(L_EMFILE);
    if (!strcmp(ab, "/dev/null") || !strcmp(ab, "/dev/zero")) { p->fd[fd].kind = F_NULL; p->fd[fd].zero = ab[5] == 'z'; return (uint64_t)fd; }
    if (!strcmp(ab, "/dev/tty") || !strcmp(ab, "/dev/stdout") || !strcmp(ab, "/dev/stderr") || !strcmp(ab, "/dev/stdin")) {
        p->fd[fd].kind = F_HOST; p->fd[fd].hfd = !strcmp(ab, "/dev/stdin") ? 0 : !strcmp(ab, "/dev/stderr") ? 2 : 1; return (uint64_t)fd;
    }
    hostpath(p, g, hp, sizeof(hp));
    if (stat(hp, &st) == 0 && S_ISDIR(st.st_mode)) {
        if ((fl & 3) != 0) return NEG(L_EISDIR);
        p->fd[fd].dir = opendir(hp);
        if (!p->fd[fd].dir) return HERR();
        p->fd[fd].kind = F_DIR; p->fd[fd].path = strdup(hp); p->fd[fd].gpath = strdup(ab);
    } else {
        if (fl & 0200000u) return NEG(L_ENOTDIR);                    /* O_DIRECTORY */
        hfl = (fl & 3) == 0 ? O_RDONLY : (fl & 3) == 1 ? O_WRONLY : O_RDWR;
        if (fl & 0100u) hfl |= O_CREAT;
        if (fl & 0200u) hfl |= O_EXCL;
        if (fl & 01000u) hfl |= O_TRUNC;
        if (fl & 02000u) hfl |= O_APPEND;
        hf = open(hp, hfl, (mode_t)(mode & 0777u & ~p->umask_v));
        if (hf < 0) return HERR();
        p->fd[fd].kind = F_HOST; p->fd[fd].hfd = hf;
    }
    p->fd[fd].cloexec = (fl & 02000000u) != 0;
    return (uint64_t)fd;
}
static uint64_t do_getdents64(l64proc *p, l64file *f, uint64_t buf, uint64_t cnt)
{
    uint64_t pos = 0;
    if (!f || f->kind != F_DIR) return NEG(L_ENOTDIR);
    for (;;) {
        long at = telldir(f->dir);
        struct dirent *d = readdir(f->dir);
        uint8_t b[300];
        size_t nl, rl;
        if (!d) break;
        nl = strlen(d->d_name);
        if (nl > 255) nl = 255;
        rl = (19 + nl + 1 + 7) & ~(size_t)7;
        if (pos + rl > cnt) { seekdir(f->dir, at); if (!pos) return NEG(L_EINVAL); break; }
        memset(b, 0, rl);
        wle(b, 0, (uint64_t)d->d_ino ? (uint64_t)d->d_ino : 1u, 8); wle(b, 8, (uint64_t)(pos + rl), 8); wle(b, 16, rl, 2);
#ifdef DT_DIR
        b[18] = d->d_type == DT_DIR ? 4 : d->d_type == DT_REG ? 8 : d->d_type == DT_LNK ? 10 : 0;
#endif
        memcpy(b + 19, d->d_name, nl);
        x64_write_mem(&p->cpu, buf + pos, b, rl);
        pos += rl;
    }
    return pos;
}
static uint64_t do_rw(l64proc *p, l64file *f, uint64_t buf, uint64_t n, int wr, int64_t off)
{
    uint64_t done = 0;
    if (!f) return NEG(L_EBADF);
    if (f->kind == F_DIR) return NEG(L_EISDIR);
    while (done < n) {
        uint8_t *h = x64_host_ptr(&p->cpu, buf + done);
        uint64_t k = X86_PAGE_SIZE - ((buf + done) & X86_PAGE_MASK);
        ssize_t r;
        if (!h) return done ? done : NEG(L_EFAULT);
        if (k > n - done) k = n - done;
        if (f->kind == F_NULL) { if (!wr) { if (!f->zero) return done; memset(h, 0, (size_t)k); } r = (ssize_t)k; }
        else if (off >= 0) r = wr ? pwrite(f->hfd, h, (size_t)k, (off_t)(off + (int64_t)done)) : pread(f->hfd, h, (size_t)k, (off_t)(off + (int64_t)done));
        else r = wr ? write(f->hfd, h, (size_t)k) : read(f->hfd, h, (size_t)k);
        if (r < 0) return done ? done : HERR();
        done += (uint64_t)r;
        if ((uint64_t)r < k) break;
    }
    return done;
}

/* ---------------------------------------------------------------- memory */
static int resv_hit(l64proc *p, uint64_t a, uint64_t b)
{
    l64resv *r;
    for (r = p->resv; r; r = r->next) if (a < r->b && r->a < b) return 1;
    return 0;
}
static void resv_add(l64proc *p, uint64_t a, uint64_t b)
{
    l64resv *r = (l64resv *)malloc(sizeof(*r));
    if (!r) return;
    r->a = a; r->b = b; r->next = p->resv; p->resv = r;
}
static void resv_drop(l64proc *p, uint64_t a, uint64_t b)
{
    l64resv **pp = &p->resv;
    while (*pp) {
        l64resv *r = *pp;
        if (r->a >= a && r->b <= b) { *pp = r->next; free(r); continue; }
        if (a <= r->a && b > r->a) r->a = b;
        else if (a < r->b && b >= r->b) r->b = a;
        pp = &r->next;
    }
}
static int range_free(l64proc *p, uint64_t a, uint64_t len)
{
    uint64_t x;
    if (resv_hit(p, a, a + len)) return 0;
    for (x = a; x < a + len; x += X86_PAGE_SIZE) if (x64_is_mapped(&p->cpu, x)) return 0;
    return 1;
}
/* PROT_NONE reservations (glibc, V8 and the like reserve big ranges) are bookkeeping only */
static uint64_t find_space(l64proc *p, uint64_t len)
{
    uint64_t a = p->mmap_next;
    while (a + len < LX_STACK_TOP - LX_STACK_SIZE - 0x10000000ull) {
        if (range_free(p, a, len)) { p->mmap_next = a + len; return a; }
        a += X86_PAGE_SIZE * 16;
    }
    for (a = LX_MMAP_BASE; a + len < p->mmap_next; a += X86_PAGE_SIZE * 16) if (range_free(p, a, len)) return a;
    return 0;
}
static uint64_t do_mmap(l64proc *p, uint64_t addr, uint64_t len, uint64_t prot, uint64_t flags, int64_t fd, uint64_t off)
{
    uint64_t a;
    len = (len + X86_PAGE_MASK) & ~(uint64_t)X86_PAGE_MASK;
    if (!len) return NEG(L_EINVAL);
    if (flags & 0x10) {                                            /* MAP_FIXED */
        if (addr & X86_PAGE_MASK) return NEG(L_EINVAL);
        a = addr;
        x64_unmap(&p->cpu, a, len); resv_drop(p, a, a + len);
    } else if (addr && !(addr & X86_PAGE_MASK) && range_free(p, addr, len)) a = addr;
    else if (!(a = find_space(p, len))) return NEG(L_ENOMEM);
    if (!(prot & 7)) { resv_add(p, a, a + len); return a; }
    if (!x64_map(&p->cpu, a, len, (prot & 2) != 0)) return NEG(L_ENOMEM);
    if (!(flags & 0x20) && fd >= 0) {                              /* file: a private copy */
        l64file *f = fget(p, (uint64_t)fd);
        uint64_t done = 0;
        if (!f || f->kind != F_HOST) return NEG(L_EBADF);
        while (done < len) {
            uint8_t *h = x64_host_ptr(&p->cpu, a + done);
            ssize_t r = pread(f->hfd, h, X86_PAGE_SIZE, (off_t)(off + done));
            if (r <= 0) break;
            done += (uint64_t)r;
            if (r < (ssize_t)X86_PAGE_SIZE) break;
        }
    }
    return a;
}

/* ---------------------------------------------------------------- ELF */
typedef struct { uint64_t entry, phdr, phnum, base, end; } l64image;
static uint16_t le16(const uint8_t *b) { return (uint16_t)(b[0] | (b[1] << 8)); }
static uint32_t le32(const uint8_t *b) { return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24); }
static uint64_t le64(const uint8_t *b) { return (uint64_t)le32(b) | ((uint64_t)le32(b + 4) << 32); }
static uint8_t *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    uint8_t *b = NULL;
    long L;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) == 0 && (L = ftell(f)) > 0 && fseek(f, 0, SEEK_SET) == 0 && (b = (uint8_t *)malloc((size_t)L))) {
        if (fread(b, 1, (size_t)L, f) != (size_t)L) { free(b); b = NULL; } else *n = (size_t)L;
    }
    fclose(f);
    return b;
}
static const char *load_elf(l64proc *p, const uint8_t *b, size_t n, uint64_t bias_dyn, l64image *im, char *interp, size_t in)
{
    uint64_t phoff, bias = 0, lo = ~0ull, hi = 0;
    unsigned phnum, phent, i;
    if (n < 64 || memcmp(b, "\177ELF", 4) || b[4] != 2 || b[5] != 1) return "not an ELF64 little-endian file";
    if (le16(b + 18) != 62) return "not an x86-64 ELF (e_machine)";
    if (le16(b + 16) == 3) bias = bias_dyn; else if (le16(b + 16) != 2) return "not an executable";
    phoff = le64(b + 32); phent = le16(b + 54); phnum = le16(b + 56);
    if (phoff + (uint64_t)phent * phnum > n) return "bad program headers";
    if (interp) interp[0] = 0;
    for (i = 0; i < phnum; i++) {
        const uint8_t *ph = b + phoff + (uint64_t)i * phent;
        uint32_t type = le32(ph), fl = le32(ph + 4);
        uint64_t off = le64(ph + 8), va = le64(ph + 16) + bias, fsz = le64(ph + 32), msz = le64(ph + 40);
        if (type == 3 && interp) {
            if (off + fsz > n || fsz >= in) return "bad PT_INTERP";
            memcpy(interp, b + off, (size_t)fsz); interp[fsz] = 0;
        }
        if (type != 1) continue;
        if (off + fsz > n || fsz > msz) return "bad PT_LOAD";
        if (!x64_map(&p->cpu, va & ~(uint64_t)X86_PAGE_MASK, msz + (va & X86_PAGE_MASK), (fl & 2) != 0)) return "out of memory";
        x64_write_mem(&p->cpu, va, b + off, fsz);
        if (va < lo) lo = va;
        if (va + msz > hi) hi = va + msz;
    }
    im->entry = le64(b + 24) + bias;
    im->phdr = 0; im->phnum = phnum; im->base = bias;
    for (i = 0; i < phnum; i++) {
        const uint8_t *ph = b + phoff + (uint64_t)i * phent;
        if (le32(ph) == 6) im->phdr = le64(ph + 16) + bias;           /* PT_PHDR */
    }
    if (!im->phdr && lo != ~0ull) im->phdr = lo + phoff;
    im->end = (hi + X86_PAGE_MASK) & ~(uint64_t)X86_PAGE_MASK;
    return NULL;
}

static int sys_hook(x64cpu *c);

static const char *exec_image(l64proc *p, const char *gpath, int argc, char **argv, char **envp)
{
    char hp[1600], interp[512], ihp[1600];
    size_t n = 0, ni = 0;
    uint8_t *b, *bi = NULL;
    l64image im, ii;
    const char *err;
    uint64_t sp, entry, ainfo[64], rnd, execfn;
    int envc = 0, i, k = 0;
    uint64_t *av, *ev;
    hostpath(p, gpath, hp, sizeof(hp));
    if (!(b = slurp(hp, &n))) return "cannot read program";
    normalize(p->exe, sizeof(p->exe), p->cwd, gpath);
    if ((err = load_elf(p, b, n, LX_EXEC_BIAS, &im, interp, sizeof(interp)))) { free(b); return err; }
    free(b);
    entry = im.entry;
    memset(&ii, 0, sizeof(ii));
    if (interp[0]) {
        hostpath(p, interp, ihp, sizeof(ihp));
        if (!(bi = slurp(ihp, &ni))) return "cannot read the program interpreter (ld-linux-x86-64.so.2) below ROOT";
        if ((err = load_elf(p, bi, ni, LX_INTERP_BIAS, &ii, NULL, 0))) { free(bi); return err; }
        free(bi);
        entry = ii.entry;
    }
    p->brk_base = p->brk_cur = im.end + X86_PAGE_SIZE * 16;
    p->mmap_next = LX_MMAP_BASE;
    if (!x64_map(&p->cpu, LX_STACK_TOP - LX_STACK_SIZE, LX_STACK_SIZE, 1)) return "out of memory (stack)";
    /* strings, then the vectors */
    sp = LX_STACK_TOP - 64;
    av = (uint64_t *)calloc((size_t)argc + 1, sizeof(*av));
    while (envp && envp[envc]) envc++;
    ev = (uint64_t *)calloc((size_t)envc + 1, sizeof(*ev));
    if (!av || !ev) { free(av); free(ev); return "out of memory"; }
    for (i = 0; i < argc; i++) { size_t L = strlen(argv[i]) + 1; sp -= L; x64_write_mem(&p->cpu, sp, argv[i], L); av[i] = sp; }
    for (i = 0; i < envc; i++) { size_t L = strlen(envp[i]) + 1; sp -= L; x64_write_mem(&p->cpu, sp, envp[i], L); ev[i] = sp; }
    sp -= strlen(p->exe) + 1; x64_write_mem(&p->cpu, sp, p->exe, strlen(p->exe) + 1); execfn = sp;
    sp -= 7; x64_write_mem(&p->cpu, sp, "x86_64", 7);
    { uint64_t plat = sp; uint8_t r16[16]; for (i = 0; i < 16; i++) r16[i] = (uint8_t)(rand() ^ (i * 77));
      sp -= 16; x64_write_mem(&p->cpu, sp, r16, 16); rnd = sp;
#define AUX(t, v) do { ainfo[k++] = (t); ainfo[k++] = (v); } while (0)
      AUX(3, im.phdr); AUX(4, 56); AUX(5, im.phnum); AUX(6, X86_PAGE_SIZE); AUX(7, ii.base); AUX(8, 0); AUX(9, im.entry);
      AUX(11, 1000); AUX(12, 1000); AUX(13, 1000); AUX(14, 1000); AUX(16, 0x07888111u); AUX(17, 100);
      AUX(15, plat); AUX(23, 0); AUX(25, rnd); AUX(31, execfn); AUX(51, 2048); AUX(0, 0); }
    sp &= ~15ull;
    if (((uint64_t)(1 + argc + 1 + envc + 1 + k) & 1)) sp -= 8;      /* rsp 16-byte aligned at entry */
    sp -= (uint64_t)k * 8; for (i = 0; i < k; i++) x64_wr64(&p->cpu, sp + (uint64_t)i * 8, ainfo[i]);
    sp -= 8; x64_wr64(&p->cpu, sp, 0);
    for (i = envc - 1; i >= 0; i--) { sp -= 8; x64_wr64(&p->cpu, sp, ev[i]); }
    sp -= 8; x64_wr64(&p->cpu, sp, 0);
    for (i = argc - 1; i >= 0; i--) { sp -= 8; x64_wr64(&p->cpu, sp, av[i]); }
    sp -= 8; x64_wr64(&p->cpu, sp, (uint64_t)argc);
    free(av); free(ev);
    p->cpu.r[X64_RSP] = sp;
    p->cpu.eip = entry;
    p->cpu.syscall_hook = sys_hook;
    p->cpu.user = p;
    return NULL;
}

/* ---------------------------------------------------------------- system calls */
static uint64_t now_ns(int mono)
{
    struct timespec ts;
#ifdef CLOCK_MONOTONIC
    if (clock_gettime(mono ? CLOCK_MONOTONIC : CLOCK_REALTIME, &ts) == 0) return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
    { struct timeval tv; gettimeofday(&tv, NULL); (void)mono; return (uint64_t)tv.tv_sec * 1000000000ull + (uint64_t)tv.tv_usec * 1000u; }
}
static uint64_t do_stat_path(l64proc *p, uint64_t pa, uint64_t buf, int follow, int statx)
{
    char g[1024], hp[1600];
    struct stat st;
    int r;
    if (!gstr(p, pa, g, sizeof g)) return NEG(L_EFAULT);
    hostpath(p, g, hp, sizeof hp);
#ifdef S_ISLNK
    r = follow ? stat(hp, &st) : lstat(hp, &st);
#else
    (void)follow; r = stat(hp, &st);
#endif
    if (r) return HERR();
    if (statx) put_statx(p, buf, &st); else put_stat(p, buf, &st);
    return 0;
}
static uint64_t do_fstat(l64proc *p, uint64_t fd, uint64_t buf, int statx)
{
    l64file *f = fget(p, fd);
    struct stat st;
    if (!f) return NEG(L_EBADF);
    memset(&st, 0, sizeof st);
    if (f->kind == F_NULL) st.st_mode = S_IFCHR | 0666;
    else if (f->kind == F_DIR) { if (stat(f->path, &st)) return HERR(); }
    else if (fstat(f->hfd, &st)) return HERR();
    if (statx) put_statx(p, buf, &st); else put_stat(p, buf, &st);
    return 0;
}
#define AT_FDCWD_L ((uint64_t)(int64_t)-100)
/* the guest path of an *at() call: relative paths are relative to dirfd's directory */
static uint64_t at_path(l64proc *p, uint64_t dirfd, uint64_t pa, char *out, size_t n)
{
    char g[1024];
    l64file *f;
    if (!gstr(p, pa, g, sizeof g)) return NEG(L_EFAULT);
    if (g[0] == '/' || dirfd == AT_FDCWD_L) { snprintf(out, n, "%s", g); return 0; }
    f = fget(p, dirfd);
    if (!f) return NEG(L_EBADF);
    if (f->kind != F_DIR || !f->gpath) return NEG(L_ENOTDIR);
    if (!g[0]) snprintf(out, n, "%s", f->gpath);
    else snprintf(out, n, "%s/%s", f->gpath, g);
    return 0;
}
/* stat of a guest path given as a string */
static uint64_t stat_g(l64proc *p, const char *g, uint64_t buf, int follow, int statx)
{
    char hp[1600];
    struct stat st;
    int r;
    hostpath(p, g, hp, sizeof hp);
#ifdef S_ISLNK
    r = follow ? stat(hp, &st) : lstat(hp, &st);
#else
    (void)follow; r = stat(hp, &st);
#endif
    if (r) return HERR();
    if (statx) put_statx(p, buf, &st); else put_stat(p, buf, &st);
    return 0;
}

static uint64_t syscall_dispatch(l64proc *p, uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6)
{
    x64cpu *c = &p->cpu;
    char g[1024], hp[1600];
    switch (nr) {
    case 0: return do_rw(p, fget(p, a1), a2, a3, 0, -1);
    case 1: return do_rw(p, fget(p, a1), a2, a3, 1, -1);
    case 17: return do_rw(p, fget(p, a1), a2, a3, 0, (int64_t)a4);
    case 18: return do_rw(p, fget(p, a1), a2, a3, 1, (int64_t)a4);
    case 19: case 20: {                                          /* readv / writev */
        uint64_t i, tot = 0;
        for (i = 0; i < a3; i++) {
            uint64_t base = x64_rd64(c, a2 + i * 16), len = x64_rd64(c, a2 + i * 16 + 8), r;
            if (!len) continue;
            r = do_rw(p, fget(p, a1), base, len, nr == 20, -1);
            if ((int64_t)r < 0) return tot ? tot : r;
            tot += r;
            if (r < len) break;
        }
        return tot; }
    case 2: if (!gstr(p, a1, g, sizeof g)) return NEG(L_EFAULT); return do_open(p, g, a2, a3);
    case 257: { uint64_t e = at_path(p, a1, a2, g, sizeof g); if (e) return e; return do_open(p, g, a3, a4); }
    case 3: { l64file *f = fget(p, a1); if (!f) return NEG(L_EBADF); fclose_(f); return 0; }
    case 4: return do_stat_path(p, a1, a2, 1, 0);
    case 6: return do_stat_path(p, a1, a2, 0, 0);
    case 5: return do_fstat(p, a1, a2, 0);
    case 262: case 332: {                                        /* newfstatat / statx */
        uint64_t fl = nr == 262 ? a4 : a3, buf = nr == 262 ? a3 : a5, e;
        char t[2];
        if ((fl & 0x1000) && gstr(p, a2, t, sizeof t) && !t[0]) {
            if (a1 == AT_FDCWD_L) return stat_g(p, p->cwd, buf, 1, nr == 332);
            return do_fstat(p, a1, buf, nr == 332);
        }
        if ((e = at_path(p, a1, a2, g, sizeof g))) return e;
        return stat_g(p, g, buf, !(fl & 0x100), nr == 332); }
    case 8: { l64file *f = fget(p, a1); off_t r; if (!f) return NEG(L_EBADF); if (f->kind != F_HOST) return 0;
        r = lseek(f->hfd, (off_t)(int64_t)a2, a3 == 0 ? SEEK_SET : a3 == 1 ? SEEK_CUR : SEEK_END); return r < 0 ? HERR() : (uint64_t)r; }
    case 9: return do_mmap(p, a1, a2, a3, a4, (int64_t)a5, a6);
    case 10: {                                                   /* mprotect */
        uint64_t len = (a2 + X86_PAGE_MASK) & ~(uint64_t)X86_PAGE_MASK, x;
        if (a3 & 7) {
            for (x = a1; x < a1 + len; x += X86_PAGE_SIZE) if (!x64_is_mapped(c, x)) x64_map(c, x, X86_PAGE_SIZE, 0);
            resv_drop(p, a1, a1 + len);
        }
        x64_protect(c, a1, len, (a3 & 2) != 0);
        return 0; }
    case 11: x64_unmap(c, a1, (a2 + X86_PAGE_MASK) & ~(uint64_t)X86_PAGE_MASK); resv_drop(p, a1, a1 + a2); return 0;
    case 25: return NEG(L_ENOMEM);                               /* mremap: glibc falls back to malloc+copy */
    case 12:                                                     /* brk */
        if (a1 > p->brk_cur && a1 < p->brk_base + (1ull << 32)) {
            uint64_t from = (p->brk_cur + X86_PAGE_MASK) & ~(uint64_t)X86_PAGE_MASK, to = (a1 + X86_PAGE_MASK) & ~(uint64_t)X86_PAGE_MASK;
            if (to > from && !x64_map(c, from, to - from, 1)) return p->brk_cur;
            p->brk_cur = a1;
        } else if (a1 >= p->brk_base && a1 <= p->brk_cur) p->brk_cur = a1;
        return p->brk_cur;
    case 13: if (a3) { uint8_t z[32]; memset(z, 0, sizeof z); x64_write_mem(c, a3, z, sizeof z); } return 0;   /* rt_sigaction */
    case 14: if (a3) { uint8_t z[8]; memset(z, 0, 8); x64_write_mem(c, a3, z, 8); } return 0;              /* rt_sigprocmask */
    case 131: return 0;                                          /* sigaltstack */
    case 16: {                                                   /* ioctl */
        l64file *f = fget(p, a1);
        if (!f) return NEG(L_EBADF);
        if (f->kind != F_HOST || !isatty(f->hfd)) return NEG(L_ENOTTY);
        if (a2 == 0x5401) { uint8_t t[60]; memset(t, 0, sizeof t); wle(t, 0, 0x500, 4); wle(t, 4, 5, 4); wle(t, 8, 0xBF, 4); wle(t, 12, 0x8A3B, 4); x64_write_mem(c, a3, t, sizeof t); return 0; }
        if (a2 == 0x5413) { uint8_t w[8] = { 24, 0, 80, 0, 0, 0, 0, 0 }; x64_write_mem(c, a3, w, 8); return 0; }
        return NEG(L_EINVAL); }
    case 21: case 269: case 439: {                               /* access / faccessat(2) */
        uint64_t e = nr == 21 ? at_path(p, AT_FDCWD_L, a1, g, sizeof g) : at_path(p, a1, a2, g, sizeof g);
        if (e) return e;
        hostpath(p, g, hp, sizeof hp);
        return access(hp, (int)((nr == 21 ? a2 : a3) & 7)) ? HERR() : 0; }
    case 32: case 33: case 292: {                                /* dup / dup2 / dup3 */
        l64file *f = fget(p, a1);
        int nfd;
        if (!f) return NEG(L_EBADF);
        if (nr == 32) { nfd = falloc(p, 0); if (nfd < 0) return NEG(L_EMFILE); }
        else { if (a2 >= LX_MAXFD) return NEG(L_EBADF); if (a1 == a2) return a2; nfd = (int)a2; if (p->fd[nfd].kind) fclose_(&p->fd[nfd]); }
        p->fd[nfd] = *f;
        if (f->kind == F_HOST) p->fd[nfd].hfd = f->hfd > 2 ? dup(f->hfd) : f->hfd;
        if (f->kind == F_DIR) { p->fd[nfd].dir = opendir(f->path); p->fd[nfd].path = strdup(f->path); p->fd[nfd].gpath = strdup(f->gpath); }
        p->fd[nfd].cloexec = nr == 292 && (a3 & 02000000u);
        return (uint64_t)nfd; }
    case 72: {                                                   /* fcntl */
        l64file *f = fget(p, a1);
        if (!f) return NEG(L_EBADF);
        switch (a2) {
        case 0: case 1030: { int nfd = falloc(p, (int)a3); if (nfd < 0) return NEG(L_EMFILE);
            p->fd[nfd] = *f; if (f->kind == F_HOST) p->fd[nfd].hfd = f->hfd > 2 ? dup(f->hfd) : f->hfd;
            if (f->kind == F_DIR) { p->fd[nfd].dir = opendir(f->path); p->fd[nfd].path = strdup(f->path); p->fd[nfd].gpath = strdup(f->gpath); }
            p->fd[nfd].cloexec = a2 == 1030; return (uint64_t)nfd; }
        case 1: return (uint64_t)f->cloexec;
        case 2: f->cloexec = (int)(a3 & 1); return 0;
        case 3: return f->kind == F_DIR ? 0200000u : 2u;
        default: return 0;
        } }
    case 78: case 217: return do_getdents64(p, fget(p, a1), a2, a3);  /* getdents (glibc uses 64) */
    case 79: { size_t L = strlen(p->cwd) + 1; if (L > a2) return NEG(L_ERANGE); x64_write_mem(c, a1, p->cwd, L); return L; }
    case 80: { char ab[1024]; struct stat st;
        if (!gstr(p, a1, g, sizeof g)) return NEG(L_EFAULT);
        hostpath(p, g, hp, sizeof hp);
        if (stat(hp, &st) || !S_ISDIR(st.st_mode)) return NEG(L_ENOENT);
        normalize(ab, sizeof ab, p->cwd, g); snprintf(p->cwd, sizeof p->cwd, "%s", ab); return 0; }
    case 89: case 267: {                                         /* readlink(at) */
        uint64_t buf = nr == 89 ? a2 : a3, sz = nr == 89 ? a3 : a4, e;
        if ((e = nr == 89 ? at_path(p, AT_FDCWD_L, a1, g, sizeof g) : at_path(p, a1, a2, g, sizeof g))) return e;
        if (!strcmp(g, "/proc/self/exe")) { size_t L = strlen(p->exe); if (L > sz) L = (size_t)sz; x64_write_mem(c, buf, p->exe, L); return L; }
        return NEG(L_EINVAL); }
    case 63: {                                                   /* uname */
        static const char *f[6] = { "Linux", "qrx", "6.1.0-qrx64", "#1 QRX OS One", "x86_64", "(none)" };
        uint8_t b[390]; int i;
        memset(b, 0, sizeof b);
        for (i = 0; i < 6; i++) memcpy(b + i * 65, f[i], strlen(f[i]));
        x64_write_mem(c, a1, b, sizeof b); return 0; }
    case 96: { uint64_t t = now_ns(0); if (a1) { x64_wr64(c, a1, t / 1000000000u); x64_wr64(c, a1 + 8, (t % 1000000000u) / 1000u); } return 0; }
    case 201: { uint64_t t = now_ns(0) / 1000000000u; if (a1) x64_wr64(c, a1, t); return t; }
    case 228: { uint64_t t = now_ns(a1 != 0 && a1 != 5); x64_wr64(c, a2, t / 1000000000u); x64_wr64(c, a2 + 8, t % 1000000000u); return 0; }
    case 229: x64_wr64(c, a2, 0); x64_wr64(c, a2 + 8, 1); return 0;   /* clock_getres */
    case 35: case 230: {                                         /* nanosleep / clock_nanosleep */
        uint64_t ts = nr == 35 ? a1 : a3, s = x64_rd64(c, ts), ns = x64_rd64(c, ts + 8);
        if (nr == 230 && (a2 & 1)) { uint64_t now = now_ns(a1 != 0); uint64_t t = s * 1000000000ull + ns; if (t <= now) return 0; t -= now; s = t / 1000000000u; ns = t % 1000000000u; }
        if (s > 100000) s = 100000;
        { struct timespec q; q.tv_sec = (time_t)s; q.tv_nsec = (long)ns; nanosleep(&q, NULL); }
        return 0; }
    case 97: case 302: {                                         /* getrlimit / prlimit64 */
        uint64_t out = nr == 97 ? a2 : a4, res = nr == 97 ? a1 : a2;
        if (out) { uint64_t cur = res == 3 ? LX_STACK_SIZE : ~0ull; x64_wr64(c, out, cur); x64_wr64(c, out + 8, res == 3 ? LX_STACK_SIZE : ~0ull); }
        return 0; }
    case 98: { uint8_t z[144]; memset(z, 0, sizeof z); x64_write_mem(c, a2, z, sizeof z); return 0; }   /* getrusage */
    case 99: { uint8_t z[112]; memset(z, 0, sizeof z); wle(z, 32, 1ull << 31, 8); wle(z, 104, 1, 4); x64_write_mem(c, a1, z, sizeof z); return 0; }  /* sysinfo */
    case 102: case 104: case 107: case 108: return 1000;
    case 39: case 186: return 4242;
    case 110: return 1;
    case 95: { uint64_t o = p->umask_v; p->umask_v = (uint32_t)(a1 & 0777); return o; }
    case 24: return 0;                                           /* sched_yield */
    case 28: return 0;                                           /* madvise */
    case 204: if (a2 >= 8) { x64_wr64(c, a3, 1); return 8; } return NEG(L_EINVAL);   /* sched_getaffinity: one CPU */
    case 158:                                                    /* arch_prctl */
        if (a1 == 0x1002) { c->fs_base = a2; c->tlb_rtag[0] = c->tlb_rtag[0]; return 0; }
        if (a1 == 0x1001) { c->gs_base = a2; return 0; }
        if (a1 == 0x1003) { x64_wr64(c, a2, c->fs_base); return 0; }
        if (a1 == 0x1004) { x64_wr64(c, a2, c->gs_base); return 0; }
        return NEG(L_EINVAL);
    case 218: p->tid_addr = a1; return 4242;                     /* set_tid_address */
    case 273: return 0;                                          /* set_robust_list */
    case 334: return NEG(L_ENOSYS);                              /* rseq */
    case 202: {                                                  /* futex, one thread */
        unsigned op = (unsigned)a2 & 0x7F;
        if (op == 0 || op == 9) return x64_rd32(c, a1) != (uint32_t)a3 ? NEG(L_EAGAIN) : NEG(L_ETIMEDOUT);
        return 0; }
    case 318: {                                                  /* getrandom */
        uint64_t i; for (i = 0; i < a2; i++) { uint8_t v = (uint8_t)(rand() >> 7); x64_write_mem(c, a1 + i, &v, 1); } return a2; }
    case 60: case 231:
        p->exited = 1; p->status = (int)(a1 & 0xFF); c->stop = 1; return 0;
    case 56: case 57: case 58: case 435:                         /* clone fork vfork clone3: next step */
        return NEG(L_ENOSYS);
    case 87: if (!gstr(p, a1, g, sizeof g)) return NEG(L_EFAULT); hostpath(p, g, hp, sizeof hp); return unlink(hp) ? HERR() : 0;
    case 258: { uint64_t e = at_path(p, a1, a2, g, sizeof g); if (e) return e; hostpath(p, g, hp, sizeof hp); return mkdir(hp, (mode_t)(a3 & 0777)) ? HERR() : 0; }
    case 264: case 316: { char g2[1024], hp2[1600]; uint64_t e;
        if ((e = at_path(p, a1, a2, g, sizeof g)) || (e = at_path(p, a3, a4, g2, sizeof g2))) return e;
        hostpath(p, g, hp, sizeof hp); hostpath(p, g2, hp2, sizeof hp2); return rename(hp, hp2) ? HERR() : 0; }
    case 268: case 90: return 0;                                 /* fchmodat / chmod: accepted */
    case 263: { uint64_t e = at_path(p, a1, a2, g, sizeof g); if (e) return e; } hostpath(p, g, hp, sizeof hp); return ((a3 & 0x200) ? rmdir(hp) : unlink(hp)) ? HERR() : 0;
    case 83: if (!gstr(p, a1, g, sizeof g)) return NEG(L_EFAULT); hostpath(p, g, hp, sizeof hp); return mkdir(hp, (mode_t)(a2 & 0777)) ? HERR() : 0;
    case 84: if (!gstr(p, a1, g, sizeof g)) return NEG(L_EFAULT); hostpath(p, g, hp, sizeof hp); return rmdir(hp) ? HERR() : 0;
    case 82: { char g2[1024], hp2[1600];
        if (!gstr(p, a1, g, sizeof g) || !gstr(p, a2, g2, sizeof g2)) return NEG(L_EFAULT);
        hostpath(p, g, hp, sizeof hp); hostpath(p, g2, hp2, sizeof hp2); return rename(hp, hp2) ? HERR() : 0; }
    case 77: { l64file *f = fget(p, a1); if (!f || f->kind != F_HOST) return NEG(L_EBADF); return ftruncate(f->hfd, (off_t)a2) ? HERR() : 0; }
    case 74: case 75: return 0;                                  /* fsync, fdatasync */
    case 22: case 293: {                                         /* pipe / pipe2: a host pipe (self-pipes, one process) */
        int h[2], a, b;
        a = falloc(p, 0); if (a < 0) return NEG(L_EMFILE);
        p->fd[a].kind = F_NULL;                                  /* hold the slot */
        b = falloc(p, 0); p->fd[a].kind = F_FREE;
        if (b < 0) return NEG(L_EMFILE);
        if (pipe(h)) return HERR();
        p->fd[a].kind = F_HOST; p->fd[a].hfd = h[0]; p->fd[b].kind = F_HOST; p->fd[b].hfd = h[1];
        p->fd[a].cloexec = p->fd[b].cloexec = nr == 293 && (a2 & 02000000u);
        x64_wr32(c, a1, (uint32_t)a); x64_wr32(c, a1 + 4, (uint32_t)b);
        return 0; }
    case 7: {                                                    /* poll: everything ready */
        uint64_t i; for (i = 0; i < a2; i++) { uint16_t ev = (uint16_t)x64_rd32(c, a1 + i * 8 + 4); x64_write_mem(c, a1 + i * 8 + 6, &ev, 2); }
        return a2; }
    default:
        if (p->o->trace) fprintf(stderr, "[qrx-x64] unimplemented syscall %llu\n", (unsigned long long)nr);
        return NEG(L_ENOSYS);
    }
}
static int sys_hook(x64cpu *c)
{
    l64proc *p = (l64proc *)c->user;
    uint64_t nr = c->r[X64_RAX], r;
    r = syscall_dispatch(p, nr, c->r[X64_RDI], c->r[X64_RSI], c->r[X64_RDX], c->r[X64_R10], c->r[X64_R8], c->r[X64_R9]);
    if (p->o->trace) fprintf(stderr, "[qrx-x64] syscall %llu(%llx, %llx, %llx) = %lld\n", (unsigned long long)nr,
                             (unsigned long long)c->r[X64_RDI], (unsigned long long)c->r[X64_RSI], (unsigned long long)c->r[X64_RDX], (long long)r);
    c->r[X64_RAX] = r;
    return 1;
}

int lx64_run(const lx64opts *o, const char *path, int argc, char **argv, char **envp)
{
    l64proc *p = (l64proc *)calloc(1, sizeof(*p));
    const char *err;
    int f, status;
    if (!p) return 127;
    x64_init(&p->cpu);
    p->o = o;
    p->umask_v = 022;
    strcpy(p->cwd, "/");
    {
        char h[1024];
        if (getcwd(h, sizeof h) && !(o->root && o->root[0])) snprintf(p->cwd, sizeof p->cwd, "%s", h);
    }
    p->fd[0].kind = p->fd[1].kind = p->fd[2].kind = F_HOST;
    p->fd[0].hfd = 0; p->fd[1].hfd = 1; p->fd[2].hfd = 2;
    if ((err = exec_image(p, path, argc, argv, envp))) { fprintf(stderr, "qrx-x64: %s: %s\n", path, err); x64_free(&p->cpu); free(p); return 127; }
    p->cpu.budget = o->budget;
    f = x64_run(&p->cpu, ~0ull);
    if (!p->exited) {
        char buf[512];
        x64_describe_fault(&p->cpu, buf, sizeof buf);
        fprintf(stderr, "qrx-x64: %s: %s\n", path, buf);
        status = 139;
    } else status = p->status;
    (void)f;
    fflush(stdout);
    for (f = 3; f < LX_MAXFD; f++) if (p->fd[f].kind) fclose_(&p->fd[f]);
    x64_free(&p->cpu);
    free(p);
    return status;
}
