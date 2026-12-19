/* QRXDarwin: libSystem (libc, libm, pthread basics, dyld and keymgr entries) natively on the host.
 * Arguments and results follow the Darwin PowerPC ABI (qd_arg / qd_ret); structures in PowerPC
 * memory are big-endian and use Darwin's layouts (stat, FILE, tm, ...). */
#define _GNU_SOURCE
#include "qd.h"
#include "qd_objc.h"

#include <ctype.h>
#include <dirent.h>
#include <sys/file.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <signal.h>

#define A(i) qd_arg(q, i)
#define S(i) qd_str(q, A(i))
#define P(i) ((void *)qd_ptr(q, A(i)))
#define RET(v) qd_ret(q, (uint32_t)(v))

/* ---- errno: Linux -> Darwin ---- */
static int darwin_errno(int e)
{
    if (e <= 34)
        return e == EAGAIN ? 35 : e == EDEADLK ? 11 : e;
    switch (e) {
    case ENAMETOOLONG: return 63;
    case ENOTEMPTY: return 66;
    case ELOOP: return 62;
    case ENOSYS: return 78;
    case ENOTSUP: return 45;
    case ETIMEDOUT: return 60;
    case ECONNREFUSED: return 61;
    case EINPROGRESS: return 36;
    case EALREADY: return 37;
    case ENOTSOCK: return 38;
    case EADDRINUSE: return 48;
    case ECONNRESET: return 54;
    case ENOTCONN: return 57;
    case EOVERFLOW: return 84;
    case EILSEQ: return 92;
    default: return e;
    }
}

static void fail(qd_t *q)
{
    qd_set_errno(q, darwin_errno(errno));
}

/* ---- the heap: size classes for small blocks, pages for large ones; bookkeeping on the host ---- */
static uint8_t *pagemap;              /* one byte per 4 KB page in [QD_MMAP_LO, QD_MMAP_HI): used */
static uint32_t page_hint;
#define NPAGES ((QD_MMAP_HI - QD_MMAP_LO) >> 12)

uint32_t qd_vm_alloc(qd_t *q, uint32_t size)
{
    uint32_t n = (size + 4095) >> 12, run = 0, i, start;
    if (!pagemap)
        pagemap = calloc(NPAGES, 1);
    if (!n)
        n = 1;
    for (int pass = 0; pass < 2; pass++) {
        start = pass ? 0 : page_hint;
        run = 0;
        for (i = start; i < NPAGES; i++) {
            run = pagemap[i] ? 0 : run + 1;
            if (run == n) {
                uint32_t first = i + 1 - n;
                memset(pagemap + first, 1, n);
                page_hint = i + 1;
                uint32_t a = QD_MMAP_LO + (first << 12);
                memset(qd_ptr(q, a), 0, (size_t)n << 12);
                return a;
            }
        }
    }
    return 0;
}

/* pages at a given address (mmap and vm_allocate with an address): 0 if the range is taken,
 * unless fixed, which replaces what is there */
uint32_t qd_vm_alloc_at(qd_t *q, uint32_t addr, uint32_t size, int fixed)
{
    uint32_t n = (size + 4095) >> 12;
    if (!pagemap)
        pagemap = calloc(NPAGES, 1);
    if (!n || (addr & 4095) || addr < QD_MMAP_LO || addr >= QD_MMAP_HI || n > (QD_MMAP_HI - addr) >> 12)
        return 0;
    uint32_t first = (addr - QD_MMAP_LO) >> 12;
    if (!fixed)
        for (uint32_t i = 0; i < n; i++)
            if (pagemap[first + i]) return 0;
    memset(pagemap + first, 1, n);
    memset(qd_ptr(q, addr), 0, (size_t)n << 12);
    return addr;
}

void qd_vm_free(qd_t *q, uint32_t addr, uint32_t size)
{
    if (addr < QD_MMAP_LO || addr >= QD_MMAP_HI)
        return;
    uint32_t first = (addr - QD_MMAP_LO) >> 12, n = (size + 4095) >> 12;
    memset(pagemap + first, 0, n);
    /* give the memory back to the host */
    madvise(qd_ptr(q, addr), (size_t)n << 12, MADV_DONTNEED);
    if (first < page_hint)
        page_hint = first;
}

/* small blocks: 16-byte header (size, class) in front, 16-byte aligned; classes of 16 up to 32 KB */
#define NCLASS 40
static uint32_t class_size[NCLASS];
static uint32_t *freelist[NCLASS];
static uint32_t nfree[NCLASS], capfree[NCLASS];
static uint32_t arena_cur, arena_end;

static int size_class(uint32_t n)
{
    if (!class_size[0]) {
        uint32_t s = 16;
        for (int i = 0; i < NCLASS; i++) {
            class_size[i] = s;
            s = s < 128 ? s + 16 : (s + s / 4 + 15) & ~15u;
        }
    }
    for (int i = 0; i < NCLASS; i++)
        if (class_size[i] >= n)
            return i;
    return -1;
}

static uint32_t heap_watch = 1;     /* QRX_DARWIN_WATCH: allocations covering that address are reported */
static void watch_block(qd_t *q, const char *what, uint32_t a, uint32_t size)
{
    if (heap_watch == 1) heap_watch = getenv("QRX_DARWIN_WATCH") ? (uint32_t)strtoul(getenv("QRX_DARWIN_WATCH"), NULL, 16) : 0;
    if (heap_watch && a && heap_watch >= a && heap_watch < a + size)
        fprintf(stderr, "qrx-darwin: watch: %s %08x size %u (lr %08x)\n", what, a, size, q->p.cpu.lr);
}
static uint32_t malloc_inner(qd_t *q, uint32_t size);
uint32_t qd_malloc(qd_t *q, uint32_t size)
{
    uint32_t a = malloc_inner(q, size);
    watch_block(q, "malloc", a, size);
    return a;
}
static uint32_t malloc_inner(qd_t *q, uint32_t size)
{
    int c = size_class(size ? size : 1);
    if (c < 0 || class_size[c] > 32768) {
        uint32_t a = qd_vm_alloc(q, size + 16);
        if (!a)
            return 0;
        qd_w32(q, a, size);
        qd_w32(q, a + 4, 0xFFFFFFFFu);
        return a + 16;
    }
    if (nfree[c]) {
        uint32_t a = freelist[c][--nfree[c]];
        qd_w32(q, a - 16, size);
        return a;
    }
    uint32_t need = class_size[c] + 16;
    if (arena_cur + need > arena_end) {
        arena_cur = qd_vm_alloc(q, 1u << 20);
        if (!arena_cur)
            return 0;
        arena_end = arena_cur + (1u << 20);
    }
    uint32_t a = arena_cur + 16;
    arena_cur += need;
    qd_w32(q, a - 16, size);
    qd_w32(q, a - 12, (uint32_t)c);
    return a;
}

uint32_t qd_malloc_size(qd_t *q, uint32_t a)
{
    return a ? qd_r32(q, a - 16) : 0;
}

void qd_free(qd_t *q, uint32_t a)
{
    if (!a)
        return;
    watch_block(q, "free", a, qd_r32(q, a - 16));
    uint32_t c = qd_r32(q, a - 12);
    if (c == 0xFFFFFFFFu) {
        qd_vm_free(q, a - 16, qd_r32(q, a - 16) + 16);
        return;
    }
    if (c >= NCLASS)
        return;                       /* not ours */
    if (nfree[c] == capfree[c]) {
        capfree[c] = capfree[c] ? 2 * capfree[c] : 256;
        freelist[c] = realloc(freelist[c], capfree[c] * 4);
    }
    freelist[c][nfree[c]++] = a;
}

uint32_t qd_realloc(qd_t *q, uint32_t a, uint32_t size)
{
    if (!a)
        return qd_malloc(q, size);
    uint32_t old = qd_r32(q, a - 16), c = qd_r32(q, a - 12);
    if (c < NCLASS && size <= class_size[c]) {
        qd_w32(q, a - 16, size);
        return a;
    }
    uint32_t b = qd_malloc(q, size);
    if (b) {
        memcpy(qd_ptr(q, b), qd_ptr(q, a), old < size ? old : size);
        qd_free(q, a);
    }
    return b;
}

static void f_malloc(qd_t *q) { uint32_t a = qd_malloc(q, A(0)); if (!a) qd_set_errno(q, 12); RET(a); }
static void f_calloc(qd_t *q)
{
    uint64_t n = (uint64_t)A(0) * A(1);
    uint32_t a = n > 0xFFFFFFF0u ? 0 : qd_malloc(q, (uint32_t)n);
    if (a)
        memset(qd_ptr(q, a), 0, (size_t)n);
    RET(a);
}
static void f_free(qd_t *q) { qd_free(q, A(0)); }
static void f_realloc(qd_t *q) { RET(qd_realloc(q, A(0), A(1))); }
static void f_valloc(qd_t *q) { RET(qd_vm_alloc(q, A(0))); }
static void f_malloc_size(qd_t *q) { RET(qd_malloc_size(q, A(0))); }
static void f_posix_memalign(qd_t *q)
{
    uint32_t al = A(1), sz = A(2), a = al <= 16 ? qd_malloc(q, sz) : qd_vm_alloc(q, sz);
    qd_w32(q, A(0), a);
    RET(a ? 0 : 12);
}

/* ---- strings and memory: the bytes are the same on both sides ---- */
static void f_memcpy(qd_t *q) { memmove(P(0), P(1), A(2)); RET(A(0)); }
static void f_memset(qd_t *q) { memset(P(0), (int)A(1), A(2)); RET(A(0)); }
static void f_memcmp(qd_t *q) { RET(memcmp(P(0), P(1), A(2))); }
static void f_memchr(qd_t *q) { void *r = memchr(P(0), (int)A(1), A(2)); RET(r ? (uint32_t)((uint8_t *)r - q->mem) : 0); }
static void f_bzero(qd_t *q) { memset(P(0), 0, A(1)); }
static void f_bcopy(qd_t *q) { memmove(P(1), P(0), A(2)); }
static void f_strlen(qd_t *q) { RET(strlen(S(0))); }
static void f_strcpy(qd_t *q) { strcpy((char *)P(0), S(1)); RET(A(0)); }
static void f_strncpy(qd_t *q) { strncpy((char *)P(0), S(1), A(2)); RET(A(0)); }
static void f_strcat(qd_t *q) { strcat((char *)P(0), S(1)); RET(A(0)); }
static void f_strncat(qd_t *q) { strncat((char *)P(0), S(1), A(2)); RET(A(0)); }
static void f_strcmp(qd_t *q) { RET(strcmp(S(0), S(1))); }
static void f_strncmp(qd_t *q) { RET(strncmp(S(0), S(1), A(2))); }
static void f_strcasecmp(qd_t *q) { RET(strcasecmp(S(0), S(1))); }
static void f_strncasecmp(qd_t *q) { RET(strncasecmp(S(0), S(1), A(2))); }
static uint32_t gp(qd_t *q, const void *p) { return p ? (uint32_t)((const uint8_t *)p - q->mem) : 0; }
static void f_strchr(qd_t *q) { RET(gp(q, strchr(S(0), (int)A(1)))); }
static void f_strrchr(qd_t *q) { RET(gp(q, strrchr(S(0), (int)A(1)))); }
static void f_strstr(qd_t *q) { RET(gp(q, strstr(S(0), S(1)))); }
static void f_strpbrk(qd_t *q) { RET(gp(q, strpbrk(S(0), S(1)))); }
static void f_strspn(qd_t *q) { RET(strspn(S(0), S(1))); }
static void f_strcspn(qd_t *q) { RET(strcspn(S(0), S(1))); }
static void f_strdup(qd_t *q) { RET(qd_strdup(q, S(0))); }
static void f_strlcpy(qd_t *q)
{
    const char *s = S(1);
    size_t n = strlen(s), sz = A(2);
    if (sz) {
        size_t c = n < sz - 1 ? n : sz - 1;
        memcpy(P(0), s, c);
        ((char *)P(0))[c] = 0;
    }
    RET(n);
}
static void f_strlcat(qd_t *q)
{
    char *d = (char *)P(0);
    size_t sz = A(2), dl = strnlen(d, sz), sl = strlen(S(1));
    if (dl < sz) {
        size_t c = sl < sz - dl - 1 ? sl : sz - dl - 1;
        memcpy(d + dl, S(1), c);
        d[dl + c] = 0;
    }
    RET(dl + sl);
}
static void f_strtok_r(qd_t *q)
{
    uint32_t s = A(0), save = A(2);
    if (!s)
        s = qd_r32(q, save);
    if (!s) { RET(0); return; }
    const char *delim = S(1);
    s += (uint32_t)strspn(qd_str(q, s), delim);
    if (!*qd_str(q, s)) { qd_w32(q, save, 0); RET(0); return; }
    uint32_t e = s + (uint32_t)strcspn(qd_str(q, s), delim);
    if (*qd_str(q, e)) { *qd_ptr(q, e) = 0; qd_w32(q, save, e + 1); }
    else qd_w32(q, save, 0);
    RET(s);
}
static uint32_t strtok_save;
static void f_strtok(qd_t *q)
{
    if (!strtok_save)
        strtok_save = qd_data_alloc(q, 4, 4);
    q->p.cpu.gpr[5] = strtok_save;
    f_strtok_r(q);
}
static void f_atoi(qd_t *q) { RET(atoi(S(0))); }
static void f_atol(qd_t *q) { RET((int32_t)atol(S(0))); }
static void f_strtol(qd_t *q)
{
    char *end;
    long v = strtol(S(0), &end, (int)A(2));
    if (A(1)) qd_w32(q, A(1), gp(q, end));
    if (v > INT32_MAX) { v = INT32_MAX; qd_set_errno(q, 34); }
    if (v < INT32_MIN) { v = INT32_MIN; qd_set_errno(q, 34); }
    RET(v);
}
static void f_strtoul(qd_t *q)
{
    char *end;
    unsigned long v = strtoul(S(0), &end, (int)A(2));
    if (A(1)) qd_w32(q, A(1), gp(q, end));
    if (v > UINT32_MAX && (long)v > 0) { v = UINT32_MAX; qd_set_errno(q, 34); }
    RET(v);
}
static void ret64(qd_t *q, uint64_t v) { q->p.cpu.gpr[3] = (uint32_t)(v >> 32); q->p.cpu.gpr[4] = (uint32_t)v; }
/* libgcc's 64-bit helpers (long long in r3:r4, r5:r6), which old toolchains import from libSystem */
#define LL(i) ((uint64_t)A(i) << 32 | A((i) + 1))
static void f___udivdi3(qd_t *q) { uint64_t b = LL(2); ret64(q, b ? LL(0) / b : 0); }
static void f___umoddi3(qd_t *q) { uint64_t b = LL(2); ret64(q, b ? LL(0) % b : 0); }
static void f___divdi3(qd_t *q) { int64_t b = (int64_t)LL(2); ret64(q, b ? (uint64_t)((int64_t)LL(0) / b) : 0); }
static void f___moddi3(qd_t *q) { int64_t b = (int64_t)LL(2); ret64(q, b ? (uint64_t)((int64_t)LL(0) % b) : 0); }
static void f___cmpdi2(qd_t *q) { int64_t a = (int64_t)LL(0), b = (int64_t)LL(2); RET(a < b ? 0 : a > b ? 2 : 1); }
static void f___ucmpdi2(qd_t *q) { uint64_t a = LL(0), b = LL(2); RET(a < b ? 0 : a > b ? 2 : 1); }
static void f___floatdidf(qd_t *q) { qd_fret(q, (double)(int64_t)LL(0)); }
static void f___floatundidf(qd_t *q) { qd_fret(q, (double)LL(0)); }
static void f___fixdfdi(qd_t *q) { ret64(q, (uint64_t)(int64_t)qd_farg(q, 0)); }
static void f___floatdisf(qd_t *q) { qd_fret(q, (double)(float)(int64_t)LL(0)); }
static void f___fixunsdfdi(qd_t *q) { double d = qd_farg(q, 0); ret64(q, d <= 0 ? 0 : (uint64_t)d); }
static void f___ashldi3(qd_t *q) { unsigned n = A(2) & 63; ret64(q, LL(0) << n); }
static void f___lshrdi3(qd_t *q) { unsigned n = A(2) & 63; ret64(q, LL(0) >> n); }
static void f___ashrdi3(qd_t *q) { unsigned n = A(2) & 63; ret64(q, (uint64_t)((int64_t)LL(0) >> n)); }
static void f_strtoll(qd_t *q)
{
    char *end;
    long long v = strtoll(S(0), &end, (int)A(2));
    if (A(1)) qd_w32(q, A(1), gp(q, end));
    ret64(q, (uint64_t)v);
}
static void f_strtoull(qd_t *q)
{
    char *end;
    unsigned long long v = strtoull(S(0), &end, (int)A(2));
    if (A(1)) qd_w32(q, A(1), gp(q, end));
    ret64(q, v);
}
static void f_strtod(qd_t *q)
{
    char *end;
    double v = strtod(S(0), &end);
    if (A(1)) qd_w32(q, A(1), gp(q, end));
    qd_fret(q, v);
}
static void f_atof(qd_t *q) { qd_fret(q, atof(S(0))); }
static void f_tolower(qd_t *q) { RET(tolower((int)A(0))); }
static void f_toupper(qd_t *q) { RET(toupper((int)A(0))); }
static void f_abs(qd_t *q) { RET(abs((int32_t)A(0))); }

/* Darwin's ctype macros read _DefaultRuneLocale.__runetype[c] directly (offset 52) */
static void init_runelocale(qd_t *q, uint32_t a)
{
    memcpy(qd_ptr(q, a), "RuneMagi", 8);
    memcpy(qd_ptr(q, a + 8), "NONE", 4);
    for (int c = 0; c < 256; c++) {
        uint32_t t = 0;
        if (c < 128) {
            if (isalpha(c)) t |= 0x100;
            if (iscntrl(c)) t |= 0x200;
            if (isdigit(c)) t |= 0x400 | (uint32_t)(c - '0');
            if (isgraph(c)) t |= 0x800;
            if (islower(c)) t |= 0x1000;
            if (ispunct(c)) t |= 0x2000;
            if (isspace(c)) t |= 0x4000;
            if (isupper(c)) t |= 0x8000;
            if (isxdigit(c)) t |= 0x10000 | (uint32_t)(isdigit(c) ? c - '0' : tolower(c) - 'a' + 10);
            if (c == ' ' || c == '\t') t |= 0x20000;
            if (isprint(c)) t |= 0x40000 | 0x40000000u;
        }
        qd_w32(q, a + 52 + 4 * c, t);
        qd_w32(q, a + 52 + 1024 + 4 * c, (uint32_t)(c < 128 ? tolower(c) : c));
        qd_w32(q, a + 52 + 2048 + 4 * c, (uint32_t)(c < 128 ? toupper(c) : c));
    }
}
static void f_maskrune(qd_t *q) { RET(0); (void)A(0); }
/* 10.4's ctype: ___runetype(c) gives the class bits, _CurrentRuneLocale points at a rune locale */
static uint32_t rune_bits(int c)
{
    if (c < 0 || c >= 128) return 0;
    uint32_t t = 0;
    if (isalpha(c)) t |= 0x100;
    if (iscntrl(c)) t |= 0x200;
    if (isdigit(c)) t |= 0x400 | (uint32_t)(c - '0');
    if (isgraph(c)) t |= 0x800;
    if (islower(c)) t |= 0x1000;
    if (ispunct(c)) t |= 0x2000;
    if (isspace(c)) t |= 0x4000;
    if (isupper(c)) t |= 0x8000;
    if (isxdigit(c)) t |= 0x10000 | (uint32_t)(isdigit(c) ? c - '0' : tolower(c) - 'a' + 10);
    if (c == ' ' || c == '\t') t |= 0x20000;
    if (isprint(c)) t |= 0x40000 | 0x40000000u;
    return t;
}
static void f___runetype(qd_t *q) { RET(rune_bits((int32_t)A(0))); }
static void init_current_rune(qd_t *q, uint32_t a)
{
    uint32_t l = qd_data_alloc(q, 52 + 3 * 1024 + 64, 4);
    init_runelocale(q, l);
    qd_w32(q, a, l);
}
static void init_mb_cur_max(qd_t *q, uint32_t a) { qd_w32(q, a, 1); }

/* ---- stdio: PowerPC FILE structs (88 bytes, Darwin layout) that name a host FILE ---- */
#define FILE_SIZE 88
#define MAX_FILES 256
static FILE *files[MAX_FILES];
static uint32_t file_addr[MAX_FILES];
static uint32_t sF;                   /* __sF[3] */

static uint32_t new_file(qd_t *q, FILE *f, uint32_t at)
{
    for (int i = 0; i < MAX_FILES; i++) {
        if (files[i])
            continue;
        uint32_t a = at ? at : qd_malloc(q, FILE_SIZE);
        memset(qd_ptr(q, a), 0, FILE_SIZE);
        qd_w16(q, a + 14, (uint16_t)(f ? fileno(f) : -1));    /* _file */
        qd_w32(q, a + 28, 0x51524446u + (uint32_t)i);           /* _cookie: "QRDF"+index */
        files[i] = f;
        file_addr[i] = a;
        return a;
    }
    return 0;
}

static FILE *host_file(qd_t *q, uint32_t a)
{
    if (!a)
        return NULL;
    uint32_t i = qd_r32(q, a + 28) - 0x51524446u;
    if (i < MAX_FILES && file_addr[i] == a)
        return files[i];
    return NULL;
}

/* Darwin's feof()/ferror() are macros on _flags (__SEOF 0x20, __SERR 0x40) in programs built without
 * threads: the PowerPC FILE follows the host's end-of-file and error state */
static void sync_flags(qd_t *q, uint32_t a, FILE *f)
{
    if (!f) return;
    uint16_t fl = qd_r16(q, a + 12) & ~0x60;
    if (feof(f)) fl |= 0x20;
    if (ferror(f)) fl |= 0x40;
    qd_w16(q, a + 12, fl);
}
static void drop_file(qd_t *q, uint32_t a)
{
    uint32_t i = qd_r32(q, a + 28) - 0x51524446u;
    if (i < MAX_FILES && file_addr[i] == a) {
        files[i] = NULL;
        file_addr[i] = 0;
        if (a < sF || a >= sF + 3 * FILE_SIZE)
            qd_free(q, a);
    }
}

static void init_sF(qd_t *q, uint32_t a)
{
    sF = a;
    new_file(q, stdin, a);
    new_file(q, stdout, a + FILE_SIZE);
    new_file(q, stderr, a + 2 * FILE_SIZE);
}
static void init_stdinp(qd_t *q, uint32_t a) { qd_w32(q, a, sF); }
static void init_stdoutp(qd_t *q, uint32_t a) { qd_w32(q, a, sF + FILE_SIZE); }
static void init_stderrp(qd_t *q, uint32_t a) { qd_w32(q, a, sF + 2 * FILE_SIZE); }

static const char *host(qd_t *q, uint32_t a, char *buf)
{
    return qd_host_path(q, qd_str(q, a), buf, 4096);
}

static void f_fopen(qd_t *q)
{
    char b[4096];
    FILE *f = fopen(host(q, A(0), b), S(1));
    if (getenv("QRX_DARWIN_TRACE_FILES")) fprintf(stderr, "qrx-darwin: fopen %s %s -> %s\n", b, S(1), f ? "ok" : strerror(errno));
    if (!f) { fail(q); RET(0); return; }
    RET(new_file(q, f, 0));
}
static void f_fdopen(qd_t *q)
{
    FILE *f = fdopen((int)A(0), S(1));
    if (!f) { fail(q); RET(0); return; }
    RET(new_file(q, f, 0));
}
static void f_fclose(qd_t *q)
{
    FILE *f = host_file(q, A(0));
    int r = f ? fclose(f) : -1;
    if (f)
        drop_file(q, A(0));
    RET(r);
}
static void f_fread(qd_t *q) { FILE *f = host_file(q, A(3)); RET(f ? fread(P(0), A(1), A(2), f) : 0); sync_flags(q, A(3), f); }
static void f_fwrite(qd_t *q) { FILE *f = host_file(q, A(3)); RET(f ? fwrite(P(0), A(1), A(2), f) : 0); }
static void f_fflush(qd_t *q) { RET(A(0) ? fflush(host_file(q, A(0))) : fflush(NULL)); }
static void f_fseek(qd_t *q) { FILE *f = host_file(q, A(0)); RET(f ? fseek(f, (int32_t)A(1), (int)A(2)) : -1); sync_flags(q, A(0), f); }
static void f_fseeko(qd_t *q)       /* off_t is 64 bits: words 1-2 */
{
    FILE *f = host_file(q, A(0));
    RET(f ? fseeko(f, (off_t)((uint64_t)A(1) << 32 | A(2)), (int)A(3)) : -1);
}
static void f_ftell(qd_t *q) { FILE *f = host_file(q, A(0)); RET(f ? ftell(f) : -1); }
static void f_ftello(qd_t *q) { FILE *f = host_file(q, A(0)); ret64(q, f ? (uint64_t)ftello(f) : (uint64_t)-1); }
static void f_rewind(qd_t *q) { FILE *f = host_file(q, A(0)); if (f) rewind(f); sync_flags(q, A(0), f); }
static void f_feof(qd_t *q) { FILE *f = host_file(q, A(0)); RET(f ? feof(f) : 1); }
static void f_ferror(qd_t *q) { FILE *f = host_file(q, A(0)); RET(f ? ferror(f) : 1); }
static void f_clearerr(qd_t *q) { FILE *f = host_file(q, A(0)); if (f) clearerr(f); sync_flags(q, A(0), f); }
static void f_fileno(qd_t *q) { FILE *f = host_file(q, A(0)); RET(f ? fileno(f) : -1); }
static void f_fgetc(qd_t *q) { FILE *f = host_file(q, A(0)); RET(f ? fgetc(f) : -1); sync_flags(q, A(0), f); }
static void f_ungetc(qd_t *q) { FILE *f = host_file(q, A(1)); RET(f ? ungetc((int)A(0), f) : -1); }
static void f_fputc(qd_t *q) { FILE *f = host_file(q, A(1)); RET(f ? fputc((int)A(0), f) : -1); }
static void f_putchar(qd_t *q) { RET(putchar((int)A(0))); }
static void f_getchar(qd_t *q) { RET(getchar()); }
static void f_fputs(qd_t *q) { FILE *f = host_file(q, A(1)); RET(f ? fputs(S(0), f) : -1); }
static void f_puts(qd_t *q) { RET(puts(S(0))); }
static void f_fgets(qd_t *q) { FILE *f = host_file(q, A(2)); RET(f && fgets((char *)P(0), (int)A(1), f) ? A(0) : 0); sync_flags(q, A(2), f); }
static void f_setvbuf(qd_t *q) { RET(0); }
static void f_setbuf(qd_t *q) { (void)q; }
/* the getc/putc macros: _r and _w stay 0, so they always end up here */
static void f_srget(qd_t *q) { FILE *f = host_file(q, A(0)); RET(f ? fgetc(f) : -1); }
static void f_swbuf(qd_t *q) { FILE *f = host_file(q, A(1)); RET(f ? fputc((int)A(0), f) : -1); }
static void f_perror(qd_t *q)
{
    int e = q->errno_addr ? (int)qd_r32(q, q->errno_addr) : 0;
    if (A(0) && *S(0))
        fprintf(stderr, "%s: ", S(0));
    fprintf(stderr, "%s\n", strerror(e));
}
static uint32_t strerror_buf;
static void f_strerror(qd_t *q)
{
    if (!strerror_buf)
        strerror_buf = qd_data_alloc(q, 128, 4);
    snprintf((char *)qd_ptr(q, strerror_buf), 128, "%s", strerror((int)A(0)));
    RET(strerror_buf);
}

/* ---- printf family: the arguments are words (Darwin ABI) from registers or memory ---- */
typedef struct {
    qd_t *q;
    int reg;              /* next argument word when the arguments are in registers */
    uint32_t mem;         /* or: the va_list pointer */
} args_t;

static uint32_t next_word(args_t *a)
{
    if (a->mem) {
        uint32_t v = qd_r32(a->q, a->mem);
        a->mem += 4;
        return v;
    }
    return qd_arg(a->q, a->reg++);
}

/* UTF-16 code unit(s) to UTF-8; returns the bytes written (at most 4) */
static int utf8_of(uint32_t c, char *o)
{
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
    o[0] = (char)(0xF0 | c >> 18); o[1] = (char)(0x80 | (c >> 12 & 63)); o[2] = (char)(0x80 | (c >> 6 & 63)); o[3] = (char)(0x80 | (c & 63));
    return 4;
}

/* positional arguments (%2$@): the word offset of each argument number, from the conversions' sizes */
#define FMT_MAXPOS 32
static int format_positions(const char *f, int *off)
{
    int words[FMT_MAXPOS + 1] = { 0 }, maxp = 0;
    while ((f = strchr(f, '%'))) {
        f++;
        if (*f == '%') { f++; continue; }
        int pos = 0;
        const char *d = f;
        while (isdigit((unsigned char)*d)) pos = pos * 10 + (*d++ - '0');
        if (*d != '$' || pos < 1 || pos > FMT_MAXPOS) return 0;      /* mixed or too many: no positions */
        f = d + 1;
        int lng = 0;
        while (*f && strchr("-+ #0'.*123456789", *f)) f++;
        for (;; f++) {
            if (*f == 'l') lng++;
            else if (*f == 'q' || *f == 'j') lng = 2;
            else if (!strchr("hztL", *f) || !*f) break;
        }
        char c = *f ? *f++ : 0;
        words[pos] = strchr("eEfFgGaA", c) || (lng >= 2 && strchr("diuxXoc", c)) ? 2 : 1;
        if (pos > maxp) maxp = pos;
    }
    off[1] = 0;
    for (int i = 2; i <= maxp + 1 && i <= FMT_MAXPOS; i++)
        off[i] = off[i - 1] + (words[i - 1] ? words[i - 1] : 1);
    return maxp;
}

/* format into a host buffer (grows); returns the length */
static size_t format(qd_t *q, const char *fmt, args_t *a, char **out)
{
    size_t cap = 256, len = 0;
    char *buf = malloc(cap);
    int posoff[FMT_MAXPOS + 2];
    int npos = strchr(fmt, '$') ? format_positions(fmt, posoff) : 0;
    const args_t base = *a;
    #define PUT(s, n) do { size_t _n = (n); while (len + _n + 1 > cap) buf = realloc(buf, cap *= 2); \
                           memcpy(buf + len, (s), _n); len += _n; } while (0)
    while (*fmt) {
        if (*fmt != '%') {
            const char *e = strchr(fmt, '%');
            size_t n = e ? (size_t)(e - fmt) : strlen(fmt);
            PUT(fmt, n);
            fmt += n;
            continue;
        }
        char spec[64];
        int sl = 0, lng = 0, h = 0;
        spec[sl++] = *fmt++;
        if (npos && isdigit((unsigned char)*fmt)) {      /* %N$: jump to argument N */
            int pos = 0;
            const char *d = fmt;
            while (isdigit((unsigned char)*d)) pos = pos * 10 + (*d++ - '0');
            if (*d == '$' && pos >= 1 && pos <= npos) {
                *a = base;
                if (a->mem) a->mem += 4 * (uint32_t)posoff[pos]; else a->reg += posoff[pos];
                fmt = d + 1;
            }
        }
        while (*fmt && strchr("-+ #0'", *fmt) && sl < 40)
            spec[sl++] = *fmt++;
        if (*fmt == '*') { sl += snprintf(spec + sl, 12, "%d", (int32_t)next_word(a)); fmt++; }
        while (isdigit((unsigned char)*fmt) && sl < 40) spec[sl++] = *fmt++;
        if (*fmt == '.') {
            spec[sl++] = *fmt++;
            if (*fmt == '*') { sl += snprintf(spec + sl, 12, "%d", (int32_t)next_word(a)); fmt++; }
            while (isdigit((unsigned char)*fmt) && sl < 40) spec[sl++] = *fmt++;
        }
        for (;;) {
            if (*fmt == 'l') { lng++; fmt++; }
            else if (*fmt == 'q' || *fmt == 'j') { lng = 2; fmt++; }
            else if (*fmt == 'h') { h++; fmt++; }
            else if (*fmt == 'z' || *fmt == 't') { fmt++; }
            else if (*fmt == 'L') { fmt++; }
            else break;
        }
        char conv = *fmt ? *fmt++ : 0;
        char tmp[512];
        int n = 0;
        switch (conv) {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'c': {
            if (lng >= 2) {
                uint64_t hi = next_word(a), lo = next_word(a), v = hi << 32 | lo;
                spec[sl++] = 'l'; spec[sl++] = 'l'; spec[sl++] = conv; spec[sl] = 0;
                n = snprintf(tmp, sizeof tmp, spec, v);
            } else {
                uint32_t v = next_word(a);
                spec[sl++] = conv; spec[sl] = 0;
                if (conv == 'd' || conv == 'i')
                    n = snprintf(tmp, sizeof tmp, spec, h == 1 ? (int)(int16_t)v : h == 2 ? (int)(int8_t)v : (int)(int32_t)v);
                else
                    n = snprintf(tmp, sizeof tmp, spec, h == 1 ? (unsigned)(uint16_t)v : h == 2 ? (unsigned)(uint8_t)v : (unsigned)v);
            }
            break;
        }
        case 'p':
            n = snprintf(tmp, sizeof tmp, "0x%x", next_word(a));
            break;
        case 'e': case 'E': case 'f': case 'F': case 'g': case 'G': case 'a': case 'A': {
            uint64_t hi = next_word(a), lo = next_word(a), b = hi << 32 | lo;
            double d;
            memcpy(&d, &b, 8);
            spec[sl++] = conv; spec[sl] = 0;
            n = snprintf(tmp, sizeof tmp, spec, d);
            break;
        }
        case 's': {
            uint32_t s = next_word(a);
            spec[sl++] = 's'; spec[sl] = 0;
            char *t;
            int m = asprintf(&t, spec, s ? qd_str(q, s) : "(null)");
            if (m > 0) PUT(t, (size_t)m);
            free(t);
            continue;
        }
        case 'C':       /* unichar */
            n = utf8_of(next_word(a) & 0xFFFF, tmp);
            break;
        case 'S': {     /* zero-terminated UTF-16 (big-endian in PowerPC memory) */
            uint32_t p = next_word(a);
            if (!p) { PUT("(null)", 6); continue; }
            for (int i = 0; i < 1 << 20; i++, p += 2) {
                uint32_t c = (uint32_t)qd_ptr(q, p)[0] << 8 | qd_ptr(q, p)[1];
                if (!c) break;
                if (c >= 0xD800 && c < 0xDC00) {
                    uint32_t c2 = (uint32_t)qd_ptr(q, p + 2)[0] << 8 | qd_ptr(q, p + 2)[1];
                    if (c2 >= 0xDC00 && c2 < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (c2 - 0xDC00); p += 2; }
                }
                char u[4];
                int m = utf8_of(c, u);
                PUT(u, (size_t)m);
            }
            continue;
        }
        case 'n':
            qd_w32(q, next_word(a), (uint32_t)len);
            break;
        case '%':
            tmp[0] = '%'; n = 1;
            break;
        case '@': {     /* CFString/NSString, other objects by their description */
            uint32_t ob = next_word(a);
            const char *cs = qd_cf_cstr(q, ob);
            if (!cs && ob && qd_objc_is_object(q, ob)) cs = qd_ns_cstr(q, qd_objc_send0(q, ob, "description"));
            if (!ob) cs = "(null)";
            char *t;
            int m = asprintf(&t, "%s", cs ? cs : "<object>");
            if (m > 0) PUT(t, (size_t)m);
            free(t);
            continue;
        }
        default:
            break;
        }
        if (n > (int)sizeof tmp - 1) n = sizeof tmp - 1;
        if (n > 0) PUT(tmp, (size_t)n);
    }
    buf[len] = 0;
    *out = buf;
    return len;
}

/* Foundation: arguments from word first_word on, or from a va_list (va != 0) */
char *qd_format_objc(qd_t *q, const char *fmt, int first_word, uint32_t va)
{
    args_t a = { q, first_word, va };
    char *s;
    format(q, fmt, &a, &s);
    return s;
}

/* for CFStringCreateWithFormat: arguments from word first_word on */
int qd_format(qd_t *q, char *out, size_t size, const char *fmt, int first_word, int first_fpr)
{
    (void)first_fpr;
    args_t a = { q, first_word, 0 };
    char *s;
    size_t n = format(q, fmt, &a, &s);
    snprintf(out, size, "%s", s);
    free(s);
    return (int)n;
}

static void f_printf(qd_t *q) { args_t a = { q, 1, 0 }; char *s; size_t n = format(q, S(0), &a, &s); fwrite(s, 1, n, stdout); free(s); RET(n); }
static void f_vprintf(qd_t *q) { args_t a = { q, 0, A(1) }; char *s; size_t n = format(q, S(0), &a, &s); fwrite(s, 1, n, stdout); free(s); RET(n); }
static void f_fprintf(qd_t *q)
{
    args_t a = { q, 2, 0 };
    char *s;
    size_t n = format(q, S(1), &a, &s);
    FILE *f = host_file(q, A(0));
    if (f) fwrite(s, 1, n, f);
    free(s);
    RET(n);
}
static void f_vfprintf(qd_t *q)
{
    args_t a = { q, 0, A(2) };
    char *s;
    size_t n = format(q, S(1), &a, &s);
    FILE *f = host_file(q, A(0));
    if (f) fwrite(s, 1, n, f);
    free(s);
    RET(n);
}
static void put_str(qd_t *q, uint32_t dst, uint32_t size, const char *s, size_t n)
{
    if (size) {
        size_t c = n < size - 1 ? n : size - 1;
        memcpy(qd_ptr(q, dst), s, c);
        qd_ptr(q, dst)[c] = 0;
    }
}
static void f_sprintf(qd_t *q) { args_t a = { q, 2, 0 }; char *s; size_t n = format(q, S(1), &a, &s); put_str(q, A(0), (uint32_t)n + 1, s, n); free(s); RET(n); }
static void f_vsprintf(qd_t *q) { args_t a = { q, 0, A(2) }; char *s; size_t n = format(q, S(1), &a, &s); put_str(q, A(0), (uint32_t)n + 1, s, n); free(s); RET(n); }
static void f_snprintf(qd_t *q) { args_t a = { q, 3, 0 }; char *s; size_t n = format(q, S(2), &a, &s); put_str(q, A(0), A(1), s, n); free(s); RET(n); }
static void f_vsnprintf(qd_t *q) { args_t a = { q, 0, A(3) }; char *s; size_t n = format(q, S(2), &a, &s); put_str(q, A(0), A(1), s, n); free(s); RET(n); }
static void f_asprintf(qd_t *q) { args_t a = { q, 2, 0 }; char *s; size_t n = format(q, S(1), &a, &s); qd_w32(q, A(0), qd_strdup(q, s)); free(s); RET(n); }
static void f_vasprintf(qd_t *q) { args_t a = { q, 0, A(2) }; char *s; size_t n = format(q, S(1), &a, &s); qd_w32(q, A(0), qd_strdup(q, s)); free(s); RET(n); }

/* sscanf: the common conversions */
static void f_sscanf(qd_t *q)
{
    const char *in = S(0), *fmt = S(1);
    args_t a = { q, 2, 0 };
    int count = 0;
    while (*fmt) {
        if (isspace((unsigned char)*fmt)) { while (isspace((unsigned char)*in)) in++; fmt++; continue; }
        if (*fmt != '%') { if (*in != *fmt) break; in++; fmt++; continue; }
        fmt++;
        int skip = 0, width = 0, lng = 0, sht = 0;
        if (*fmt == '*') { skip = 1; fmt++; }
        while (isdigit((unsigned char)*fmt)) width = width * 10 + (*fmt++ - '0');
        while (*fmt == 'l' || *fmt == 'h' || *fmt == 'q') { if (*fmt == 'l' || *fmt == 'q') lng++; else sht++; fmt++; }
        char c = *fmt++;
        char *end;
        if (c != 'c' && c != '[') while (isspace((unsigned char)*in)) in++;
        if (c == 'd' || c == 'i' || c == 'u' || c == 'x' || c == 'X' || c == 'o') {
            int base = c == 'x' || c == 'X' ? 16 : c == 'o' ? 8 : c == 'i' ? 0 : 10;
            char nb[64];
            const char *src = in;
            if (width > 0 && width < (int)sizeof nb) { snprintf(nb, sizeof nb, "%.*s", width, in); src = nb; }
            long long v = strtoll(src, &end, base);
            if (end == src) break;
            in += end - src;
            if (!skip) {
                uint32_t d = next_word(&a);
                if (lng >= 2) { qd_w32(q, d, (uint32_t)((uint64_t)v >> 32)); qd_w32(q, d + 4, (uint32_t)v); }
                else if (sht >= 2) qd_ptr(q, d)[0] = (uint8_t)v;           /* %hhd: a char */
                else if (sht) qd_w16(q, d, (uint16_t)v);                   /* %hd: a short */
                else qd_w32(q, d, (uint32_t)v);
                count++;
            }
        } else if (c == 'f' || c == 'e' || c == 'g') {
            double v = strtod(in, &end);
            if (end == in) break;
            in = end;
            if (!skip) {
                uint32_t d = next_word(&a);
                if (lng) { uint64_t b; memcpy(&b, &v, 8); qd_w32(q, d, (uint32_t)(b >> 32)); qd_w32(q, d + 4, (uint32_t)b); }
                else { float f = (float)v; uint32_t b; memcpy(&b, &f, 4); qd_w32(q, d, b); }
                count++;
            }
        } else if (c == 's') {
            const char *st = in;
            while (*in && !isspace((unsigned char)*in) && (!width || in - st < width)) in++;
            if (in == st) break;
            if (!skip) { uint32_t d = next_word(&a); memcpy(qd_ptr(q, d), st, in - st); qd_ptr(q, d)[in - st] = 0; count++; }
        } else if (c == 'c') {
            int w = width ? width : 1;
            if ((int)strlen(in) < w) break;
            if (!skip) { memcpy(qd_ptr(q, next_word(&a)), in, w); count++; }
            in += w;
        } else {
            break;
        }
    }
    RET(count);
}

/* ---- files and directories (Darwin struct stat, 96 bytes) ---- */
static void put_stat(qd_t *q, uint32_t a, const struct stat *st)
{
    memset(qd_ptr(q, a), 0, 96);
    qd_w32(q, a + 0, (uint32_t)st->st_dev);
    qd_w32(q, a + 4, (uint32_t)st->st_ino);
    qd_w16(q, a + 8, (uint16_t)st->st_mode);
    qd_w16(q, a + 10, (uint16_t)st->st_nlink);
    qd_w32(q, a + 12, st->st_uid);
    qd_w32(q, a + 16, st->st_gid);
    qd_w32(q, a + 20, (uint32_t)st->st_rdev);
    qd_w32(q, a + 24, (uint32_t)st->st_atim.tv_sec);
    qd_w32(q, a + 28, (uint32_t)st->st_atim.tv_nsec);
    qd_w32(q, a + 32, (uint32_t)st->st_mtim.tv_sec);
    qd_w32(q, a + 36, (uint32_t)st->st_mtim.tv_nsec);
    qd_w32(q, a + 40, (uint32_t)st->st_ctim.tv_sec);
    qd_w32(q, a + 44, (uint32_t)st->st_ctim.tv_nsec);
    qd_w32(q, a + 48, (uint32_t)((uint64_t)st->st_size >> 32));
    qd_w32(q, a + 52, (uint32_t)st->st_size);
    qd_w32(q, a + 56, (uint32_t)((uint64_t)st->st_blocks >> 32));
    qd_w32(q, a + 60, (uint32_t)st->st_blocks);
    qd_w32(q, a + 64, (uint32_t)st->st_blksize);
}
static void f_stat(qd_t *q) { char b[4096]; struct stat st; if (stat(host(q, A(0), b), &st)) { fail(q); RET(-1); return; } put_stat(q, A(1), &st); RET(0); }
static void f_lstat(qd_t *q) { char b[4096]; struct stat st; if (lstat(host(q, A(0), b), &st)) { fail(q); RET(-1); return; } put_stat(q, A(1), &st); RET(0); }
static void f_fstat(qd_t *q) { struct stat st; if (fstat((int)A(0), &st)) { fail(q); RET(-1); return; } put_stat(q, A(1), &st); RET(0); }
static int open_flags(uint32_t f)
{
    int r = (int)(f & 3);
    if (f & 0x4) r |= O_NONBLOCK;
    if (f & 0x8) r |= O_APPEND;
    if (f & 0x200) r |= O_CREAT;
    if (f & 0x400) r |= O_TRUNC;
    if (f & 0x800) r |= O_EXCL;
    return r;
}
#define CHECK(expr) do { long _r = (long)(expr); if (_r < 0) fail(q); RET(_r); } while (0)
static void f_open(qd_t *q) { char b[4096]; CHECK(open(host(q, A(0), b), open_flags(A(1)), (mode_t)A(2))); }
static void f_close(qd_t *q) { qd_net_closed((int)A(0)); CHECK(close((int)A(0))); }
static void f_read(qd_t *q) { if (qd_net_is_socket((int)A(0))) { qd_net_read(q); return; } CHECK(read((int)A(0), P(1), A(2))); }
static void f_write(qd_t *q) { if (qd_net_is_socket((int)A(0))) { qd_net_write(q); return; } CHECK(write((int)A(0), P(1), A(2))); }
static void f_lseek(qd_t *q)
{
    off_t r = lseek((int)A(0), (off_t)((uint64_t)A(1) << 32 | A(2)), (int)A(3));
    if (r < 0) fail(q);
    ret64(q, (uint64_t)r);
}
static void f_fsync(qd_t *q) { CHECK(fsync((int)A(0))); }
/* pread/pwrite(fd, buf, n, off_t in two words) */
static void f_pread(qd_t *q) { CHECK(pread((int)A(0), P(1), A(2), (off_t)((uint64_t)A(3) << 32 | A(4)))); }
static void f_pwrite(qd_t *q) { CHECK(pwrite((int)A(0), P(1), A(2), (off_t)((uint64_t)A(3) << 32 | A(4)))); }
static void f_ftruncate(qd_t *q) { CHECK(ftruncate((int)A(0), (off_t)((uint64_t)A(1) << 32 | A(2)))); }
static void f_unlink(qd_t *q) { char b[4096]; CHECK(unlink(host(q, A(0), b))); }
static void f_rmdir(qd_t *q) { char b[4096]; CHECK(rmdir(host(q, A(0), b))); }
/* statfs: Darwin's 32-bit struct statfs (272 bytes): a local HFS volume with the host's sizes */
static void put_statfs(qd_t *q, uint32_t a, const struct statvfs *v)
{
    memset(qd_ptr(q, a), 0, 272);
    qd_w32(q, a + 4, (uint32_t)v->f_frsize);
    qd_w32(q, a + 8, (uint32_t)v->f_bsize);
    uint64_t scale = v->f_frsize ? 1 : 1;
    qd_w32(q, a + 12, (uint32_t)(v->f_blocks * scale > 0xFFFFFFFFu ? 0xFFFFFFFFu : v->f_blocks));
    qd_w32(q, a + 16, (uint32_t)(v->f_bfree > 0xFFFFFFFFu ? 0xFFFFFFFFu : v->f_bfree));
    qd_w32(q, a + 20, (uint32_t)(v->f_bavail > 0xFFFFFFFFu ? 0xFFFFFFFFu : v->f_bavail));
    qd_w32(q, a + 24, (uint32_t)(v->f_files > 0xFFFFFFFFu ? 0xFFFFFFFFu : v->f_files));
    qd_w32(q, a + 28, (uint32_t)(v->f_ffree > 0xFFFFFFFFu ? 0xFFFFFFFFu : v->f_ffree));
    qd_w32(q, a + 32, 0x0E000002u);
    qd_w32(q, a + 48, 0x5000u);                     /* MNT_LOCAL | MNT_ROOTFS */
    memcpy(qd_ptr(q, a + 60), "hfs", 3);
    memcpy(qd_ptr(q, a + 75), "/", 1);
    memcpy(qd_ptr(q, a + 165), "/dev/disk0s2", 12);
}
static void f_statfs(qd_t *q)
{
    char b[4096];
    struct statvfs v;
    if (statvfs(host(q, A(0), b), &v)) { fail(q); RET(-1); return; }
    put_statfs(q, A(1), &v);
    RET(0);
}
static void f_fstatfs(qd_t *q)
{
    struct statvfs v;
    if (fstatvfs((int)A(0), &v)) { fail(q); RET(-1); return; }
    put_statfs(q, A(1), &v);
    RET(0);
}
static void f_mkdir(qd_t *q) { char b[4096]; CHECK(mkdir(host(q, A(0), b), (mode_t)A(1))); }
static void f_rename(qd_t *q) { char b[4096], c[4096]; CHECK(rename(host(q, A(0), b), host(q, A(1), c))); }
static void f_access(qd_t *q) { char b[4096]; CHECK(access(host(q, A(0), b), (int)A(1))); }
static void f_chdir(qd_t *q) { char b[4096]; CHECK(chdir(host(q, A(0), b))); }
static void f_getcwd(qd_t *q) { RET(getcwd((char *)P(0), A(1)) ? A(0) : 0); }
static void f_isatty(qd_t *q) { RET(isatty((int)A(0))); }
static void f_dup(qd_t *q) { CHECK(dup((int)A(0))); }
static void f_dup2(qd_t *q) { CHECK(dup2((int)A(0), (int)A(1))); }
static void f_readlink(qd_t *q) { char b[4096]; CHECK(readlink(host(q, A(0), b), (char *)P(1), A(2))); }
static void f_symlink(qd_t *q) { char b[4096], c[4096]; CHECK(symlink(host(q, A(0), b), host(q, A(1), c))); }
static void f_chmod(qd_t *q) { char b[4096]; CHECK(chmod(host(q, A(0), b), (mode_t)A(1))); }
/* fnmatch(pattern, string, flags) */
#include <fnmatch.h>
static void f_fnmatch(qd_t *q)
{
    int fl = 0, d = (int)A(2);
    if (d & 1) fl |= FNM_NOESCAPE;
    if (d & 2) fl |= FNM_PATHNAME;
    if (d & 4) fl |= FNM_PERIOD;
    if (d & 16) fl |= FNM_CASEFOLD;
    RET(fnmatch(S(0), S(1), fl) ? 1 : 0);          /* FNM_NOMATCH is 1 on Darwin */
}
/* signals: nothing is delivered to the program; sigaction/signal report an empty previous handler */
static void f_sigaction(qd_t *q) { if (A(2)) memset(qd_ptr(q, A(2)), 0, 12); RET(0); }
static void f_signal(qd_t *q) { RET(0); }
static void f_umask(qd_t *q) { RET(umask((mode_t)A(0))); }
/* mkstemp/mkdtemp: fill the guest template's trailing X's, create on the host path */
static int mktemp_try(qd_t *q, int dir)
{
    char *t = (char *)P(0), b[4096];
    size_t n = strlen(t), x = n;
    while (x && t[x - 1] == 'X') x--;
    if (n - x < 1) { errno = EINVAL; return -1; }
    static const char cs[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    for (int tries = 0; tries < 100; tries++) {
        for (size_t i = x; i < n; i++) t[i] = cs[rand() % 62];
        host(q, A(0), b);
        int r = dir ? mkdir(b, 0700) : open(b, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (r >= 0 || errno != EEXIST) return r;
    }
    return -1;
}
static void f_mkstemp(qd_t *q) { CHECK(mktemp_try(q, 0)); }
static void f_fegetfltrounds(qd_t *q) { RET(1); }          /* FLT_ROUNDS: to nearest */
static void f_flock(qd_t *q) { CHECK(flock((int)A(0), (int)A(1))); }   /* LOCK_SH/EX/NB/UN have the same values */
/* tempnam(dir, prefix): a new name in dir (else $TMPDIR or /tmp), malloc'd */
static void f_tempnam(qd_t *q)
{
    static unsigned n;
    const char *dir = A(0) ? qd_str(q, A(0)) : NULL, *pfx = A(1) ? qd_str(q, A(1)) : "tmp";
    char b[4096], name[4200];
    if (!dir || !*dir) dir = getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
    for (int tries = 0; tries < 1000; tries++) {
        snprintf(name, sizeof name, "%s/%.5s%05u%04x", dir, pfx, (unsigned)getpid() % 100000, ++n & 0xFFFF);
        if (access(qd_host_path(q, name, b, sizeof b), F_OK)) break;
    }
    RET(qd_strdup(q, name));
}
static void f_mkdtemp(qd_t *q) { if (mktemp_try(q, 1) < 0) { fail(q); RET(0); } else RET(A(0)); }
static void f_realpath(qd_t *q)
{
    char b[4096], r[4096];
    if (!realpath(host(q, A(0), b), r)) { fail(q); RET(0); return; }
    uint32_t d = A(1) ? A(1) : qd_malloc(q, 1024);
    snprintf((char *)qd_ptr(q, d), 1024, "%s", r);
    RET(d);
}

/* directories: DIR is a host handle in a small PowerPC block; struct dirent (Darwin, 1048 bytes):
 * d_ino 4, d_reclen 2, d_type 1, d_namlen 1, d_name[256] */
static void f_opendir(qd_t *q)
{
    char b[4096];
    DIR *d = opendir(host(q, A(0), b));
    if (!d) { fail(q); RET(0); return; }
    uint32_t a = qd_malloc(q, 16 + 268);
    memcpy(qd_ptr(q, a), &d, sizeof d);
    RET(a);
}
static void f_readdir(qd_t *q)
{
    DIR *d;
    memcpy(&d, qd_ptr(q, A(0)), sizeof d);
    struct dirent *e = readdir(d);
    if (!e) { RET(0); return; }
    uint32_t de = A(0) + 16;
    size_t n = strlen(e->d_name);
    if (n > 255) n = 255;
    qd_w32(q, de, (uint32_t)e->d_ino);
    qd_w16(q, de + 4, 268);
    qd_ptr(q, de)[6] = e->d_type;
    qd_ptr(q, de)[7] = (uint8_t)n;
    memcpy(qd_ptr(q, de + 8), e->d_name, n);
    qd_ptr(q, de + 8)[n] = 0;
    RET(de);
}
/* readdir_r(dirp, entry, &result) */
static void f_readdir_r(qd_t *q)
{
    uint32_t e = A(1), r = A(2);
    q->p.cpu.gpr[4] = 0;
    f_readdir(q);
    uint32_t de = q->p.cpu.gpr[3];
    if (de && e) memcpy(qd_ptr(q, e), qd_ptr(q, de), 8 + 256);
    if (r) qd_w32(q, r, de ? e : 0);
    RET(0);
}
static void f_closedir(qd_t *q)
{
    DIR *d;
    memcpy(&d, qd_ptr(q, A(0)), sizeof d);
    closedir(d);
    qd_free(q, A(0));
    RET(0);
}

/* ---- process ---- */
/* atexit and __cxa_atexit share one list, run last-in first-out (atexit entries have no dso and no argument) */
#define NEXIT 1024
static struct { uint32_t fn, arg, dso; int cxa; } exits[NEXIT];
static int nexits;
static void f_atexit(qd_t *q)
{
    if (getenv("QRX_DARWIN_TRACE_ATEXIT")) fprintf(stderr, "qrx-darwin: atexit %08x (lr %08x)\n", A(0), q->p.cpu.lr);
    if (nexits < NEXIT) { exits[nexits].fn = A(0); exits[nexits].arg = exits[nexits].dso = 0; exits[nexits++].cxa = 0; }
    RET(0);
}
static void f_cxa_atexit(qd_t *q)
{
    if (getenv("QRX_DARWIN_TRACE_ATEXIT"))
        fprintf(stderr, "qrx-darwin: __cxa_atexit %08x arg %08x dso %08x (lr %08x)\n", A(0), A(1), A(2), q->p.cpu.lr);
    if (nexits < NEXIT) { exits[nexits].fn = A(0); exits[nexits].arg = A(1); exits[nexits].dso = A(2); exits[nexits++].cxa = 1; }
    RET(0);
}
/* run (and forget) the handlers of dso, all of them for dso 0; a handler may register more or call exit */
static void run_exits(qd_t *q, uint32_t dso)
{
    for (int i = nexits - 1; i >= 0 && !q->exited; i--) {
        if (i >= nexits || !exits[i].fn || (dso && exits[i].dso != dso)) continue;
        uint32_t fn = exits[i].fn, a = exits[i].arg;
        int cxa = exits[i].cxa;
        exits[i].fn = 0;
        qd_call(q, fn, cxa ? 1 : 0, &a);
        if (i > nexits) i = nexits;
    }
    while (nexits > 0 && !exits[nexits - 1].fn) nexits--;
}
/* __cxa_finalize(dso): Darwin's crt1 probes for __cxa_atexit by registering a handler with a stack
 * address as dso and finalizing it at once */
static void f_cxa_finalize(qd_t *q) { run_exits(q, A(0)); RET(0); }
static void f_exit(qd_t *q)
{
    int code = (int)A(0);
    run_exits(q, 0);
    fflush(NULL);
    qd_exit(q, code);
}
static void f__exit(qd_t *q) { fflush(NULL); qd_exit(q, (int)A(0)); }
static void f_abort(qd_t *q) { fprintf(stderr, "qrx-darwin: abort() from %08x\n", q->p.cpu.lr); qd_exit(q, 134); }
/* dlopen/dlsym: PowerPC images (a program's own frameworks and plug-ins) are loaded like bundles; system
 * libraries are our exports. Handles: image index + 1, or QD_DL_SYSTEM for a system library */
#define QD_DL_SYSTEM 0x7FFF0000u
static char dl_err[512];
static uint32_t dl_err_ptr;
static void f_dlopen(qd_t *q)
{
    const char *p = S(0);
    if (!p) { RET(1); return; }                       /* the program */
    char buf[4096], path[4096];
    const char *h = qd_host_path(q, p, buf, sizeof buf);
    snprintf(path, sizeof path, "%s", h ? h : p);
    qd_fold_case(path);
    /* a private framework the program's installer put into the root (CoreFP from iTunes) is real code */
    int priv = 0;
    if (!strncmp(p, "/System/Library/PrivateFrameworks/", 34) && getenv("QRX_DARWIN_ROOT")) {
        snprintf(buf, sizeof buf, "%s%s", getenv("QRX_DARWIN_ROOT"), p);
        if (!access(buf, R_OK)) { snprintf(path, sizeof path, "%s", buf); priv = 1; }
    }
    int idx = !priv && (!strncmp(p, "/System/", 8) || !strncmp(p, "/usr/lib/", 9)) ? -1 : qd_load_bundle(q, path);
    if (getenv("QRX_DARWIN_TRACE_FILES")) fprintf(stderr, "qrx-darwin: dlopen %s -> %d\n", p, idx);
    if (idx >= 0) { RET((uint32_t)idx + 1); return; }
    if (!strncmp(p, "/System/", 8) || !strncmp(p, "/usr/lib/", 9)) { RET(QD_DL_SYSTEM); return; }
    snprintf(dl_err, sizeof dl_err, "dlopen(%s): image not found", p);
    RET(0);
}
static void f_dlsym(qd_t *q)
{
    const char *n = S(1);
    if (!n) { RET(0); return; }
    char b[512];
    snprintf(b, sizeof b, "_%s", n);
    uint32_t h = A(0), a = 0;
    if (h && h != QD_DL_SYSTEM && h < 0x10000) a = qd_bundle_symbol(q, (int)h - 1, b);
    if (!a && (h == QD_DL_SYSTEM || (int32_t)h < 0 || h == 1)) {   /* RTLD_DEFAULT/NEXT, the program: also our exports */
        const qd_export_t *e = qd_lookup(b);
        if (e) a = qd_system_symbol(q, b);
    }
    if (getenv("QRX_DARWIN_TRACE_FILES")) fprintf(stderr, "qrx-darwin: dlsym %x %s -> %08x\n", h, n, a);
    if (!a) snprintf(dl_err, sizeof dl_err, "dlsym(%s): symbol not found", n);
    RET(a);
}
static void f_dlerror(qd_t *q)
{
    if (!dl_err[0]) { RET(0); return; }
    if (!dl_err_ptr) dl_err_ptr = qd_malloc(q, sizeof dl_err);
    memcpy(qd_ptr(q, dl_err_ptr), dl_err, sizeof dl_err);
    dl_err[0] = 0;
    RET(dl_err_ptr);
}
static void f_dlclose(qd_t *q) { RET(0); }
/* setjmp/longjmp on the PowerPC state: r1, r2, lr, cr, r13-r31 and f14-f31 in the buffer (Darwin's jmp_buf
 * has room for 192 words); longjmp returns from the setjmp call again with r3 = val (1 for 0) */
static void f_setjmp(qd_t *q)
{
    uint32_t b = A(0);
    qrx_ppc_state_t *c = &q->p.cpu;
    qd_w32(q, b, c->gpr[1]); qd_w32(q, b + 4, c->gpr[2]); qd_w32(q, b + 8, c->lr); qd_w32(q, b + 12, c->cr);
    for (int r = 13; r < 32; r++) qd_w32(q, b + 16 + 4 * (r - 13), c->gpr[r]);
    for (int f = 14; f < 32; f++) {
        qd_w32(q, b + 96 + 8 * (f - 14), (uint32_t)(c->fpr[f] >> 32));
        qd_w32(q, b + 100 + 8 * (f - 14), (uint32_t)c->fpr[f]);
    }
    RET(0);
}
static void f_longjmp(qd_t *q)
{
    uint32_t b = A(0), v = A(1);
    qrx_ppc_state_t *c = &q->p.cpu;
    c->gpr[1] = qd_r32(q, b); c->gpr[2] = qd_r32(q, b + 4); c->lr = qd_r32(q, b + 8); c->cr = qd_r32(q, b + 12);
    for (int r = 13; r < 32; r++) c->gpr[r] = qd_r32(q, b + 16 + 4 * (r - 13));
    for (int f = 14; f < 32; f++)
        c->fpr[f] = (uint64_t)qd_r32(q, b + 96 + 8 * (f - 14)) << 32 | qd_r32(q, b + 100 + 8 * (f - 14));
    RET(v ? v : 1);                     /* the stub's blr goes to the saved lr */
}
static void f_wait(qd_t *q) { if (A(0)) qd_w32(q, A(0), 0); RET((uint32_t)-1); }          /* no children */
static void f_cxa_pure_virtual(qd_t *q) { fprintf(stderr, "qrx-darwin: pure virtual method called\n"); qd_exit(q, 134); }

static void f_getenv(qd_t *q)
{
    const char *v = getenv(S(0));
    if (!v) { RET(0); return; }
    /* one copy per variable, kept */
    RET(qd_strdup(q, v));
}
static void f_setenv(qd_t *q) { RET(setenv(S(0), S(1), (int)A(2))); }
static void f_unsetenv(qd_t *q) { unsetenv(S(0)); RET(0); }
static void f_getpid(qd_t *q) { RET(getpid()); }
static void f_getuid(qd_t *q) { RET(getuid()); }
static void f_geteuid(qd_t *q) { RET(geteuid()); }
static void f_getgid(qd_t *q) { RET(getgid()); }
static void f_sleep(qd_t *q) { qd_yield(q, A(0)); RET(0); }
static void f_usleep(qd_t *q) { qd_yield(q, A(0) / 1e6); RET(0); }
static void f_nanosleep(qd_t *q)
{
    uint32_t ts = A(0);
    qd_yield(q, ts ? qd_r32(q, ts) + qd_r32(q, ts + 4) / 1e9 : 0);
    if (A(1)) { qd_w32(q, A(1), 0); qd_w32(q, A(1) + 4, 0); }
    RET(0);
}
static void f_time(qd_t *q) { time_t t = time(NULL); if (A(0)) qd_w32(q, A(0), (uint32_t)t); RET(t); }
static void f_gettimeofday(qd_t *q)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    if (A(0)) { qd_w32(q, A(0), (uint32_t)tv.tv_sec); qd_w32(q, A(0) + 4, (uint32_t)tv.tv_usec); }
    RET(0);
}
static void f_clock(qd_t *q) { RET((uint32_t)((uint64_t)clock() * 100 / CLOCKS_PER_SEC)); }   /* CLOCKS_PER_SEC 100 */
static void f_rand(qd_t *q) { RET(rand() & 0x7FFFFFFF); }
static void f_srand(qd_t *q) { srand(A(0)); }
static void f_random(qd_t *q) { RET(random() & 0x7FFFFFFF); }
static void f_srandom(qd_t *q) { srandom(A(0)); }
static void f_mach_absolute_time(qd_t *q)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    ret64(q, (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec);
}
static void f_mach_timebase_info(qd_t *q) { qd_w32(q, A(0), 1); qd_w32(q, A(0) + 4, 1); RET(0); }

/* struct tm: 9 ints, tm_gmtoff (long), tm_zone (char *) = 44 bytes */
static uint32_t tm_buf;
static void put_tm(qd_t *q, uint32_t a, const struct tm *t)
{
    int v[9] = { t->tm_sec, t->tm_min, t->tm_hour, t->tm_mday, t->tm_mon, t->tm_year, t->tm_wday, t->tm_yday, t->tm_isdst };
    for (int i = 0; i < 9; i++) qd_w32(q, a + 4 * i, (uint32_t)v[i]);
    qd_w32(q, a + 36, (uint32_t)t->tm_gmtoff);
    qd_w32(q, a + 40, 0);
}
static void get_tm(qd_t *q, uint32_t a, struct tm *t)
{
    memset(t, 0, sizeof *t);
    t->tm_sec = (int)qd_r32(q, a); t->tm_min = (int)qd_r32(q, a + 4); t->tm_hour = (int)qd_r32(q, a + 8);
    t->tm_mday = (int)qd_r32(q, a + 12); t->tm_mon = (int)qd_r32(q, a + 16); t->tm_year = (int)qd_r32(q, a + 20);
    t->tm_wday = (int)qd_r32(q, a + 24); t->tm_yday = (int)qd_r32(q, a + 28); t->tm_isdst = (int)qd_r32(q, a + 32);
}
static void tm_conv(qd_t *q, int local, uint32_t out)
{
    time_t t = (time_t)(int32_t)qd_r32(q, A(0));
    struct tm r;
    if (local) localtime_r(&t, &r); else gmtime_r(&t, &r);
    if (!out) { if (!tm_buf) tm_buf = qd_data_alloc(q, 44, 4); out = tm_buf; }
    put_tm(q, out, &r);
    RET(out);
}
static void f_localtime(qd_t *q) { tm_conv(q, 1, 0); }
static void f_gmtime(qd_t *q) { tm_conv(q, 0, 0); }
static void f_localtime_r(qd_t *q) { tm_conv(q, 1, A(1)); }
static void f_gmtime_r(qd_t *q) { tm_conv(q, 0, A(1)); }
static void f_mktime(qd_t *q) { struct tm t; get_tm(q, A(0), &t); time_t r = mktime(&t); put_tm(q, A(0), &t); RET(r); }
static void f_strftime(qd_t *q) { struct tm t; get_tm(q, A(3), &t); RET(strftime((char *)P(0), A(1), S(2), &t)); }
static uint32_t ctime_buf;
static void put_ctime(qd_t *q, const struct tm *t)
{
    char b[32];
    strftime(b, sizeof b, "%a %b %e %H:%M:%S %Y\n", t);
    if (!ctime_buf) ctime_buf = qd_data_alloc(q, 32, 4);
    memcpy(qd_ptr(q, ctime_buf), b, strlen(b) + 1);
    RET(ctime_buf);
}
static void f_asctime(qd_t *q) { struct tm t; get_tm(q, A(0), &t); put_ctime(q, &t); }
static void f_ctime(qd_t *q) { time_t v = (time_t)(int32_t)qd_r32(q, A(0)); struct tm t; localtime_r(&v, &t); put_ctime(q, &t); }
static void f_setlocale(qd_t *q)
{
    static uint32_t c;
    if (!c) c = qd_strdup(q, "C");
    RET(c);
}
/* nl_langinfo: CODESET (0) is UTF-8, the rest empty */
static void f_nl_langinfo(qd_t *q)
{
    static uint32_t u, e;
    if (!u) { u = qd_strdup(q, "UTF-8"); e = qd_strdup(q, ""); }
    RET(A(0) == 0 ? u : e);
}
/* cooperative threads end only by themselves: a cancel request is accepted and not acted on */
static void f_pthread_cancel(qd_t *q) { RET(0); }

/* ---- maths: doubles in f1, f2 ---- */
#define M1(n) static void f_##n(qd_t *q) { qd_fret(q, n(qd_farg(q, 0))); }
#define M2(n) static void f_##n(qd_t *q) { qd_fret(q, n(qd_farg(q, 0), qd_farg(q, 1))); }
#define M1F(n) static void f_##n##f(qd_t *q) { qd_fret(q, (double)n##f((float)qd_farg(q, 0))); }
M1(sin) M1(cos) M1(tan) M1(asin) M1(acos) M1(atan) M1(sinh) M1(cosh) M1(tanh) M1(exp) M1(log) M1(log10)
M1(sqrt) M1(floor) M1(ceil) M1(fabs) M1(round) M1(trunc) M1(log2) M1(exp2) M1(rint) M1(cbrt)
M2(pow) M2(atan2) M2(fmod) M2(hypot) M2(fmin) M2(fmax)
M1F(sin) M1F(cos) M1F(tan) M1F(sqrt) M1F(floor) M1F(ceil) M1F(fabs) M1F(atan) M1F(exp) M1F(log) M1F(acos) M1F(asin)
static void f_powf(qd_t *q) { qd_fret(q, (double)powf((float)qd_farg(q, 0), (float)qd_farg(q, 1))); }
static void f_atan2f(qd_t *q) { qd_fret(q, (double)atan2f((float)qd_farg(q, 0), (float)qd_farg(q, 1))); }
static void f_fmodf(qd_t *q) { qd_fret(q, (double)fmodf((float)qd_farg(q, 0), (float)qd_farg(q, 1))); }
static void f_ldexp(qd_t *q) { qd_fret(q, ldexp(qd_farg(q, 0), (int)A(2))); }   /* the double takes words 0-1 */
static void f_frexp(qd_t *q) { int e; qd_fret(q, frexp(qd_farg(q, 0), &e)); qd_w32(q, A(2), (uint32_t)e); }
static void f_modf(qd_t *q) { double i, f = modf(qd_farg(q, 0), &i); uint64_t b; memcpy(&b, &i, 8); qd_w32(q, A(2), (uint32_t)(b >> 32)); qd_w32(q, A(2) + 4, (uint32_t)b); qd_fret(q, f); }
static void f_lround(qd_t *q) { RET((int32_t)lround(qd_farg(q, 0))); }

/* qsort / bsearch call back into PowerPC */
static qd_t *sort_q;
static uint32_t sort_cmp;
static uint8_t *sort_base;
static int sort_compare(const void *a, const void *b)
{
    uint32_t args[2] = { (uint32_t)((const uint8_t *)a - sort_q->mem), (uint32_t)((const uint8_t *)b - sort_q->mem) };
    return (int32_t)qd_call(sort_q, sort_cmp, 2, args);
}
static void f_qsort(qd_t *q)
{
    /* the elements are sorted in place in PowerPC memory: pointers stay PowerPC addresses */
    qd_t *oq = sort_q; uint32_t oc = sort_cmp;
    sort_q = q; sort_cmp = A(3); sort_base = qd_ptr(q, A(0));
    qsort(sort_base, A(1), A(2), sort_compare);
    sort_q = oq; sort_cmp = oc;
}
static void f_bsearch(qd_t *q)
{
    qd_t *oq = sort_q; uint32_t oc = sort_cmp;
    sort_q = q; sort_cmp = A(4);
    void *r = bsearch(P(0), P(1), A(2), A(3), sort_compare);
    sort_q = oq; sort_cmp = oc;
    RET(gp(q, r));
}

/* ---- pthread (single-threaded for now: locks always succeed) ---- */
static void f_zero(qd_t *q) { RET(0); }
/* thread-specific data: one row per thread slot (thread ids are 0x8F3FF000 + 0x10 * slot) */
static uint32_t pthread_keys[32][256];
static int nkeys;
static uint32_t *tsd_row(qd_t *q) { return pthread_keys[((qd_thread_self(q) - 0x8F3FF000u) >> 4) & 31]; }
void qd_tsd_reset(uint32_t id) { memset(pthread_keys[((id - 0x8F3FF000u) >> 4) & 31], 0, sizeof pthread_keys[0]); }
static void f_pthread_key_create(qd_t *q) { qd_w32(q, A(0), (uint32_t)nkeys); nkeys = (nkeys + 1) & 255; RET(0); }
static void f_pthread_getspecific(qd_t *q) { RET(tsd_row(q)[A(0) & 255]); }
static void f_pthread_setspecific(qd_t *q)
{
    if (getenv("QRX_DARWIN_TRACE_STACK"))
        fprintf(stderr, "qrx-darwin: setspecific(%u, %x) self %x lr %x\n", A(0), A(1), qd_thread_self(q), q->p.cpu.lr);
    tsd_row(q)[A(0) & 255] = A(1); RET(0);
}
/* ---- OSAtomic: the PowerPC threads are host threads, so these are real atomics on the big-endian words ---- */
static uint32_t *aw(qd_t *q, uint32_t a) { return (uint32_t *)(void *)qd_ptr(q, a); }
static int cas_be(qd_t *q, uint32_t a, uint32_t old, uint32_t nw)
{
    uint32_t o = __builtin_bswap32(old);
    return __atomic_compare_exchange_n(aw(q, a), &o, __builtin_bswap32(nw), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}
static uint32_t load_be(qd_t *q, uint32_t a) { return __builtin_bswap32(__atomic_load_n(aw(q, a), __ATOMIC_SEQ_CST)); }
static void f_OSAtomicCompareAndSwap32(qd_t *q) { qd_ret(q, cas_be(q, qd_arg(q, 2), qd_arg(q, 0), qd_arg(q, 1))); }
enum { OP_ADD, OP_OR, OP_AND, OP_XOR };
static void atomic_op(qd_t *q, int op, uint32_t v, uint32_t a, int orig)
{
    uint32_t o, n;
    do {
        o = load_be(q, a);
        n = op == OP_ADD ? o + v : op == OP_OR ? (o | v) : op == OP_AND ? (o & v) : (o ^ v);
    } while (!cas_be(q, a, o, n));
    qd_ret(q, orig ? o : n);
}
static void f_OSAtomicAdd32(qd_t *q) { atomic_op(q, OP_ADD, qd_arg(q, 0), qd_arg(q, 1), 0); }
static void f_OSAtomicIncrement32(qd_t *q) { atomic_op(q, OP_ADD, 1, qd_arg(q, 0), 0); }
static void f_OSAtomicDecrement32(qd_t *q) { atomic_op(q, OP_ADD, (uint32_t)-1, qd_arg(q, 0), 0); }
static void f_OSAtomicOr32(qd_t *q) { atomic_op(q, OP_OR, qd_arg(q, 0), qd_arg(q, 1), 0); }
static void f_OSAtomicAnd32(qd_t *q) { atomic_op(q, OP_AND, qd_arg(q, 0), qd_arg(q, 1), 0); }
static void f_OSAtomicXor32(qd_t *q) { atomic_op(q, OP_XOR, qd_arg(q, 0), qd_arg(q, 1), 0); }
static void f_OSAtomicOr32Orig(qd_t *q) { atomic_op(q, OP_OR, qd_arg(q, 0), qd_arg(q, 1), 1); }
static void f_OSAtomicAnd32Orig(qd_t *q) { atomic_op(q, OP_AND, qd_arg(q, 0), qd_arg(q, 1), 1); }
static void f_OSAtomicXor32Orig(qd_t *q) { atomic_op(q, OP_XOR, qd_arg(q, 0), qd_arg(q, 1), 1); }
/* 64-bit: (amount high, low, address) -> the new value in r3:r4, under a lock */
static pthread_mutex_t atomic64_lock = PTHREAD_MUTEX_INITIALIZER;
static void f_OSAtomicAdd64(qd_t *q)
{
    uint32_t a = qd_arg(q, 2);
    pthread_mutex_lock(&atomic64_lock);
    uint64_t v = ((uint64_t)qd_r32(q, a) << 32 | qd_r32(q, a + 4)) + ((uint64_t)qd_arg(q, 0) << 32 | qd_arg(q, 1));
    qd_w32(q, a, (uint32_t)(v >> 32));
    qd_w32(q, a + 4, (uint32_t)v);
    pthread_mutex_unlock(&atomic64_lock);
    q->p.cpu.gpr[4] = (uint32_t)v;
    qd_ret(q, (uint32_t)(v >> 32));
}
/* CompareAndSwap64(old high, low, new high, low, address) */
static void f_OSAtomicCompareAndSwap64(qd_t *q)
{
    uint32_t a = qd_arg(q, 4);
    pthread_mutex_lock(&atomic64_lock);
    int ok = qd_r32(q, a) == qd_arg(q, 0) && qd_r32(q, a + 4) == qd_arg(q, 1);
    if (ok) { qd_w32(q, a, qd_arg(q, 2)); qd_w32(q, a + 4, qd_arg(q, 3)); }
    pthread_mutex_unlock(&atomic64_lock);
    qd_ret(q, ok);
}
/* bit n counts from the most significant bit of the byte at address + n/8 */
static void test_bit(qd_t *q, int set)
{
    uint32_t n = qd_arg(q, 0);
    uint8_t *b = qd_ptr(q, qd_arg(q, 1) + (n >> 3)), m = (uint8_t)(0x80u >> (n & 7));
    uint8_t o = set ? __atomic_fetch_or(b, m, __ATOMIC_SEQ_CST) : __atomic_fetch_and(b, (uint8_t)~m, __ATOMIC_SEQ_CST);
    qd_ret(q, (o & m) != 0);
}
static void f_OSAtomicTestAndSet(qd_t *q) { test_bit(q, 1); }
static void f_OSAtomicTestAndClear(qd_t *q) { test_bit(q, 0); }
static void f_OSMemoryBarrier(qd_t *q) { (void)q; __atomic_thread_fence(__ATOMIC_SEQ_CST); }
static void f_OSSpinLockTry(qd_t *q) { qd_ret(q, cas_be(q, qd_arg(q, 0), 0, 1)); }
static void f_OSSpinLockLock(qd_t *q)
{
    while (!cas_be(q, qd_arg(q, 0), 0, 1)) qd_yield(q, 0);
}
static void f_OSSpinLockUnlock(qd_t *q) { __atomic_store_n(aw(q, qd_arg(q, 0)), 0, __ATOMIC_SEQ_CST); }
static void f_pthread_equal(qd_t *q) { qd_ret(q, qd_arg(q, 0) == qd_arg(q, 1)); }
/* kill: signals to this process are ignored, others are refused */
static void f_kill(qd_t *q)
{
    uint32_t pid = qd_arg(q, 0), sig = qd_arg(q, 1);
    if (pid == (uint32_t)getpid()) { qd_ret(q, 0); return; }
    /* Signal 0 is an existence probe (stale lock files): ask the host. */
    if (sig == 0 && (int32_t)pid > 0 && kill((pid_t)pid, 0) == 0) { qd_ret(q, 0); return; }
    qd_set_errno(q, 3); qd_ret(q, (uint32_t)-1);
}
static void f_pthread_main_np(qd_t *q) { qd_ret(q, qd_thread_self(q) == 0x8F3FF000u); }
/* a thread's stack, as the thread was created with (JavaScriptCore's parser and collector measure against it) */
static void f_pthread_get_stackaddr_np(qd_t *q)
{
    uint32_t top, size;
    qd_thread_stack(A(0), &top, &size);
    if (getenv("QRX_DARWIN_TRACE_STACK"))
        fprintf(stderr, "qrx-darwin: stackaddr(%x) = %x sp %x self %x lr %x\n", A(0), top, q->p.cpu.gpr[1], qd_thread_self(q), q->p.cpu.lr);
    qd_ret(q, top);
}
static void f_pthread_get_stacksize_np(qd_t *q)
{
    uint32_t top, size;
    qd_thread_stack(A(0), &top, &size);
    qd_ret(q, size);
}
/* confstr: the per-user temporary and cache folders */
static void f_confstr(qd_t *q)
{
    const char *v = qd_arg(q, 0) == 65537 ? "/tmp/" : qd_arg(q, 0) == 65538 ? "/tmp/" : qd_arg(q, 0) == 1 ? "/usr/bin:/bin:/usr/sbin:/sbin" : NULL;
    if (!v) { qd_ret(q, 0); return; }
    uint32_t buf = qd_arg(q, 1), len = qd_arg(q, 2), n = (uint32_t)strlen(v) + 1;
    if (buf && len) { uint32_t k = n < len ? n : len; memcpy(qd_ptr(q, buf), v, k); qd_ptr(q, buf)[k - 1] = 0; }
    qd_ret(q, n);
}
static void f_CRCopyCrashHistory(qd_t *q) { qd_ret(q, 0); }
/* the library versions a program was linked with and runs with: recent enough for the paths of current programs */
static void f_NSVersionOfLinkTimeLibrary(qd_t *q) { qd_ret(q, 0x02200000); }
static void f_pthread_self(qd_t *q) { RET(qd_thread_self(q)); }
/* pthread_create(pthread_t *, attr, start, arg) */
static void f_pthread_create(qd_t *q)
{
    uint32_t id = getenv("QRX_DARWIN_NO_THREADS") ? 0x8F3FF800u : qd_thread_create(q, A(2), A(3));
    if (getenv("QRX_DARWIN_TRACE_STACK"))
        fprintf(stderr, "qrx-darwin: pthread_create(%x, %x) = %x lr %x\n", A(2), A(3), id, q->p.cpu.lr);
    if (!id) { RET(35); return; }      /* EAGAIN */
    if (A(0)) qd_w32(q, A(0), id);
    RET(0);
}
static void f_pthread_join(qd_t *q)
{
    uint32_t r;
    int e = qd_thread_join(q, A(0), &r);
    if (!e && A(1)) qd_w32(q, A(1), r);
    RET(e);
}
static void f_pthread_exit(qd_t *q) { qd_thread_exit(q, A(0)); }
static void f_pthread_cond_wait(qd_t *q) { qd_yield(q, 0.001); RET(0); }     /* a wakeup; callers re-check */
static void f_pthread_cond_timedwait(qd_t *q) { qd_yield(q, 0.001); RET(0); }
static void f_sched_yield(qd_t *q) { qd_yield(q, 0); RET(0); }
static void f_pthread_once(qd_t *q)
{
    if (qd_r32(q, A(0) + 4) != 1) {
        qd_w32(q, A(0) + 4, 1);
        uint32_t none = 0;
        qd_call(q, A(1), 0, &none);
    }
    RET(0);
}

/* ---- dyld, keymgr, cthreads, Mach: what crt1 and the C++ runtime ask for ---- */
static uint32_t keymgr[16];
/* __keymgr_global as on Mac OS X 10.4: +8 points to the keymgr info, whose 16-bit major version at +4 tells
 * crt code (Opera's launcher) that __cxa_atexit exists (version 4) */
static void init_keymgr_global(qd_t *q, uint32_t a)
{
    memset(qd_ptr(q, a), 0, 64);
    qd_w32(q, a + 8, a + 16);
    qd_w32(q, a + 16, 8);
    qd_w16(q, a + 20, 4);
}
static void f_keymgr_get(qd_t *q) { RET(keymgr[A(0) & 15]); }
static void f_keymgr_set(qd_t *q) { keymgr[A(0) & 15] = A(1); RET(0); }
static void f_dyld_register(qd_t *q) { RET(0); }
static void f_NSGetExecutablePath(qd_t *q)
{
    size_t n = strlen(q->exe_path);
    uint32_t sz = qd_r32(q, A(1));
    if (n + 1 > sz) { qd_w32(q, A(1), (uint32_t)n + 1); RET(-1); return; }
    memcpy(P(0), q->exe_path, n + 1);
    RET(0);
}
static void f_zero_ret(qd_t *q) { RET(0); }
/* CoreAnimation's CF view (Safari's Cover Flow): no renderer here, a plain CF object stands in so the
 * view initialises (and later CFReleases it); the other CACFView calls stay unimplemented no-ops */
static void f_CACFViewCreate(qd_t *q) { RET(qd_cf_dict(q)); }
static void f_cgs_conn(qd_t *q) { q->p.cpu.gpr[3] = 1; }
static void f_mach_task_self(qd_t *q) { RET(0x103); }

/* ---- Multiprocessing Services (CarbonCore): semaphores and critical regions over the green threads.
 * A semaphore is {value, max} in PowerPC memory; waits yield until it can be taken or the time is up. ---- */
static double mp_deadline(int32_t d)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    double now = ts.tv_sec + ts.tv_nsec / 1e9;
    if (d == 0x7FFFFFFF) return 1e300;                      /* kDurationForever */
    return now + (d >= 0 ? d / 1000.0 : -d / 1e6);          /* ms, or -µs */
}
static double mp_now(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec + ts.tv_nsec / 1e9; }
static void f_MPCreateSemaphore(qd_t *q)        /* (max, initial, MPSemaphoreID *) */
{
    uint32_t s = qd_malloc(q, 8);
    qd_w32(q, s, A(1));
    qd_w32(q, s + 4, A(0));
    if (A(2)) qd_w32(q, A(2), s);
    RET(0);
}
static void f_MPDeleteSemaphore(qd_t *q) { if (A(0)) qd_free(q, A(0)); RET(0); }
static void f_MPSignalSemaphore(qd_t *q)
{
    uint32_t s = A(0), v = qd_r32(q, s);
    if (v >= qd_r32(q, s + 4)) { RET((uint32_t)-29276); return; }   /* kMPInsufficientResourcesErr */
    qd_w32(q, s, v + 1);
    RET(0);
}
static void f_MPWaitOnSemaphore(qd_t *q)        /* (id, Duration) */
{
    uint32_t s = A(0);
    double until = mp_deadline((int32_t)A(1));
    while (!qd_r32(q, s)) {
        if (mp_now() >= until) { RET((uint32_t)-29273); return; }  /* kMPTimeoutErr */
        qd_yield(q, 0.001);
    }
    qd_w32(q, s, qd_r32(q, s) - 1);
    RET(0);
}
/* critical regions: {owner thread, depth} */
static void f_MPCreateCriticalRegion(qd_t *q) { uint32_t c = qd_malloc(q, 8); qd_w32(q, c, 0); qd_w32(q, c + 4, 0); if (A(0)) qd_w32(q, A(0), c); RET(0); }
static void f_MPDeleteCriticalRegion(qd_t *q) { if (A(0)) qd_free(q, A(0)); RET(0); }
static void f_MPEnterCriticalRegion(qd_t *q)
{
    uint32_t c = A(0), me = qd_thread_self(q) + 1;
    double until = mp_deadline((int32_t)A(1));
    while (qd_r32(q, c + 4) && qd_r32(q, c) != me) {
        if (mp_now() >= until) { RET((uint32_t)-29273); return; }
        qd_yield(q, 0.001);
    }
    qd_w32(q, c, me);
    qd_w32(q, c + 4, qd_r32(q, c + 4) + 1);
    RET(0);
}
static void f_MPExitCriticalRegion(qd_t *q)
{
    uint32_t c = A(0), d = qd_r32(q, c + 4);
    if (d) qd_w32(q, c + 4, d - 1);
    if (d <= 1) qd_w32(q, c, 0);
    RET(0);
}
static void f_MPYield(qd_t *q) { qd_yield(q, 0); }
static void f_MPProcessors(qd_t *q) { RET(1); }
static void f_MPCurrentTaskID(qd_t *q) { RET(qd_thread_self(q) + 1); }
static void f_MPLibraryIsLoaded(qd_t *q) { RET(1); }


static void f_ptrace(qd_t *q) { RET(0); }               /* PT_DENY_ATTACH and friends: nothing to deny */
/* Mach ports inside the program: names from 0x2007 in steps of 4, each with a queue of messages, so that threads
 * can talk with mach_msg (an RPC sends to another thread's port and waits for the answer on its reply port) */
static uint32_t next_port = 0x2003;
#define MAX_PORTS 1024
typedef struct kmsg { struct kmsg *next; uint32_t n; uint8_t b[]; } kmsg_t;
static struct { int used; kmsg_t *head, *tail; } ports[MAX_PORTS];
static int port_index(uint32_t name)
{
    if (name < 0x2007 || (name - 0x2007) % 4) return -1;
    uint32_t i = (name - 0x2007) / 4;
    return i < MAX_PORTS && ports[i].used ? (int)i : -1;
}
static uint32_t port_new(void)
{
    next_port += 4;
    uint32_t i = (next_port - 0x2007) / 4;
    if (i < MAX_PORTS) ports[i].used = 1;
    return next_port;
}
static void port_free(uint32_t name)
{
    int i = port_index(name);
    if (i < 0) return;
    for (kmsg_t *m = ports[i].head, *n; m; m = n) { n = m->next; free(m); }
    ports[i].head = ports[i].tail = NULL;
    ports[i].used = 0;
}
static void f_mach_port_allocate(qd_t *q) { if (A(2)) qd_w32(q, A(2), port_new()); RET(0); }
static void f_mach_port_destroy(qd_t *q) { port_free(A(1)); RET(0); }
/* mach_port_mod_refs(task, name, right, delta): the receive right (1) going away frees the port */
static void f_mach_port_mod_refs(qd_t *q) { if (A(2) == 1 && (int32_t)A(3) < 0) port_free(A(1)); RET(0); }


static void f_roundf(qd_t *q) { qd_fret(q, roundf((float)qd_farg(q, 0))); }
static void f_lroundf(qd_t *q) { RET((uint32_t)lroundf((float)qd_farg(q, 0))); }
static void f_issetugid(qd_t *q) { RET(0); }
/* Mach IPC: no other tasks or services to talk to; lookups fail as with a service that is not running */
static void f_bootstrap_look_up(qd_t *q) { if (A(2)) qd_w32(q, A(2), 0); RET(1102); }   /* BOOTSTRAP_UNKNOWN_SERVICE */
/* a reply port per thread */
static void f_mig_get_reply_port(qd_t *q)
{
    static uint32_t reply[64];
    uint32_t slot = (qd_thread_self(q) - 0x8F3FF000u) / 0x10;
    if (slot >= 64) slot = 0;
    if (port_index(reply[slot]) < 0) reply[slot] = port_new();
    RET(reply[slot]);
}
static void f_mach_reply_port(qd_t *q) { RET(port_new()); }
static void f_mig_put_reply_port(qd_t *q) { (void)q; }    /* the thread keeps its reply port */
static uint32_t msg_disp(uint32_t d) { return d == 19 || d == 20 || d == 17 ? 17 : d == 21 || d == 18 ? 18 : d; }   /* as received */
static void be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static double mono_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
/* mach_msg(msg, option, send_size, rcv_size, rcv_name, timeout, notify): MACH_SEND_MSG (1) queues the message on its
 * destination port (unknown ports: MACH_SEND_INVALID_DEST, as with no such service), the receiver sees the reply port as
 * remote and the destination as local; MACH_RCV_MSG (2) waits for a message (MACH_RCV_TIMEOUT 0x100: at most timeout ms) */
static void f_mach_msg(qd_t *q)
{
    uint32_t msg = A(0), opt = A(1), ssize = A(2), rsize = A(3), rname = A(4), tmo = A(5);
    int tr = getenv("QRX_DARWIN_TRACE_MACH") != NULL;
    if (opt & 1) {
        uint32_t bits = qd_r32(q, msg), dest = qd_r32(q, msg + 8), reply = qd_r32(q, msg + 12);
        int i = port_index(dest);
        if (tr) fprintf(stderr, "qrx-darwin: mach_msg send id %d to %x (reply %x, %u bytes)%s\n", (int32_t)qd_r32(q, msg + 20), dest, reply, ssize, i < 0 ? ": invalid" : "");
        if (i < 0 || ssize < 24 || ssize > (1u << 20)) { RET(0x10000003); return; }   /* MACH_SEND_INVALID_DEST */
        kmsg_t *m = malloc(sizeof *m + ssize);
        m->next = NULL;
        m->n = ssize;
        memcpy(m->b, qd_ptr(q, msg), ssize);
        be32(m->b, (bits & 0x80000000u) | msg_disp((bits >> 8) & 0x1F) | msg_disp(bits & 0x1F) << 8);
        be32(m->b + 4, ssize);
        be32(m->b + 8, reply);
        be32(m->b + 12, dest);
        if (ports[i].tail) ports[i].tail->next = m; else ports[i].head = m;
        ports[i].tail = m;
    }
    if (opt & 2) {
        double deadline = (opt & 0x100) ? mono_s() + tmo / 1000.0 : -1;
        int i;
        while ((i = port_index(rname)) >= 0 && !ports[i].head) {
            if (deadline >= 0 && mono_s() >= deadline) { RET(0x10004003); return; }   /* MACH_RCV_TIMED_OUT */
            qd_yield(q, 0.001);
        }
        if (i < 0) { RET(0x10004002); return; }                                  /* MACH_RCV_INVALID_NAME */
        kmsg_t *m = ports[i].head;
        if (m->n > rsize) {
            if (opt & 4) { if (rsize >= 8) qd_w32(q, msg + 4, m->n + 8); RET(0x10004004); return; }   /* MACH_RCV_LARGE: kept */
            ports[i].head = m->next;
            if (!ports[i].head) ports[i].tail = NULL;
            free(m);
            RET(0x10004004);                                                     /* MACH_RCV_TOO_LARGE */
            return;
        }
        memcpy(qd_ptr(q, msg), m->b, m->n);
        if (rsize >= m->n + 8) { qd_w32(q, msg + m->n, 0); qd_w32(q, msg + m->n + 4, 8); }   /* the format 0 trailer */
        if (tr) fprintf(stderr, "qrx-darwin: mach_msg received id %d on %x\n", (int32_t)qd_r32(q, msg + 20), rname);
        ports[i].head = m->next;
        if (!ports[i].head) ports[i].tail = NULL;
        free(m);
    }
    RET(0);
}
static void f_mach_error_string(qd_t *q)
{
    static uint32_t s[4];
    uint32_t e = A(0);
    int k = e == 1102 ? 0 : e == 0x10000003 ? 1 : e == 0 ? 2 : 3;
    static const char *const t[] = { "(ipc/bootstrap) unknown service", "(ipc/send) invalid destination port", "(os/kern) successful", "(os/kern) failure" };
    if (!s[k]) s[k] = qd_strdup(q, t[k]);
    RET(s[k]);
}


/* mach host queries: one PowerPC G4 with 512 MB */
static void f_mach_host_self(qd_t *q) { RET(0x107); }
static void f_host_info(qd_t *q)
{
    uint32_t flavor = A(1), info = A(2), cnt = A(3), n = cnt ? qd_r32(q, cnt) : 0;
    if (flavor != 1 || n < 5) { RET(4); return; }          /* KERN_INVALID_ARGUMENT */
    uint32_t v[12] = { 1, 1, 512u << 20, 18, 10, 0, 1, 1, 1, 1, 0, 512u << 20 };
    if (n > 12) n = 12;
    for (uint32_t i = 0; i < n; i++) qd_w32(q, info + 4 * i, v[i]);
    qd_w32(q, cnt, n);
    RET(0);
}
static void f___floatundisf(qd_t *q) { qd_fret(q, (float)(uint64_t)LL(0)); }
static void f___fixunssfdi(qd_t *q) { double d = qd_farg(q, 0); ret64(q, d <= 0 ? 0 : (uint64_t)d); }
static void f___fixsfdi(qd_t *q) { ret64(q, (uint64_t)(int64_t)qd_farg(q, 0)); }
static void f_log2f(qd_t *q) { qd_fret(q, log2f((float)qd_farg(q, 0))); }
static void f_exp2f(qd_t *q) { qd_fret(q, exp2f((float)qd_farg(q, 0))); }
/* the user database: one entry, the Mac user (struct passwd as on Darwin, 40 bytes) */
static uint32_t pw_entry(qd_t *q)
{
    static uint32_t pw;
    if (!pw) {
        const char *u = getenv("USER") ? getenv("USER") : "qrx", *r = getenv("QRX_DARWIN_HOME");
        char dir[4096];
        if (r) snprintf(dir, sizeof dir, "%s/Users/%s", r, u);
        else snprintf(dir, sizeof dir, "%s/.qrx-darwin/Users/%s", getenv("HOME") ? getenv("HOME") : "/tmp", u);
        pw = qd_malloc(q, 40);
        memset(qd_ptr(q, pw), 0, 40);
        qd_w32(q, pw, qd_strdup(q, u));
        qd_w32(q, pw + 4, qd_strdup(q, "*"));
        qd_w32(q, pw + 8, getuid());
        qd_w32(q, pw + 12, getgid());
        qd_w32(q, pw + 20, qd_strdup(q, ""));
        qd_w32(q, pw + 24, qd_strdup(q, "QRX User"));
        qd_w32(q, pw + 28, qd_strdup(q, dir));
        qd_w32(q, pw + 32, qd_strdup(q, "/bin/sh"));
    }
    return pw;
}
static void f_getpwuid(qd_t *q) { RET(pw_entry(q)); }
static void f_getpwnam(qd_t *q) { RET(pw_entry(q)); }
/* getpwuid_r / getpwnam_r(key, struct passwd *, buffer, size, struct passwd **result): the one user */
static void f_getpw_r(qd_t *q)
{
    uint32_t pw = pw_entry(q);
    memcpy(qd_ptr(q, A(1)), qd_ptr(q, pw), 40);
    if (A(4)) qd_w32(q, A(4), A(1));
    RET(0);
}
/* CSCopyUserName(useShortName) */
static void f_CSCopyUserName(qd_t *q)
{
    uint32_t pw = pw_entry(q);
    RET(qd_cf_string(q, qd_str(q, qd_r32(q, pw + ((A(0) & 0xFF) ? 0 : 24)))));
}
static void f_arc4random(qd_t *q) { RET((uint32_t)random() ^ (uint32_t)random() << 16); }
static void f_arc4random_uniform(qd_t *q) { RET(A(0) ? ((uint32_t)random() ^ (uint32_t)random() << 16) % A(0) : 0); }
static void f_task_get_special_port(qd_t *q) { if (A(2)) qd_w32(q, A(2), 0); RET(5); }    /* KERN_FAILURE */
/* Apple System Log: messages go to stderr when QRX_DARWIN_ASL is set */
static void f_asl_new(qd_t *q) { RET(qd_malloc(q, 16)); }
static void f_asl_open(qd_t *q) { RET(qd_malloc(q, 16)); }
static void f_asl_set(qd_t *q) { RET(0); }
static void f_asl_free(qd_t *q) { (void)q; }
static void f_asl_close(qd_t *q) { (void)q; }
static void f_asl_log(qd_t *q)
{
    if (getenv("QRX_DARWIN_ASL")) {
        char *s = qd_format_objc(q, S(3), 4, 0);
        fprintf(stderr, "asl: %s\n", s ? s : "");
        free(s);
    }
    RET(0);
}
static void f_asl_vlog(qd_t *q) { RET(0); }
static void f_asl_send(qd_t *q) { RET(0); }
/* TECGetWebTextEncodings(region, buffer, max, *actual): none beyond what ICU offers */
static void f_TECGetWebTextEncodings(qd_t *q) { if (A(3)) qd_w32(q, A(3), 0); RET(0); }

static void f_vm_allocate(qd_t *q)        /* (task, &addr, size, anywhere) */
{
    uint32_t want = qd_r32(q, A(1)), a = !(A(3) & 1) ? qd_vm_alloc_at(q, want, A(2), 0) : qd_vm_alloc(q, A(2));
    qd_w32(q, A(1), a ? a : want);
    RET(a ? 0 : 3);                    /* KERN_NO_SPACE */
}
static void f_vm_deallocate(qd_t *q) { qd_vm_free(q, A(1), A(2)); RET(0); }
/* vm_map(task, &addr, size, mask, flags, object, offset (64 bits), copy, cur, max, inheritance): anonymous memory
   only (object 0), aligned to mask + 1 (JavaScriptCore's collector blocks) */
static void f_vm_map(qd_t *q)
{
    uint32_t size = (A(2) + 4095) & ~4095u, mask = A(3) | 4095, flags = A(4), a = 0;
    if (A(5)) { RET(4); return; }                         /* KERN_INVALID_ARGUMENT: no memory objects */
    if (!(flags & 1)) a = (qd_r32(q, A(1)) & ~mask) == qd_r32(q, A(1)) ? qd_vm_alloc_at(q, qd_r32(q, A(1)), size, 0) : 0;
    else {
        uint32_t raw = qd_vm_alloc(q, size + mask + 1);
        if (raw) {
            a = (raw + mask) & ~mask;
            if (a > raw) qd_vm_free(q, raw, a - raw);
            uint32_t end = raw + size + mask + 1;
            if (end > a + size) qd_vm_free(q, a + size, end - (a + size));
        }
    }
    if (!a) { RET(3); return; }                           /* KERN_NO_SPACE */
    memset(qd_ptr(q, a), 0, size);
    qd_w32(q, A(1), a);
    RET(0);
}
static void f_backtrace(qd_t *q) { RET(0); }
static void f_nextafter(qd_t *q) { qd_fret(q, nextafter(qd_farg(q, 0), qd_farg(q, 1))); }
static void f_nextafterf(qd_t *q) { qd_fret(q, nextafterf((float)qd_farg(q, 0), (float)qd_farg(q, 1))); }               /* no frames to report */
static void f_mmap(qd_t *q)        /* (addr, len, prot, flags, fd, off64) */
{
    uint32_t len = A(1), flags = A(3);
    int fd = (int)A(4);
    uint32_t a = 0;
    if (A(0))                                  /* the address asked for, if free (always with MAP_FIXED) */
        a = qd_vm_alloc_at(q, A(0) & ~4095u, len, flags & 0x10);
    if (!a && !(flags & 0x10)) a = qd_vm_alloc(q, len);
    if (!a) { qd_set_errno(q, 12); RET(-1); return; }
    if (!(flags & 0x1000) && fd >= 0) {        /* not MAP_ANON: read the file in */
        off_t off = (off_t)((uint64_t)A(5) << 32 | A(6));
        ssize_t r = pread(fd, qd_ptr(q, a), len, off);
        (void)r;
    }
    RET(a);
}
static void f_munmap(qd_t *q) { qd_vm_free(q, A(0), A(1)); RET(0); }
static void f_getpagesize(qd_t *q) { RET(4096); }
/* sysctl: the machine a PowerPC G4 Mac of the period would report */
static int sysctl_value(const char *name, uint64_t *v, const char **str)
{
    static const struct { const char *name; uint64_t v; const char *s; } t[] = {
        { "hw.ncpu", 1, 0 }, { "hw.activecpu", 1, 0 }, { "hw.availcpu", 1, 0 },
        { "hw.cpufrequency", 1000000000u, 0 }, { "hw.cpufrequency_max", 1000000000u, 0 },
        { "hw.busfrequency", 133000000u, 0 }, { "hw.tbfrequency", 33333333u, 0 },
        { "hw.physmem", 512u << 20, 0 }, { "hw.memsize", 512u << 20, 0 }, { "hw.usermem", 448u << 20, 0 },
        { "hw.pagesize", 4096, 0 }, { "hw.cachelinesize", 32, 0 }, { "hw.l1icachesize", 32768, 0 },
        { "hw.l1dcachesize", 32768, 0 }, { "hw.l2cachesize", 262144, 0 }, { "hw.l3cachesize", 0, 0 },
        { "hw.vectorunit", 0, 0 }, { "hw.optional.altivec", 0, 0 }, { "hw.byteorder", 4321, 0 },
        { "hw.cputype", 18, 0 }, { "hw.cpusubtype", 11, 0 },
        { "hw.machine", 0, "Power Macintosh" }, { "hw.model", 0, "PowerMac3,6" },
        { "kern.ostype", 0, "Darwin" }, { "kern.osrelease", 0, "8.11.0" }, { "kern.hostname", 0, "qrx" },
    };
    for (size_t i = 0; i < sizeof t / sizeof *t; i++)
        if (!strcmp(t[i].name, name)) { *v = t[i].v; *str = t[i].s; return 0; }
    return -1;
}
static void sysctl_reply(qd_t *q, const char *name, uint32_t old, uint32_t oldlenp)
{
    uint64_t v;
    const char *str;
    if (sysctl_value(name, &v, &str)) { qd_set_errno(q, 2); RET(-1); return; }
    uint32_t have = oldlenp ? qd_r32(q, oldlenp) : 0;
    if (str) {
        uint32_t n = (uint32_t)strlen(str) + 1;
        if (old && have) memcpy(qd_ptr(q, old), str, n < have ? n : have);
        if (oldlenp) qd_w32(q, oldlenp, n);
    } else if (old && have >= 8) {          /* numbers come back in the width the caller asks for */
        qd_w32(q, old, (uint32_t)(v >> 32));
        qd_w32(q, old + 4, (uint32_t)v);
        qd_w32(q, oldlenp, 8);
    } else {
        if (old && have >= 4) qd_w32(q, old, (uint32_t)v);
        if (oldlenp) qd_w32(q, oldlenp, 4);
    }
    RET(0);
}
static void f_sysctlbyname(qd_t *q) { sysctl_reply(q, qd_str(q, A(0)), A(1), A(2)); }
static void f_sysctl(qd_t *q)       /* (mib, miblen, old, oldlenp, new, newlen) */
{
    static const char *const hw[] = { [1] = "hw.machine", [2] = "hw.model", [3] = "hw.ncpu", [4] = "hw.byteorder",
        [5] = "hw.physmem", [6] = "hw.usermem", [7] = "hw.pagesize", [13] = "hw.vectorunit",
        [14] = "hw.busfrequency", [15] = "hw.cpufrequency", [16] = "hw.cachelinesize", [17] = "hw.l1icachesize",
        [18] = "hw.l1dcachesize", [20] = "hw.l2cachesize", [24] = "hw.memsize", [25] = "hw.availcpu" };
    static const char *const kern[] = { [1] = "kern.ostype", [2] = "kern.osrelease", [10] = "kern.hostname" };
    uint32_t a = A(1) >= 2 ? qd_r32(q, A(0)) : 0, b = A(1) >= 2 ? qd_r32(q, A(0) + 4) : 0;
    const char *n = NULL;
    if (a == 6 && b < sizeof hw / sizeof *hw) n = hw[b];
    if (a == 1 && b < sizeof kern / sizeof *kern) n = kern[b];
    if (!n) { qd_set_errno(q, 2); RET(-1); return; }
    sysctl_reply(q, n, A(2), A(3));
}
static void f_creat(qd_t *q) { char b[4096]; CHECK(open(host(q, A(0), b), O_CREAT | O_WRONLY | O_TRUNC, (mode_t)A(1))); }
static void f_fcntl(qd_t *q)        /* Darwin commands: only descriptor flags pass through */
{
    switch (A(1)) {
    case 0: CHECK(fcntl((int)A(0), F_DUPFD, (int)A(2))); return;
    case 1: CHECK(fcntl((int)A(0), F_GETFD)); return;
    case 2: CHECK(fcntl((int)A(0), F_SETFD, (int)A(2))); return;
    case 3: { int f = fcntl((int)A(0), F_GETFL); if (f < 0) { fail(q); RET(-1); return; }
              RET((uint32_t)(f & O_ACCMODE) | (qd_net_nonblock((int)A(0)) ? 4 : 0)); return; }   /* O_NONBLOCK 4 */
    case 4: qd_net_set_nonblock((int)A(0), A(2) & 4); RET(0); return;     /* F_SETFL: sockets keep it */
    default: RET(0); return;      /* F_SETFL, locks, F_NOCACHE, F_FULLFSYNC: accepted */
    }
}
static void f_fchmod(qd_t *q) { CHECK(fchmod((int)A(0), (mode_t)A(1))); }
static void f_ok0(qd_t *q) { RET(0); }
static void f_getrlimit(qd_t *q)    /* struct rlimit { rlim_t cur, max } with 64-bit rlim_t */
{
    qd_w32(q, A(1), 0x7FFFFFFF); qd_w32(q, A(1) + 4, 0xFFFFFFFF);
    qd_w32(q, A(1) + 8, 0x7FFFFFFF); qd_w32(q, A(1) + 12, 0xFFFFFFFF);
    RET(0);
}
static void f_system(qd_t *q) { fprintf(stderr, "qrx-darwin: system(\"%s\") not run\n", A(0) ? qd_str(q, A(0)) : ""); RET(A(0) ? 127 << 8 : 0); }
/* a thread's Mach port is its pthread id: the two convert into each other unchanged */
static void f_mach_thread_self(qd_t *q) { RET(qd_thread_self(q)); }
static void f_pthread_mach_thread_np(qd_t *q) { RET(A(0)); }
static void f_thread_suspend(qd_t *q) { RET(qd_thread_suspend(A(0), 1) ? 4 : 0); }     /* KERN_INVALID_ARGUMENT */
static void f_thread_resume(qd_t *q) { RET(qd_thread_suspend(A(0), 0) ? 4 : 0); }
/* thread_get_state(thread, flavor, state, count *): PPC_THREAD_STATE (1) = srr0, srr1, r0..r31, cr, xer, lr, ctr, mq, vrsave */
static void f_thread_get_state(qd_t *q)
{
    qrx_ppc_state_t c;
    uint32_t st = A(2), n = A(3) ? qd_r32(q, A(3)) : 0;
    if (A(1) != 1 || n < 40 || qd_thread_regs(q, A(0), &c)) { RET(4); return; }
    uint32_t w[40] = { c.pc, c.msr };
    for (int i = 0; i < 32; i++) w[2 + i] = c.gpr[i];
    w[34] = c.cr; w[35] = c.xer; w[36] = c.lr; w[37] = c.ctr; w[38] = 0; w[39] = c.vrsave;
    for (int i = 0; i < 40; i++) qd_w32(q, st + 4 * i, w[i]);
    qd_w32(q, A(3), 40);
    RET(0);
}
/* no network yet: socket() reports the network as down, lookups find nothing, and calls on a socket
 * that cannot exist fail; programs fall back to playing alone */
static void f_recvfrom(qd_t *q) { qd_set_errno(q, 35); RET(-1); }     /* EWOULDBLOCK */
static void f_net_down(qd_t *q) { qd_set_errno(q, 50); RET(-1); }     /* ENETDOWN */
static void f_badf(qd_t *q) { qd_set_errno(q, 9); RET(-1); }          /* EBADF */
static void f_null(qd_t *q) { RET(0); }
static void f_gethostname(qd_t *q)
{
    const char n[] = "qrx";
    if (A(0) && A(1)) { uint32_t k = A(1) < sizeof n ? A(1) : sizeof n; memcpy(P(0), n, k); }
    RET(0);
}
static void f_gethostid(qd_t *q) { RET(0x7F000001); }
static void f_inet_addr(qd_t *q)       /* dotted quad -> network order (big-endian here, as on the Mac) */
{
    unsigned a, b, c, d;
    const char *s = A(0) ? qd_str(q, A(0)) : "";
    RET(sscanf(s, "%u.%u.%u.%u", &a, &b, &c, &d) == 4 && a < 256 && b < 256 && c < 256 && d < 256
        ? a << 24 | b << 16 | c << 8 | d : 0xFFFFFFFFu);
}
/* select(n, r, w, e, timeout): nothing becomes ready; the sets are cleared and the timeout waited */
static void f_select(qd_t *q)
{
    uint32_t n = A(0), bytes = ((n + 31) / 32) * 4;
    for (int i = 1; i <= 3; i++) if (A(i) && bytes) memset(P(i), 0, bytes);
    if (A(4)) {
        uint32_t sec = qd_r32(q, A(4)), usec = qd_r32(q, A(4) + 4);
        if (sec || usec) qd_yield(q, sec + usec / 1e6 > 0.05 ? 0.05 : sec + usec / 1e6);
    }
    RET(0);
}

static void init_zero(qd_t *q, uint32_t a) { (void)q; (void)a; }

/* the errno word: libSystem exports both errno (data) and __error() (its address) */
static void init_errno(qd_t *q, uint32_t a) { q->errno_addr = a; }
static void f_error(qd_t *q)
{
    if (!q->errno_addr) q->errno_addr = qd_data_alloc(q, 4, 4);   /* no image imported _errno */
    RET(q->errno_addr);
}

void qd_libsystem_init(qd_t *q)
{
    (void)q;
}

/* ---- CommonCrypto SHA-256: CC_SHA256_CTX (104 bytes) holds the hash words, the byte count and one block ---- */
static const uint32_t sha_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
    0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
    0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
static void sha_block(uint32_t h[8], const uint8_t *p)
{
    uint32_t w[64], a, b, c, d, e, f, g, k;
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3), s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = h[0]; b = h[1]; c = h[2]; d = h[3]; e = h[4]; f = h[5]; g = h[6]; k = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = k + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + sha_k[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        k = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += k;
}
#undef ROR
typedef struct { uint32_t h[8]; uint64_t n; uint8_t buf[64]; } sha_t;
static void sha_load(qd_t *q, uint32_t a, sha_t *s) { for (int i = 0; i < 8; i++) s->h[i] = qd_r32(q, a + 4 * i); s->n = (uint64_t)qd_r32(q, a + 32) << 32 | qd_r32(q, a + 36); memcpy(s->buf, qd_ptr(q, a + 40), 64); }
static void sha_store(qd_t *q, uint32_t a, const sha_t *s) { for (int i = 0; i < 8; i++) qd_w32(q, a + 4 * i, s->h[i]); qd_w32(q, a + 32, (uint32_t)(s->n >> 32)); qd_w32(q, a + 36, (uint32_t)s->n); memcpy(qd_ptr(q, a + 40), s->buf, 64); }
static void sha_update(sha_t *s, const uint8_t *d, uint64_t n)
{
    while (n) {
        uint32_t used = (uint32_t)(s->n & 63), take = 64 - used;
        if (take > n) take = (uint32_t)n;
        memcpy(s->buf + used, d, take);
        s->n += take; d += take; n -= take;
        if (!(s->n & 63)) sha_block(s->h, s->buf);
    }
}
static void sha_final(sha_t *s, uint8_t out[32])
{
    uint64_t bits = s->n * 8;
    uint8_t pad[72] = { 0x80 }, len[8];
    uint32_t used = (uint32_t)(s->n & 63), np = used < 56 ? 56 - used : 120 - used;
    for (int i = 0; i < 8; i++) len[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha_update(s, pad, np);
    sha_update(s, len, 8);
    for (int i = 0; i < 32; i++) out[i] = (uint8_t)(s->h[i / 4] >> (24 - 8 * (i % 4)));
}
/* ---- CommonCrypto MD5: CC_MD5_CTX (92 bytes) holds the four words, the byte count and one block ---- */
typedef struct { uint32_t h[4]; uint64_t n; uint8_t buf[64]; } md5_t;
#define ROL(x, c) (((x) << (c)) | ((x) >> (32 - (c))))
static void md5_block(uint32_t h[4], const uint8_t *p)
{
    static const uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af,
        0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa,
        0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8,
        0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97,
        0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
        0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391 };
    static const uint8_t R[64] = { 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
        5, 9, 14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21 };
    uint32_t w[16], a = h[0], b = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 16; i++) w[i] = p[4 * i] | (uint32_t)p[4 * i + 1] << 8 | (uint32_t)p[4 * i + 2] << 16 | (uint32_t)p[4 * i + 3] << 24;
    for (int i = 0; i < 64; i++) {
        uint32_t f; int g;
        if (i < 16) { f = (b & c) | (~b & d); g = i; }
        else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) & 15; }
        else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) & 15; }
        else { f = c ^ (b | ~d); g = (7 * i) & 15; }
        uint32_t t = d; d = c; c = b;
        b = b + ROL(a + f + K[i] + w[g], R[i]);
        a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
}
#undef ROL
static void md5_update(md5_t *s, const uint8_t *d, uint64_t n)
{
    while (n) {
        uint32_t used = (uint32_t)(s->n & 63), take = 64 - used;
        if (take > n) take = (uint32_t)n;
        memcpy(s->buf + used, d, take);
        s->n += take; d += take; n -= take;
        if (!(s->n & 63)) md5_block(s->h, s->buf);
    }
}
static void md5_final(md5_t *s, uint8_t out[16])
{
    uint64_t bits = s->n * 8;
    uint8_t pad[72] = { 0x80 }, len[8];
    uint32_t used = (uint32_t)(s->n & 63), np = used < 56 ? 56 - used : 120 - used;
    for (int i = 0; i < 8; i++) len[i] = (uint8_t)(bits >> (8 * i));
    md5_update(s, pad, np);
    md5_update(s, len, 8);
    for (int i = 0; i < 16; i++) out[i] = (uint8_t)(s->h[i / 4] >> (8 * (i % 4)));
}
static const md5_t md5_iv = { { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476 }, 0, { 0 } };
static void md5_load(qd_t *q, uint32_t a, md5_t *s) { for (int i = 0; i < 4; i++) s->h[i] = qd_r32(q, a + 4 * i); s->n = (uint64_t)qd_r32(q, a + 16) << 32 | qd_r32(q, a + 20); memcpy(s->buf, qd_ptr(q, a + 24), 64); }
static void md5_store(qd_t *q, uint32_t a, const md5_t *s) { for (int i = 0; i < 4; i++) qd_w32(q, a + 4 * i, s->h[i]); qd_w32(q, a + 16, (uint32_t)(s->n >> 32)); qd_w32(q, a + 20, (uint32_t)s->n); memcpy(qd_ptr(q, a + 24), s->buf, 64); }
static void f_CC_MD5_Init(qd_t *q) { if (A(0)) md5_store(q, A(0), &md5_iv); RET(1); }
static void f_CC_MD5_Update(qd_t *q)
{
    md5_t s;
    if (!A(0)) { RET(0); return; }
    md5_load(q, A(0), &s);
    if (A(2)) md5_update(&s, qd_ptr(q, A(1)), A(2));
    md5_store(q, A(0), &s);
    RET(1);
}
static void f_CC_MD5_Final(qd_t *q)   /* (unsigned char *md, CC_MD5_CTX *) */
{
    md5_t s;
    uint8_t out[16];
    if (!A(1)) { RET(0); return; }
    md5_load(q, A(1), &s);
    md5_final(&s, out);
    if (A(0)) memcpy(qd_ptr(q, A(0)), out, 16);
    RET(1);
}
static void f_CC_MD5(qd_t *q)         /* (data, len, md) -> md */
{
    md5_t s = md5_iv;
    uint8_t out[16];
    if (A(1)) md5_update(&s, qd_ptr(q, A(0)), A(1));
    md5_final(&s, out);
    if (A(2)) memcpy(qd_ptr(q, A(2)), out, 16);
    RET(A(2));
}
static void f_CC_SHA256_Init(qd_t *q)
{
    static const uint32_t iv[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    sha_t s = { { 0 }, 0, { 0 } };
    memcpy(s.h, iv, sizeof iv);
    if (A(0)) sha_store(q, A(0), &s);
    RET(1);
}
static void f_CC_SHA256_Update(qd_t *q)
{
    sha_t s;
    if (!A(0)) { RET(0); return; }
    sha_load(q, A(0), &s);
    if (A(2)) sha_update(&s, qd_ptr(q, A(1)), A(2));
    sha_store(q, A(0), &s);
    RET(1);
}
static void f_CC_SHA256_Final(qd_t *q)   /* (unsigned char *md, CC_SHA256_CTX *) */
{
    sha_t s;
    uint8_t out[32];
    if (!A(1)) { RET(0); return; }
    sha_load(q, A(1), &s);
    sha_final(&s, out);
    if (A(0)) memcpy(qd_ptr(q, A(0)), out, 32);
    RET(1);
}
static void f_CC_SHA256(qd_t *q)         /* (data, len, md) -> md */
{
    sha_t s = { { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 }, 0, { 0 } };
    uint8_t out[32];
    if (A(1)) sha_update(&s, qd_ptr(q, A(0)), A(1));
    sha_final(&s, out);
    if (A(2)) memcpy(qd_ptr(q, A(2)), out, 32);
    RET(A(2));
}


/* ---- zlib through the host's library: the PowerPC z_stream (56 bytes, big-endian) is mirrored
 * into a host stream kept per guest address; only the counters and pointers cross over ---- */
#include <zlib.h>
#define ZS_MAX 64
static struct { uint32_t g; z_stream z; int inflate; } zs_tab[ZS_MAX];

static z_stream *zs_find(uint32_t g)
{
    for (int i = 0; i < ZS_MAX; i++)
        if (zs_tab[i].g == g)
            return &zs_tab[i].z;
    return NULL;
}

static z_stream *zs_new(uint32_t g, int inflate)
{
    z_stream *z = zs_find(g);
    if (z) {                                   /* a stream initialised twice without End */
        for (int i = 0; i < ZS_MAX; i++)
            if (zs_tab[i].g == g) {
                if (zs_tab[i].inflate) inflateEnd(z); else deflateEnd(z);
                zs_tab[i].g = 0;
            }
    }
    for (int i = 0; i < ZS_MAX; i++)
        if (!zs_tab[i].g) {
            zs_tab[i].g = g;
            zs_tab[i].inflate = inflate;
            memset(&zs_tab[i].z, 0, sizeof(z_stream));
            return &zs_tab[i].z;
        }
    return NULL;
}

static void zs_drop(uint32_t g)
{
    for (int i = 0; i < ZS_MAX; i++)
        if (zs_tab[i].g == g)
            zs_tab[i].g = 0;
}

/* guest -> host before a call; remembers the guest buffer bases to translate back */
static void zs_in(qd_t *q, uint32_t g, z_stream *z, uint32_t *gin, uint32_t *gout)
{
    *gin = qd_r32(q, g);
    *gout = qd_r32(q, g + 12);
    z->next_in = *gin ? qd_ptr(q, *gin) : Z_NULL;
    z->avail_in = qd_r32(q, g + 4);
    z->next_out = *gout ? qd_ptr(q, *gout) : Z_NULL;
    z->avail_out = qd_r32(q, g + 16);
    z->total_in = qd_r32(q, g + 8);
    z->total_out = qd_r32(q, g + 20);
}

static void zs_out(qd_t *q, uint32_t g, z_stream *z, uint32_t gin, uint32_t gout)
{
    if (gin) qd_w32(q, g, gin + (uint32_t)(z->next_in - qd_ptr(q, gin)));
    qd_w32(q, g + 4, z->avail_in);
    qd_w32(q, g + 8, (uint32_t)z->total_in);
    if (gout) qd_w32(q, g + 12, gout + (uint32_t)(z->next_out - qd_ptr(q, gout)));
    qd_w32(q, g + 16, z->avail_out);
    qd_w32(q, g + 20, (uint32_t)z->total_out);
    qd_w32(q, g + 24, 0);                       /* msg: no guest copy of zlib's message */
    qd_w32(q, g + 44, z->data_type);
    qd_w32(q, g + 48, (uint32_t)z->adler);
}

static void zs_init_ret(qd_t *q, uint32_t g, z_stream *z, int r)
{
    if (r != Z_OK) zs_drop(g);
    else {
        qd_w32(q, g + 8, 0); qd_w32(q, g + 20, 0); qd_w32(q, g + 24, 0);
        qd_w32(q, g + 28, g);                  /* state: non-null, marks the stream as live */
        qd_w32(q, g + 48, (uint32_t)z->adler);
    }
    RET(r);
}

static void f_deflateInit2_(qd_t *q)
{
    uint32_t g = A(0);
    z_stream *z = zs_new(g, 0);
    if (!z) { RET(Z_MEM_ERROR); return; }
    zs_init_ret(q, g, z, deflateInit2(z, (int)A(1), (int)A(2), (int)A(3), (int)A(4), (int)A(5)));
}

static void f_deflateInit_(qd_t *q)
{
    uint32_t g = A(0);
    z_stream *z = zs_new(g, 0);
    if (!z) { RET(Z_MEM_ERROR); return; }
    zs_init_ret(q, g, z, deflateInit(z, (int)A(1)));
}

static void f_inflateInit2_(qd_t *q)
{
    uint32_t g = A(0);
    z_stream *z = zs_new(g, 1);
    if (!z) { RET(Z_MEM_ERROR); return; }
    z->next_in = qd_r32(q, g) ? qd_ptr(q, qd_r32(q, g)) : Z_NULL;
    z->avail_in = qd_r32(q, g + 4);
    zs_init_ret(q, g, z, inflateInit2(z, (int)A(1)));
}

static void f_inflateInit_(qd_t *q)
{
    uint32_t g = A(0);
    z_stream *z = zs_new(g, 1);
    if (!z) { RET(Z_MEM_ERROR); return; }
    z->next_in = qd_r32(q, g) ? qd_ptr(q, qd_r32(q, g)) : Z_NULL;
    z->avail_in = qd_r32(q, g + 4);
    zs_init_ret(q, g, z, inflateInit(z));
}

static void zs_step(qd_t *q, int inflating)
{
    uint32_t g = A(0), gin, gout;
    z_stream *z = zs_find(g);
    if (!z) { RET(Z_STREAM_ERROR); return; }
    zs_in(q, g, z, &gin, &gout);
    int r = inflating ? inflate(z, (int)A(1)) : deflate(z, (int)A(1));
    zs_out(q, g, z, gin, gout);
    RET(r);
}
static void f_deflate(qd_t *q) { zs_step(q, 0); }
static void f_inflate(qd_t *q) { zs_step(q, 1); }

static void zs_end(qd_t *q, int inflating)
{
    uint32_t g = A(0);
    z_stream *z = zs_find(g);
    if (!z) { RET(Z_STREAM_ERROR); return; }
    int r = inflating ? inflateEnd(z) : deflateEnd(z);
    zs_drop(g);
    qd_w32(q, g + 28, 0);
    RET(r);
}
static void f_deflateEnd(qd_t *q) { zs_end(q, 0); }
static void f_inflateEnd(qd_t *q) { zs_end(q, 1); }

static void zs_reset(qd_t *q, int inflating)
{
    uint32_t g = A(0);
    z_stream *z = zs_find(g);
    if (!z) { RET(Z_STREAM_ERROR); return; }
    int r = inflating ? inflateReset(z) : deflateReset(z);
    qd_w32(q, g + 8, 0); qd_w32(q, g + 20, 0); qd_w32(q, g + 48, (uint32_t)z->adler);
    RET(r);
}
static void f_deflateReset(qd_t *q) { zs_reset(q, 0); }
static void f_inflateReset(qd_t *q) { zs_reset(q, 1); }

static void f_deflateParams(qd_t *q)
{
    z_stream *z = zs_find(A(0));
    RET(z ? deflateParams(z, (int)A(1), (int)A(2)) : Z_STREAM_ERROR);
}

static void f_deflateSetDictionary(qd_t *q)
{
    z_stream *z = zs_find(A(0));
    RET(z ? deflateSetDictionary(z, P(1), A(2)) : Z_STREAM_ERROR);
}

static void f_inflateSetDictionary(qd_t *q)
{
    z_stream *z = zs_find(A(0));
    RET(z ? inflateSetDictionary(z, P(1), A(2)) : Z_STREAM_ERROR);
}

static void f_deflateBound(qd_t *q)
{
    z_stream *z = zs_find(A(0));
    RET(z ? deflateBound(z, A(1)) : compressBound(A(1)));
}
static void f_compressBound(qd_t *q) { RET(compressBound(A(0))); }
static void f_crc32(qd_t *q) { RET(A(1) ? crc32(A(0), P(1), A(2)) : crc32(0, Z_NULL, 0)); }
static void f_adler32(qd_t *q) { RET(A(1) ? adler32(A(0), P(1), A(2)) : adler32(0, Z_NULL, 0)); }

/* compress(dest, &destLen, src, srcLen) and friends: destLen is a 32-bit big-endian uLong */
static void z_oneshot(qd_t *q, int how)
{
    uLongf n = qd_r32(q, A(1));
    int r = how == 0 ? compress(P(0), &n, P(2), A(3))
          : how == 1 ? compress2(P(0), &n, P(2), A(3), (int)A(4))
          : uncompress(P(0), &n, P(2), A(3));
    qd_w32(q, A(1), (uint32_t)n);
    RET(r);
}
static void f_compress(qd_t *q) { z_oneshot(q, 0); }
static void f_compress2(qd_t *q) { z_oneshot(q, 1); }
static void f_uncompress(qd_t *q) { z_oneshot(q, 2); }

static uint32_t zlib_version_str;
static void f_zlibVersion(qd_t *q)
{
    if (!zlib_version_str) {
        const char *v = zlibVersion();
        zlib_version_str = qd_malloc(q, (uint32_t)strlen(v) + 1);
        strcpy((char *)qd_ptr(q, zlib_version_str), v);
    }
    RET(zlib_version_str);
}

const qd_export_t qd_libsystem[] = {
    /* zlib */
    { "_deflateInit_", f_deflateInit_ }, { "_deflateInit2_", f_deflateInit2_ }, { "_deflate", f_deflate },
    { "_deflateEnd", f_deflateEnd }, { "_deflateReset", f_deflateReset }, { "_deflateParams", f_deflateParams },
    { "_deflateSetDictionary", f_deflateSetDictionary }, { "_deflateBound", f_deflateBound },
    { "_inflateInit_", f_inflateInit_ }, { "_inflateInit2_", f_inflateInit2_ }, { "_inflate", f_inflate },
    { "_inflateEnd", f_inflateEnd }, { "_inflateReset", f_inflateReset }, { "_inflateSetDictionary", f_inflateSetDictionary },
    { "_compress", f_compress }, { "_compress2", f_compress2 }, { "_uncompress", f_uncompress },
    { "_compressBound", f_compressBound }, { "_crc32", f_crc32 }, { "_adler32", f_adler32 }, { "_zlibVersion", f_zlibVersion },
    { "_vm_map", f_vm_map }, { "_backtrace", f_backtrace }, { "_nextafter", f_nextafter }, { "_nextafterf", f_nextafterf },
    { "_CC_MD5_Init", f_CC_MD5_Init }, { "_CC_MD5_Update", f_CC_MD5_Update }, { "_CC_MD5_Final", f_CC_MD5_Final }, { "_CC_MD5", f_CC_MD5 },
    { "_CC_SHA256_Init", f_CC_SHA256_Init }, { "_CC_SHA256_Update", f_CC_SHA256_Update },
    { "_CC_SHA256_Final", f_CC_SHA256_Final }, { "_CC_SHA256", f_CC_SHA256 },
    /* data */
    { "_errno", NULL, 4, init_errno },
    { "___sF", NULL, 3 * FILE_SIZE, init_sF },
    { "___stdinp", NULL, 4, init_stdinp },
    { "___stdoutp", NULL, 4, init_stdoutp },
    { "___stderrp", NULL, 4, init_stderrp },
    { "__DefaultRuneLocale", NULL, 52 + 3 * 1024 + 64, init_runelocale },
    { "___mb_cur_max", NULL, 4, init_mb_cur_max },
    { "_mach_init_routine", NULL, 4, init_zero },         /* crt1 calls them when non-zero */
    { "__mach_init_routine", NULL, 4, init_zero },
    { "__cthread_init_routine", NULL, 4, init_zero },
    { "___keymgr_global", NULL, 64, init_keymgr_global },
    { "_mach_task_self_", NULL, 4, NULL },
    /* errno and process */
    { "___error", f_error }, { "_cerror", f_error },
    { "_exit", f_exit }, { "__exit", f__exit }, { "_abort", f_abort }, { "_atexit", f_atexit },
    { "___cxa_atexit", f_cxa_atexit }, { "___cxa_finalize", f_cxa_finalize },
    { "_setjmp", f_setjmp }, { "__setjmp", f_setjmp }, { "_sigsetjmp", f_setjmp }, { "___sigsetjmp", f_setjmp },
    { "_longjmp", f_longjmp }, { "__longjmp", f_longjmp }, { "_siglongjmp", f_longjmp },
    { "_wait", f_wait }, { "___cxa_pure_virtual", f_cxa_pure_virtual },
    { "_dlopen", f_dlopen }, { "_dlsym", f_dlsym }, { "_dlerror", f_dlerror }, { "_dlclose", f_dlclose },
    { "_getenv", f_getenv }, { "_setenv", f_setenv }, { "_unsetenv", f_unsetenv },
    { "_getpid", f_getpid }, { "_getuid", f_getuid }, { "_geteuid", f_geteuid }, { "_getgid", f_getgid },
    { "_sleep", f_sleep }, { "_usleep", f_usleep }, { "_time", f_time }, { "_gettimeofday", f_gettimeofday },
    { "_clock", f_clock }, { "_rand", f_rand }, { "_srand", f_srand }, { "_random", f_random }, { "_srandom", f_srandom },
    { "_mach_absolute_time", f_mach_absolute_time }, { "_mach_timebase_info", f_mach_timebase_info },
    { "_localtime", f_localtime }, { "_gmtime", f_gmtime }, { "_localtime_r", f_localtime_r },
    { "_gmtime_r", f_gmtime_r }, { "_mktime", f_mktime }, { "_strftime", f_strftime },
    /* memory */
    { "_malloc", f_malloc }, { "_calloc", f_calloc }, { "_free", f_free }, { "_realloc", f_realloc },
    { "_valloc", f_valloc }, { "_malloc_size", f_malloc_size }, { "_posix_memalign", f_posix_memalign },
    { "_memcpy", f_memcpy }, { "_memmove", f_memcpy }, { "_memset", f_memset }, { "_memcmp", f_memcmp },
    /* the _FORTIFY_SOURCE variants: the last argument (the destination's size) is not checked */
    { "___memcpy_chk", f_memcpy }, { "___memmove_chk", f_memcpy }, { "___memset_chk", f_memset },
    { "___strcpy_chk", f_strcpy }, { "___strncpy_chk", f_strncpy }, { "___strcat_chk", f_strcat }, { "___strncat_chk", f_strncat },
    { "_memchr", f_memchr }, { "_bzero", f_bzero }, { "___bzero", f_bzero }, { "_bcopy", f_bcopy }, { "_bcmp", f_memcmp },
    /* strings */
    { "_strlen", f_strlen }, { "_strcpy", f_strcpy }, { "_strncpy", f_strncpy }, { "_strcat", f_strcat },
    { "_strncat", f_strncat }, { "_strcmp", f_strcmp }, { "_strncmp", f_strncmp }, { "_strcasecmp", f_strcasecmp },
    { "_strncasecmp", f_strncasecmp }, { "_strchr", f_strchr }, { "_index", f_strchr }, { "_strrchr", f_strrchr },
    { "_rindex", f_strrchr }, { "_strstr", f_strstr }, { "_strpbrk", f_strpbrk }, { "_strspn", f_strspn },
    { "_strcspn", f_strcspn }, { "_strdup", f_strdup }, { "_strlcpy", f_strlcpy }, { "_strlcat", f_strlcat },
    { "_strtok", f_strtok }, { "_strtok_r", f_strtok_r }, { "_strerror", f_strerror },
    { "_atoi", f_atoi }, { "_atol", f_atol }, { "_atof", f_atof }, { "_strtol", f_strtol }, { "_strtoul", f_strtoul },
    { "_strtoll", f_strtoll }, { "_strtoull", f_strtoull }, { "_strtoq", f_strtoll }, { "_strtouq", f_strtoull },
    { "_strtod", f_strtod }, { "_tolower", f_tolower }, { "_toupper", f_toupper }, { "___tolower", f_tolower },
    { "___toupper", f_toupper }, { "____toupper", f_toupper }, { "____tolower", f_tolower },
    { "____runetype", f___runetype }, { "__CurrentRuneLocale", NULL, 4, init_current_rune },
    { "___floatdisf", f___floatdisf }, { "___fixsfdi", f___fixdfdi }, { "_asctime", f_asctime }, { "_ctime", f_ctime },
    { "_setlocale", f_setlocale }, { "_nl_langinfo", f_nl_langinfo }, { "_pthread_cancel", f_pthread_cancel }, { "___maskrune", f_maskrune }, { "_abs", f_abs }, { "_labs", f_abs },
    /* stdio */
    { "_fopen", f_fopen }, { "_fdopen", f_fdopen }, { "_fclose", f_fclose }, { "_fread", f_fread },
    { "_fwrite", f_fwrite }, { "_fflush", f_fflush }, { "_fseek", f_fseek }, { "_fseeko", f_fseeko },
    { "_ftell", f_ftell }, { "_ftello", f_ftello }, { "_rewind", f_rewind }, { "_feof", f_feof },
    { "_ferror", f_ferror }, { "_clearerr", f_clearerr }, { "_fileno", f_fileno }, { "_fgetc", f_fgetc },
    { "_getc", f_fgetc }, { "_ungetc", f_ungetc }, { "_fputc", f_fputc }, { "_putc", f_fputc },
    { "_putchar", f_putchar }, { "_getchar", f_getchar }, { "_fputs", f_fputs }, { "_puts", f_puts },
    { "_fgets", f_fgets }, { "_setvbuf", f_setvbuf }, { "_setbuf", f_setbuf }, { "___srget", f_srget },
    { "___swbuf", f_swbuf }, { "_perror", f_perror },
    { "_printf", f_printf }, { "_vprintf", f_vprintf }, { "_fprintf", f_fprintf }, { "_vfprintf", f_vfprintf },
    { "_sprintf", f_sprintf }, { "_vsprintf", f_vsprintf }, { "_snprintf", f_snprintf }, { "_vsnprintf", f_vsnprintf },
    { "_asprintf", f_asprintf }, { "_vasprintf", f_vasprintf }, { "_sscanf", f_sscanf },
    /* files */
    { "_stat", f_stat }, { "_lstat", f_lstat }, { "_fstat", f_fstat }, { "_open", f_open }, { "_close", f_close },
    { "_read", f_read }, { "_write", f_write }, { "_lseek", f_lseek }, { "_ftruncate", f_ftruncate }, { "_fsync", f_fsync }, { "_pread", f_pread }, { "_pread$UNIX2003", f_pread }, { "_pwrite", f_pwrite }, { "_pwrite$UNIX2003", f_pwrite }, { "_unlink", f_unlink }, { "_rmdir", f_rmdir },
    { "_mkdir", f_mkdir }, { "_rename", f_rename }, { "_access", f_access }, { "_chdir", f_chdir },
    { "_getcwd", f_getcwd }, { "_isatty", f_isatty }, { "_dup", f_dup }, { "_dup2", f_dup2 },
    { "_readlink", f_readlink }, { "_symlink", f_symlink }, { "_chmod", f_chmod }, { "_umask", f_umask }, { "_sigaction", f_sigaction }, { "_fnmatch", f_fnmatch }, { "_signal", f_signal }, { "_mkstemp", f_mkstemp }, { "_flock", f_flock }, { "___fegetfltrounds", f_fegetfltrounds }, { "_tempnam", f_tempnam }, { "_mkdtemp", f_mkdtemp },
    { "_realpath", f_realpath }, { "_opendir", f_opendir }, { "_readdir", f_readdir }, { "_readdir_r", f_readdir_r },
    { "___udivdi3", f___udivdi3 }, { "___umoddi3", f___umoddi3 }, { "___divdi3", f___divdi3 }, { "___moddi3", f___moddi3 },
    { "___cmpdi2", f___cmpdi2 }, { "___ucmpdi2", f___ucmpdi2 }, { "___floatdidf", f___floatdidf },
    { "___floatundidf", f___floatundidf }, { "___fixdfdi", f___fixdfdi }, { "___fixunsdfdi", f___fixunsdfdi },
    { "___ashldi3", f___ashldi3 }, { "___lshrdi3", f___lshrdi3 }, { "___ashrdi3", f___ashrdi3 }, { "_closedir", f_closedir },
    /* maths */
    { "_sin", f_sin }, { "_cos", f_cos }, { "_tan", f_tan }, { "_asin", f_asin }, { "_acos", f_acos },
    { "_atan", f_atan }, { "_sinh", f_sinh }, { "_cosh", f_cosh }, { "_tanh", f_tanh }, { "_exp", f_exp },
    { "_log", f_log }, { "_log10", f_log10 }, { "_sqrt", f_sqrt }, { "_floor", f_floor }, { "_ceil", f_ceil },
    { "_fabs", f_fabs }, { "_round", f_round }, { "_trunc", f_trunc }, { "_log2", f_log2 }, { "_exp2", f_exp2 },
    { "_rint", f_rint }, { "_cbrt", f_cbrt }, { "_pow", f_pow }, { "_atan2", f_atan2 }, { "_fmod", f_fmod },
    { "_hypot", f_hypot }, { "_fmin", f_fmin }, { "_fmax", f_fmax }, { "_sinf", f_sinf }, { "_cosf", f_cosf },
    { "_tanf", f_tanf }, { "_sqrtf", f_sqrtf }, { "_floorf", f_floorf }, { "_ceilf", f_ceilf }, { "_fabsf", f_fabsf },
    { "_atanf", f_atanf }, { "_expf", f_expf }, { "_logf", f_logf }, { "_acosf", f_acosf }, { "_asinf", f_asinf },
    { "_powf", f_powf }, { "_atan2f", f_atan2f }, { "_fmodf", f_fmodf }, { "_ldexp", f_ldexp }, { "_frexp", f_frexp },
    { "_modf", f_modf }, { "_lround", f_lround },
    { "_qsort", f_qsort }, { "_bsearch", f_bsearch },
    /* threads */
    { "_pthread_rwlock_init", f_zero }, { "_pthread_rwlock_init$UNIX2003", f_zero }, { "_pthread_rwlock_destroy", f_zero }, { "_pthread_rwlock_destroy$UNIX2003", f_zero }, { "_pthread_rwlock_rdlock", f_zero }, { "_pthread_rwlock_rdlock$UNIX2003", f_zero }, { "_pthread_rwlock_wrlock", f_zero }, { "_pthread_rwlock_wrlock$UNIX2003", f_zero }, { "_pthread_rwlock_unlock", f_zero }, { "_pthread_rwlock_unlock$UNIX2003", f_zero }, { "_pthread_rwlock_tryrdlock", f_zero }, { "_pthread_rwlock_tryrdlock$UNIX2003", f_zero }, { "_pthread_rwlock_trywrlock", f_zero }, { "_pthread_rwlock_trywrlock$UNIX2003", f_zero },
    { "_pthread_rwlockattr_init", f_zero }, { "_pthread_rwlockattr_destroy", f_zero },
    { "_pthread_mutex_init", f_zero }, { "_pthread_mutex_lock", f_zero }, { "_pthread_mutex_unlock", f_zero },
    { "_pthread_mutex_trylock", f_zero }, { "_pthread_mutex_destroy", f_zero }, { "_pthread_mutexattr_init", f_zero },
    { "_pthread_mutexattr_settype", f_zero }, { "_pthread_mutexattr_destroy", f_zero },
    { "_pthread_cond_init", f_zero }, { "_pthread_cond_destroy", f_zero }, { "_pthread_cond_signal", f_zero },
    { "_pthread_cond_broadcast", f_zero }, { "_pthread_key_create", f_pthread_key_create },
    { "_pthread_getspecific", f_pthread_getspecific }, { "_pthread_setspecific", f_pthread_setspecific },
    { "_pthread_self", f_pthread_self }, { "_pthread_main_np", f_pthread_main_np },
    { "_OSAtomicCompareAndSwap32", f_OSAtomicCompareAndSwap32 }, { "_OSAtomicCompareAndSwap32Barrier", f_OSAtomicCompareAndSwap32 },
    { "_OSAtomicCompareAndSwapInt", f_OSAtomicCompareAndSwap32 }, { "_OSAtomicCompareAndSwapIntBarrier", f_OSAtomicCompareAndSwap32 },
    { "_OSAtomicCompareAndSwapLong", f_OSAtomicCompareAndSwap32 }, { "_OSAtomicCompareAndSwapLongBarrier", f_OSAtomicCompareAndSwap32 },
    { "_OSAtomicCompareAndSwapPtr", f_OSAtomicCompareAndSwap32 }, { "_OSAtomicCompareAndSwapPtrBarrier", f_OSAtomicCompareAndSwap32 },
    { "_OSAtomicAdd32", f_OSAtomicAdd32 }, { "_OSAtomicAdd32Barrier", f_OSAtomicAdd32 },
    { "_OSAtomicIncrement32", f_OSAtomicIncrement32 }, { "_OSAtomicIncrement32Barrier", f_OSAtomicIncrement32 },
    { "_OSAtomicDecrement32", f_OSAtomicDecrement32 }, { "_OSAtomicDecrement32Barrier", f_OSAtomicDecrement32 },
    { "_OSAtomicOr32", f_OSAtomicOr32 }, { "_OSAtomicOr32Barrier", f_OSAtomicOr32 },
    { "_OSAtomicAnd32", f_OSAtomicAnd32 }, { "_OSAtomicAnd32Barrier", f_OSAtomicAnd32 },
    { "_OSAtomicXor32", f_OSAtomicXor32 }, { "_OSAtomicXor32Barrier", f_OSAtomicXor32 },
    { "_OSAtomicOr32Orig", f_OSAtomicOr32Orig }, { "_OSAtomicOr32OrigBarrier", f_OSAtomicOr32Orig },
    { "_OSAtomicAnd32Orig", f_OSAtomicAnd32Orig }, { "_OSAtomicAnd32OrigBarrier", f_OSAtomicAnd32Orig },
    { "_OSAtomicXor32Orig", f_OSAtomicXor32Orig }, { "_OSAtomicXor32OrigBarrier", f_OSAtomicXor32Orig },
    { "_OSAtomicAdd64", f_OSAtomicAdd64 }, { "_OSAtomicAdd64Barrier", f_OSAtomicAdd64 },
    { "_OSAtomicCompareAndSwap64", f_OSAtomicCompareAndSwap64 }, { "_OSAtomicCompareAndSwap64Barrier", f_OSAtomicCompareAndSwap64 },
    { "_OSAtomicTestAndSet", f_OSAtomicTestAndSet }, { "_OSAtomicTestAndSetBarrier", f_OSAtomicTestAndSet },
    { "_OSAtomicTestAndClear", f_OSAtomicTestAndClear }, { "_OSAtomicTestAndClearBarrier", f_OSAtomicTestAndClear },
    { "_OSMemoryBarrier", f_OSMemoryBarrier }, { "_OSSpinLockTry", f_OSSpinLockTry }, { "_OSSpinLockLock", f_OSSpinLockLock }, { "_OSSpinLockUnlock", f_OSSpinLockUnlock },
    { "_pthread_equal", f_pthread_equal }, { "_kill", f_kill }, { "_kill$UNIX2003", f_kill }, { "_statfs", f_statfs }, { "_fstatfs", f_fstatfs },
    { "_pthread_get_stackaddr_np", f_pthread_get_stackaddr_np }, { "_pthread_get_stacksize_np", f_pthread_get_stacksize_np },
    { "_confstr", f_confstr }, { "_confstr$UNIX2003", f_confstr }, { "_CRCopyCrashHistory", f_CRCopyCrashHistory },
    { "_NSVersionOfLinkTimeLibrary", f_NSVersionOfLinkTimeLibrary }, { "_NSVersionOfRunTimeLibrary", f_NSVersionOfLinkTimeLibrary }, { "_pthread_create", f_pthread_create }, { "_pthread_join", f_pthread_join },
    { "_pthread_exit", f_pthread_exit }, { "_pthread_cond_wait", f_pthread_cond_wait },
    { "_pthread_cond_timedwait", f_pthread_cond_timedwait }, { "_pthread_cond_timedwait_relative_np", f_pthread_cond_timedwait },
    { "_sched_yield", f_sched_yield }, { "_pthread_yield_np", f_sched_yield }, { "_pthread_detach", f_zero },
    { "_pthread_attr_init", f_zero }, { "_pthread_attr_destroy", f_zero }, { "_pthread_attr_setdetachstate", f_zero },
    { "_pthread_attr_setstacksize", f_zero }, { "_pthread_attr_setschedparam", f_zero }, { "_pthread_attr_setschedpolicy", f_zero },
    { "_pthread_setschedparam", f_zero }, { "_pthread_getschedparam", f_zero }, { "_nanosleep", f_nanosleep }, { "_pthread_once", f_pthread_once },
    /* dyld, keymgr, Mach */
    { "__keymgr_get_and_lock_processwide_ptr", f_keymgr_get }, { "__keymgr_set_and_unlock_processwide_ptr", f_keymgr_set },
    { "__keymgr_unlock_processwide_ptr", f_zero }, { "__init_keymgr", f_zero },
    { "___keymgr_dwarf2_register_sections", f_zero },
    { "__dyld_register_func_for_add_image", f_dyld_register }, { "__dyld_register_func_for_remove_image", f_dyld_register },
    { "__dyld_make_delayed_module_initializer_calls", f_zero }, { "__dyld_mod_term_funcs", f_zero },
    { "__NSGetExecutablePath", f_NSGetExecutablePath },
    { "_MPCreateSemaphore", f_MPCreateSemaphore }, { "_MPDeleteSemaphore", f_MPDeleteSemaphore },
    { "_MPSignalSemaphore", f_MPSignalSemaphore }, { "_MPWaitOnSemaphore", f_MPWaitOnSemaphore },
    { "_MPCreateCriticalRegion", f_MPCreateCriticalRegion }, { "_MPDeleteCriticalRegion", f_MPDeleteCriticalRegion },
    { "_MPEnterCriticalRegion", f_MPEnterCriticalRegion }, { "_MPExitCriticalRegion", f_MPExitCriticalRegion },
    { "_MPYield", f_MPYield }, { "_MPProcessors", f_MPProcessors }, { "_MPProcessorsScheduled", f_MPProcessors },
    { "_MPCurrentTaskID", f_MPCurrentTaskID }, { "__MPIsFullyInitialized", f_MPLibraryIsLoaded },
    { "_ptrace", f_ptrace }, { "_mach_port_allocate", f_mach_port_allocate }, { "_mach_port_insert_right", f_zero_ret },
    { "_mach_port_destroy", f_mach_port_destroy }, { "_mach_port_mod_refs", f_mach_port_mod_refs }, { "_mach_reply_port", f_mach_reply_port }, { "_mach_port_request_notification", f_zero_ret },
    { "_CACFViewCreate", f_CACFViewCreate }, { "_CGSSetConnectionProperty", f_zero_ret }, { "__CGSDefaultConnection", f_cgs_conn }, { "_CGSMainConnectionID", f_cgs_conn },
    { "_roundf", f_roundf }, { "_lroundf", f_lroundf }, { "_issetugid", f_issetugid }, { "_bootstrap_look_up", f_bootstrap_look_up },
    { "_mig_get_reply_port", f_mig_get_reply_port }, { "_mig_put_reply_port", f_mig_put_reply_port }, { "_mach_msg", f_mach_msg }, { "_mach_error_string", f_mach_error_string },
    { "_mach_host_self", f_mach_host_self }, { "_host_info", f_host_info }, { "___floatundisf", f___floatundisf },
    { "___fixunssfdi", f___fixunssfdi }, { "___fixsfdi", f___fixsfdi }, { "_log2f", f_log2f },
    { "_exp2f", f_exp2f }, { "_getpwuid", f_getpwuid }, { "_getpwnam", f_getpwnam }, { "_getpwuid_r", f_getpw_r }, { "_getpwnam_r", f_getpw_r }, { "_CSCopyUserName", f_CSCopyUserName }, { "_arc4random", f_arc4random }, { "_arc4random_uniform", f_arc4random_uniform }, { "_task_get_special_port", f_task_get_special_port }, { "_asl_new", f_asl_new }, { "_asl_open", f_asl_open },
    { "_asl_set", f_asl_set }, { "_asl_free", f_asl_free }, { "_asl_close", f_asl_close }, { "_asl_log", f_asl_log },
    { "_asl_log$LDBL128", f_asl_log }, { "_asl_vlog", f_asl_vlog }, { "_asl_send", f_asl_send },
    { "_TECGetWebTextEncodings", f_TECGetWebTextEncodings },
    { "_mach_task_self", f_mach_task_self }, { "_vm_allocate", f_vm_allocate }, { "_vm_deallocate", f_vm_deallocate },
    { "_mmap", f_mmap }, { "_munmap", f_munmap }, { "_getpagesize", f_getpagesize }, { "_sysctl", f_sysctl }, { "_sysctlbyname", f_sysctlbyname },
    { "_creat", f_creat }, { "_fcntl", f_fcntl }, { "_fchmod", f_fchmod }, { "_mprotect", f_ok0 }, { "_msync", f_ok0 },
    { "_munlock", f_ok0 }, { "_mlock", f_ok0 }, { "_setsockopt", f_ok0 }, { "_getsockopt", f_ok0 }, { "_getsockname", f_ok0 }, { "_getpeername", f_ok0 }, { "_getmntinfo", f_ok0 }, { "_recvfrom", f_recvfrom }, { "_recv", f_recvfrom },
    { "_socket", f_net_down }, { "_sendto", f_badf }, { "_send", f_badf }, { "_accept", f_badf }, { "_listen", f_badf },
    { "_connect", f_badf }, { "_bind", f_badf }, { "_shutdown", f_badf }, { "_ioctl", f_badf }, { "_select", f_select },
    { "_getprotobyname", f_null }, { "_gethostbyname", f_null }, { "_gethostbyaddr", f_null },
    { "_getservbyname", f_null }, { "_gethostname", f_gethostname }, { "_gethostid", f_gethostid },
    { "_inet_addr", f_inet_addr }, { "_getrlimit", f_getrlimit },
    { "_setrlimit", f_ok0 }, { "_system", f_system }, { "_mach_thread_self", f_mach_thread_self }, { "_pthread_mach_thread_np", f_pthread_mach_thread_np }, { "_thread_suspend", f_thread_suspend }, { "_thread_resume", f_thread_resume }, { "_thread_get_state", f_thread_get_state },
    { "_thread_policy_set", f_ok0 },
    { NULL, NULL, 0, NULL }
};

/* ---- lookup across the tables ---- */
extern const qd_export_t qd_cfnet[];   /* CFNetwork (qd_cfnet.c) */
static const qd_export_t *const tables[] = { qd_objc, qd_cfnet, qd_foundation, qd_nsservices, qd_appkit, qd_cxx, qd_icu, qd_imageio, qd_cg, qd_text, qd_coretext, qd_net, qd_libsystem, qd_carbon_files, qd_opengl, qd_corefoundation, qd_menu, qd_toolbox, qd_iokit, qd_sound, qd_coreaudio, qd_classic, qd_dyld };
static const qd_export_t **lk;
static uint32_t nlk;

static uint32_t h(const char *s)
{
    uint32_t x = 2166136261u;
    while (*s) x = (x ^ (uint8_t)*s++) * 16777619u;
    return x;
}

const qd_export_t *qd_lookup(const char *name)
{
    if (!lk) {
        uint32_t n = 0;
        for (size_t t = 0; t < sizeof tables / sizeof *tables; t++)
            for (const qd_export_t *e = tables[t]; e->name; e++) n++;
        nlk = 64;
        while (nlk < 2 * n) nlk <<= 1;
        lk = calloc(nlk, sizeof *lk);
        for (size_t t = 0; t < sizeof tables / sizeof *tables; t++)
            for (const qd_export_t *e = tables[t]; e->name; e++) {
                uint32_t k = h(e->name) & (nlk - 1);
                while (lk[k] && strcmp(lk[k]->name, e->name)) k = (k + 1) & (nlk - 1);
                if (!lk[k]) lk[k] = e;
            }
    }
    uint32_t k = h(name) & (nlk - 1);
    while (lk[k]) {
        if (!strcmp(lk[k]->name, name))
            return lk[k];
        k = (k + 1) & (nlk - 1);
    }
    /* .objc_class_name_X: absolute symbols that only make the linker load the defining library */
    if (!strncmp(name, ".objc_class_name_", 17) || !strncmp(name, ".objc_category_name_", 20)) {
        static const qd_export_t objc_marker = { ".objc_class_name_", NULL, 4, NULL };
        return &objc_marker;
    }
    /* SDK variants share the plain function: printf$LDBL128 (128-bit long double),
     * open$UNIX2003, fopen$DARWIN_EXTSN, ... */
    const char *d = strchr(name, '$');
    if (d && d != name && d - name < 255) {
        char b[256];
        memcpy(b, name, (size_t)(d - name));
        b[d - name] = 0;
        return qd_lookup(b);
    }
    return NULL;
}
