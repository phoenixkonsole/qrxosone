/* QRXDarwin: the process, the Mach-O loader with dyld's binding, the run loop and calls between
 * native code and PowerPC code.   qrx-darwin [-t] [-s] PROGRAM-OR-APP [ARGS...] */
#define _GNU_SOURCE
#include "qd.h"
#include "qd_objc.h"
#include "qrx_ppc_a64.h"

#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <libgen.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <ucontext.h>
#include <dirent.h>
#include <strings.h>
#include <unistd.h>

/* ---- Mach-O ---- */
#define MH_MAGIC 0xFEEDFACEu
#define FAT_MAGIC 0xCAFEBABEu
#define CPU_PPC 18
#define MH_EXECUTE 2
#define MH_DYLIB 6
#define MH_BUNDLE 8
#define MH_TWOLEVEL 0x80
#define LC_SEGMENT 1
#define LC_SYMTAB 2
#define LC_UNIXTHREAD 5
#define LC_DYSYMTAB 0xB
#define LC_LOAD_DYLIB 0xC
#define LC_ID_DYLIB 0xD
#define LC_ROUTINES 0x11
#define LC_LOAD_WEAK_DYLIB 0x80000018u
#define LC_REEXPORT_DYLIB 0x8000001Fu
#define S_NON_LAZY_SYMBOL_POINTERS 6
#define S_LAZY_SYMBOL_POINTERS 7
#define S_SYMBOL_STUBS 8
#define S_MOD_INIT_FUNC_POINTERS 9
#define INDIRECT_SYMBOL_LOCAL 0x80000000u
#define INDIRECT_SYMBOL_ABS 0x40000000u
#define N_STAB 0xE0
#define N_TYPE 0x0E
#define N_EXT 0x01
#define N_UNDF 0x0
#define N_ABS 0x2
#define N_SECT 0xE
#define N_PBUD 0xC

#define MAX_IMAGES 64
#define MAX_DEPS 64

typedef struct {
    char path[PATH_MAX];
    uint8_t *file;               /* the whole file, mmapped */
    size_t file_size;
    const uint8_t *m;            /* the PowerPC slice */
    uint32_t m_size;
    uint32_t filetype, flags, ncmds, slide;
    uint32_t entry, init_routine;
    uint32_t first_seg, first_wseg;
    uint32_t symoff, nsyms, stroff, strsize;
    uint32_t indirectsymoff, nindirectsyms, extreloff, nextrel, locreloff, nlocrel;
    int ndeps;
    char *dep_name[MAX_DEPS];
    int dep_image[MAX_DEPS];     /* index of a loaded PowerPC image, or -1: system (HLE) */
    int initialised;
    uint32_t lo, hi;             /* the address range its segments take (after the slide) */
    uint32_t *rebased, nrebased;  /* words the local relocations slid (sorted) */
    /* exported symbols: open-addressing hash of nlist indices */
    uint32_t *exp, nexp_slots;
} image_t;

static image_t images[MAX_IMAGES];
static int nimages;

static uint32_t mrd32(const image_t *im, uint32_t off) { uint32_t v; memcpy(&v, im->m + off, 4); return __builtin_bswap32(v); }
static const char *symname(const image_t *im, uint32_t i)
{
    uint32_t strx = mrd32(im, im->symoff + 12 * i);
    return strx < im->strsize ? (const char *)im->m + im->stroff + strx : "";
}

static void die(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("qrx-darwin: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(127);
}

static uint32_t hash_str(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s)
        h = (h ^ (uint8_t)*s++) * 16777619u;
    return h;
}

static void index_exports(image_t *im)
{
    uint32_t n = 0, i;
    for (i = 0; i < im->nsyms; i++) {
        uint8_t t = im->m[im->symoff + 12 * i + 4];
        if (!(t & N_STAB) && (t & N_EXT) && ((t & N_TYPE) == N_SECT || (t & N_TYPE) == N_ABS))
            n++;
    }
    im->nexp_slots = 16;
    while (im->nexp_slots < 2 * n + 16)
        im->nexp_slots <<= 1;
    im->exp = calloc(im->nexp_slots, 4);
    for (i = 0; i < im->nsyms; i++) {
        uint8_t t = im->m[im->symoff + 12 * i + 4];
        if ((t & N_STAB) || !(t & N_EXT) || ((t & N_TYPE) != N_SECT && (t & N_TYPE) != N_ABS))
            continue;
        uint32_t h = hash_str(symname(im, i)) & (im->nexp_slots - 1);
        while (im->exp[h])
            h = (h + 1) & (im->nexp_slots - 1);
        im->exp[h] = i + 1;
    }
}

/* address of an exported symbol of a PowerPC image, 0 if it has none */
static uint32_t image_export(const image_t *im, const char *name)
{
    if (!im->exp)
        return 0;
    uint32_t h = hash_str(name) & (im->nexp_slots - 1);
    while (im->exp[h]) {
        uint32_t i = im->exp[h] - 1;
        if (!strcmp(symname(im, i), name)) {
            uint8_t t = im->m[im->symoff + 12 * i + 4];
            uint32_t v = mrd32(im, im->symoff + 12 * i + 8);
            return (t & N_TYPE) == N_ABS ? v : v + im->slide;
        }
        h = (h + 1) & (im->nexp_slots - 1);
    }
    return 0;
}

/* ---- the process ---- */
static qd_t Q;

static int deny_low(void *ctx, uint32_t addr, uint32_t size, unsigned access)
{
    (void)ctx; (void)addr; (void)size; (void)access;
    return 0;                     /* below the floor: __PAGEZERO */
}

static void space_init(qd_t *q)
{
    void *m = mmap(NULL, (size_t)1 << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (m == MAP_FAILED)
        die("cannot reserve the 4 GB PowerPC address space: %s", strerror(errno));
    q->mem = m;
    mprotect(m, 0x1000, PROT_NONE);
    qrx_ppc_init(&q->p, q->mem, QD_SPACE);
    q->p.access = deny_low;
    q->p.access_floor = 0x1000;
    q->p.real_hw = 1;             /* real processor: misaligned accesses work, mftb counts */
    q->stub_next = QD_STUBS;
    q->data_next = QD_DATA;
    const char *e = getenv("QRX_DARWIN_JIT");
    q->jit = (e && !strcmp(e, "0")) ? NULL : qrx_a64_new();
    /* the return point of calls from native code: li r0,0x7FFF ; sc */
    qd_w32(q, QD_RETURN_MAGIC, 0x38007FFFu);
    qd_w32(q, QD_RETURN_MAGIC + 4, 0x44000002u);
}

uint32_t qd_data_alloc(qd_t *q, uint32_t size, uint32_t align)
{
    if (align < 4)
        align = 4;
    uint32_t a = (q->data_next + align - 1) & ~(align - 1);
    if (a + size > QD_DATA_END)
        die("HLE data area full");
    q->data_next = a + size;
    memset(q->mem + a, 0, size);
    return a;
}

uint32_t qd_strdup(qd_t *q, const char *s)
{
    uint32_t n = (uint32_t)strlen(s) + 1, a = qd_malloc(q, n);
    memcpy(q->mem + a, s, n);
    return a;
}

/* ---- stubs: li r0,N / sc / blr ---- */
#define MAX_STUBS 32767
static struct { qd_fn fn; const char *name; } stubs[MAX_STUBS];
static int nstubs = 1;                /* 0 unused */
static uint32_t btrace_n;                /* QRX_DARWIN_BTRACE=n with QRX_DARWIN_JIT=0: last n taken branches at exit */
static uint32_t btrace_ring[65536][3], btrace_pos, btrace_stop;   /* QRX_DARWIN_BTRACE_AT=pc: dump when pc is reached */
static volatile sig_atomic_t btrace_req;
static uint32_t regs_at;
static void btrace_signal(int sig) { (void)sig; btrace_req = 1; }
static void btrace_dump(void)
{
    uint32_t n = btrace_n < 65536 ? btrace_n : 65536, i = btrace_pos > n ? btrace_pos - n : 0;
    for (; i < btrace_pos; i++) {
        uint32_t *e = btrace_ring[i & 65535];
        fprintf(stderr, "qrx-darwin: br %08x -> %08x r3=%08x\n", e[0], e[1], e[2]);
    }
    btrace_pos = 0;
}
static uint32_t watch_addr, watch_val;   /* QRX_DARWIN_WATCH: a word checked after every system call */

static void unimplemented(qd_t *q);
static const char *stack_on;      /* QRX_DARWIN_STACK_ON=<C name>: print the caller chain at each call */
static int ret_watch;              /* QRX_DARWIN_TRACE_RET=<hex>: report the calls that return this value */
static uint32_t ret_value;

uint32_t qd_stub_for(qd_t *q, const char *name, qd_fn fn)
{
    if (nstubs >= MAX_STUBS)
        die("too many imports");
    int n = nstubs++;
    stubs[n].fn = fn;
    stubs[n].name = name;
    uint32_t a = q->stub_next;
    q->stub_next += 12;
    qd_w32(q, a, 0x38000000u | (uint32_t)n);    /* li r0,n */
    qd_w32(q, a + 4, 0x44000002u);                /* sc */
    qd_w32(q, a + 8, 0x4E800020u);                /* blr */
    return a;
}

/* system symbols already bound: name -> address (stub or data) */
static struct { char *name; uint32_t addr; } *bound;
static uint32_t nbound_slots, nbound;

static uint32_t *bound_slot(const char *name)
{
    if (!bound) {
        nbound_slots = 8192;
        bound = calloc(nbound_slots, sizeof *bound);
    }
    uint32_t h = hash_str(name) & (nbound_slots - 1);
    while (bound[h].name) {
        if (!strcmp(bound[h].name, name))
            return &bound[h].addr;
        h = (h + 1) & (nbound_slots - 1);
    }
    if (++nbound * 2 > nbound_slots)
        die("too many bound symbols");
    bound[h].name = strdup(name);
    return &bound[h].addr;
}

static uint32_t unresolved_count;
static int bind_lazy;             /* the symbol being bound is called through a lazy pointer: a function */

/* names of the frameworks' constant strings (kCFBundleIdentifierKey, NSWindowDidResizeNotification,
 * NSAccessibilityRoleAttribute, ...): an unknown one referenced as data becomes a string constant with
 * its own name, so that programs can compare, store and pass it around */
static int const_like(const char *n)
{
    static const char *const no[] = { "CallBacks", "Allocator", "Template", "IntervalSince", "Infinity", "NaN",
                                      "Post", "Raise", "Unignored", "Zero", "Version", "Number", NULL };
    static const char *const suffix[] = { "Notification", "Key", "Attribute", "Role", "Subrole", "Action", "Value",
                                          "Type", "Exception", "Domain", "Mode", "Identifier", "Name", "Option",
                                          "Property", "Scheme", "Orientation", "Direction", NULL };
    if (n[0] != '_')
        return 0;
    n++;
    for (int i = 0; no[i]; i++)
        if (strstr(n, no[i]))
            return 0;
    if (n[0] == 'k' && n[1] >= 'A' && n[1] <= 'Z')
        return 1;
    if (strncmp(n, "NS", 2))
        return 0;
    size_t l = strlen(n);
    for (int i = 0; suffix[i]; i++) {
        size_t sl = strlen(suffix[i]);
        if (l > sl && !strcmp(n + l - sl, suffix[i]))
            return 1;
    }
    return 0;
}

/* a system symbol: native function or HLE data */
uint32_t qd_system_symbol(qd_t *q, const char *name)
{
    uint32_t *slot = bound_slot(name);
    if (*slot)
        return *slot;
    if (!strncmp(name, "_objc_", 6) && (*slot = qd_objc_jump_symbol(q, name)))
        return *slot;
    const qd_export_t *e = qd_lookup(name);
    if (e && !e->fn) {
        *slot = qd_data_alloc(q, e->data_size ? e->data_size : 4, 16);
        if (e->init)
            e->init(q, *slot);
    } else if (e) {
        *slot = qd_stub_for(q, e->name, e->fn);
    } else if (!bind_lazy && const_like(name)) {
        *slot = qd_data_alloc(q, 4, 4);
        qd_w32(q, *slot, qd_cf_string(q, name + 1));
        if (getenv("QRX_DARWIN_MISSING"))
            fprintf(stderr, "qrx-darwin: missing %s (a string constant with its name)\n", name);
    } else {
        unresolved_count++;
        if (getenv("QRX_DARWIN_MISSING"))
            fprintf(stderr, "qrx-darwin: missing %s\n", name);
        /* a function stub that reports the call; data symbols read as zero there too */
        *slot = qd_stub_for(q, strdup(name), unimplemented);
    }
    return *slot;
}

/* ---- loading ---- */
static int load_image(qd_t *q, const char *path, int is_main);

static void exe_dir(char *out, size_t size)
{
    char tmp[PATH_MAX];
    snprintf(tmp, sizeof tmp, "%s", images[0].path);
    snprintf(out, size, "%s", dirname(tmp));
}

/* the file for a dylib load command, or 0: a system library (native) */
static int resolve_dylib(const image_t *from, const char *name, char *out, size_t size)
{
    char dir[PATH_MAX], tmp[PATH_MAX];
    if (!strncmp(name, "@executable_path/", 17)) {
        exe_dir(dir, sizeof dir);
        snprintf(out, size, "%s/%s", dir, name + 17);
    } else if (!strncmp(name, "@loader_path/", 13)) {
        snprintf(tmp, sizeof tmp, "%s", from->path);
        snprintf(out, size, "%s/%s", dirname(tmp), name + 13);
    } else if (!strncmp(name, "/System/", 8) || !strncmp(name, "/usr/lib/", 9)) {
        /* a PowerPC build of a free library in QRX_DARWIN_ROOT wins over the native one */
        const char *root = getenv("QRX_DARWIN_ROOT");
        if (!root)
            return 0;
        snprintf(out, size, "%s%s", root, name);
    } else {
        snprintf(out, size, "%s", name);
    }
    return access(out, R_OK) == 0;
}

/* the base of relocation addresses: the first segment's address, __PAGEZERO included (as dyld does) */
static uint32_t seg_base(const image_t *im)
{
    uint32_t off = 28;
    for (uint32_t i = 0; i < im->ncmds; i++) {
        if (mrd32(im, off) == LC_SEGMENT)
            return mrd32(im, off + 24) + im->slide;
        off += mrd32(im, off + 4);
    }
    return im->first_seg;
}

/* the preferred range of an image's segments (no slide) */
static void seg_range(const image_t *im, uint32_t *lo, uint32_t *hi)
{
    uint32_t off = 28;
    *lo = 0xFFFFFFFFu; *hi = 0;
    for (uint32_t i = 0; i < im->ncmds; i++) {
        uint32_t cmd = mrd32(im, off), cs = mrd32(im, off + 4);
        if (cmd == LC_SEGMENT && mrd32(im, off + 28) && memcmp(im->m + off + 8, "__PAGEZERO", 10)) {
            uint32_t a = mrd32(im, off + 24), e = a + mrd32(im, off + 28);
            if (a < *lo) *lo = a;
            if (e > *hi) *hi = e;
        }
        off += cs;
    }
    if (*hi < *lo) *lo = *hi = 0;
}

/* a slide for an image whose preferred range collides with one already loaded (Opera.framework wants
 * address 0 like most dylibs built without a base address): the first free 1 MB-aligned space after the
 * loaded images, below the heap */
static uint32_t pick_slide(const image_t *im)
{
    uint32_t lo, hi;
    seg_range(im, &lo, &hi);
    int clash = lo < 0x1000;
    for (int k = 0; k < nimages && !clash; k++)
        if (&images[k] != im && images[k].hi > images[k].lo && lo < images[k].hi && hi > images[k].lo)
            clash = 1;
    if (!clash)
        return 0;
    uint32_t at = 0x100000;
    for (;;) {
        int again = 0;
        for (int k = 0; k < nimages; k++)
            if (&images[k] != im && images[k].hi > images[k].lo && at < images[k].hi && at + (hi - lo) > images[k].lo) {
                at = (images[k].hi + 0xFFFFF) & ~0xFFFFFu;
                again = 1;
            }
        if (!again) break;
    }
    if ((uint64_t)at + (hi - lo) > QD_MMAP_LO)
        die("%s: no room to slide the image", im->path);
    return at - lo;
}

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

/* local relocations of a slid image: words that hold addresses inside it */
static void rebase_image(qd_t *q, image_t *im)
{
    if (!im->slide || !im->nlocrel)
        return;
    uint32_t base = (im->flags & 0x20 /* MH_SPLIT_SEGS */) ? im->first_wseg - im->slide : seg_base(im) - im->slide;
    im->rebased = malloc(4 * im->nlocrel);
    unsigned other = 0;
    for (uint32_t c = 0; c < im->nlocrel; c++) {
        uint32_t a = mrd32(im, im->locreloff + 8 * c), w = mrd32(im, im->locreloff + 8 * c + 4);
        uint32_t addr, len, type;
        if (a & 0x80000000u) {          /* scattered: r_address in the low 24 bits */
            type = (a >> 24) & 0xF;
            len = (a >> 28) & 3;
            addr = a & 0xFFFFFF;
        } else {
            addr = a;
            len = (w >> 5) & 3;
            type = w & 0xF;
            if ((w >> 4) & 1) continue;      /* external: not a local relocation */
        }
        if (len != 2 || (type != 0 /* VANILLA */ && type != 7 /* PPC_RELOC_PB_LA_PTR */)) {
            other++;
            continue;
        }
        uint32_t where = base + addr + im->slide;
        qd_w32(q, where, qd_r32(q, where) + im->slide);
        im->rebased[im->nrebased++] = where;
    }
    qsort(im->rebased, im->nrebased, 4, cmp_u32);
    if (other)
        fprintf(stderr, "qrx-darwin: %s: %u local relocations of other kinds ignored\n", im->path, other);
}
static int was_rebased(const image_t *im, uint32_t where)
{
    return im->nrebased && bsearch(&where, im->rebased, im->nrebased, 4, cmp_u32);
}

static void map_segments(qd_t *q, image_t *im)
{
    uint32_t off = 28, i;
    for (i = 0; i < im->ncmds; i++) {
        uint32_t cmd = mrd32(im, off), cs = mrd32(im, off + 4);
        if (cmd == LC_SEGMENT) {
            uint32_t vmaddr = mrd32(im, off + 24) + im->slide, vmsize = mrd32(im, off + 28);
            uint32_t fileoff = mrd32(im, off + 32), filesize = mrd32(im, off + 36);
            uint32_t initprot = mrd32(im, off + 44);
            if (!vmsize)
                goto next;
            if (!memcmp(im->m + off + 8, "__PAGEZERO", 10))
                goto next;
            if ((uint64_t)vmaddr + vmsize > QD_STUBS && vmaddr < QD_STACK_TOP)
                die("%s: segment at %08x collides with the HLE area", im->path, vmaddr);
            if (filesize > vmsize)
                filesize = vmsize;
            if ((uint64_t)fileoff + filesize > im->m_size)
                die("%s: truncated segment", im->path);
            memcpy(q->mem + vmaddr, im->m + fileoff, filesize);
            if (!im->first_seg || vmaddr < im->first_seg)
                im->first_seg = vmaddr;
            if ((initprot & 2) && (!im->first_wseg || vmaddr < im->first_wseg))
                im->first_wseg = vmaddr;
        }
    next:
        off += cs;
    }
}

static int load_image(qd_t *q, const char *path, int is_main)
{
    int i;
    for (i = 0; i < nimages; i++)
        if (!strcmp(images[i].path, path))
            return i;
    if (nimages == MAX_IMAGES)
        die("too many images");
    int idx = nimages++;
    image_t *im = &images[idx];
    memset(im, 0, sizeof *im);
    snprintf(im->path, sizeof im->path, "%s", path);
    int fd = open(path, O_RDONLY);
    struct stat st;
    if (fd < 0 || fstat(fd, &st))
        die("%s: %s", path, strerror(errno));
    im->file_size = st.st_size;
    im->file = mmap(NULL, im->file_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (im->file == MAP_FAILED)
        die("%s: cannot map", path);
    uint32_t magic = __builtin_bswap32(*(uint32_t *)im->file);
    if (magic == FAT_MAGIC) {
        uint32_t n = __builtin_bswap32(((uint32_t *)im->file)[1]), best = 0, best_rank = 0;
        for (uint32_t k = 0; k < n && k < 32; k++) {
            const uint32_t *a = (const uint32_t *)(im->file + 8 + 20 * k);
            uint32_t cpu = __builtin_bswap32(a[0]), sub = __builtin_bswap32(a[1]);
            /* the generic or G4 code before the G5 (ppc970) slice */
            uint32_t rank = cpu != CPU_PPC ? 0 : sub == 100 ? 1 : 2;
            if (rank > best_rank) {
                best_rank = rank;
                best = k;
            }
        }
        if (!best_rank)
            die("%s: no PowerPC code (Intel only?)", path);
        const uint32_t *a = (const uint32_t *)(im->file + 8 + 20 * best);
        im->m = im->file + __builtin_bswap32(a[2]);
        im->m_size = __builtin_bswap32(a[3]);
    } else if (magic == MH_MAGIC) {
        im->m = im->file;
        im->m_size = (uint32_t)im->file_size;
    } else {
        die("%s: not a PowerPC Mach-O file", path);
    }
    if (mrd32(im, 4) != CPU_PPC)
        die("%s: not PowerPC", path);
    im->filetype = mrd32(im, 12);
    im->ncmds = mrd32(im, 16);
    im->flags = mrd32(im, 24);
    if (is_main && im->filetype != MH_EXECUTE)
        die("%s: not an executable", path);

    uint32_t off = 28, c;
    for (c = 0; c < im->ncmds; c++) {
        uint32_t cmd = mrd32(im, off), cs = mrd32(im, off + 4);
        if (cs < 8 || off + cs > im->m_size)
            die("%s: bad load command", path);
        switch (cmd) {
        case LC_SYMTAB:
            im->symoff = mrd32(im, off + 8);
            im->nsyms = mrd32(im, off + 12);
            im->stroff = mrd32(im, off + 16);
            im->strsize = mrd32(im, off + 20);
            break;
        case LC_DYSYMTAB:
            im->indirectsymoff = mrd32(im, off + 56);
            im->nindirectsyms = mrd32(im, off + 60);
            im->extreloff = mrd32(im, off + 64);
            im->nextrel = mrd32(im, off + 68);
            im->locreloff = mrd32(im, off + 72);
            im->nlocrel = mrd32(im, off + 76);
            break;
        case LC_UNIXTHREAD:
            im->entry = mrd32(im, off + 16);          /* ppc_thread_state: srr0 first */
            break;
        case LC_ROUTINES:
            im->init_routine = mrd32(im, off + 8);
            break;
        case LC_LOAD_DYLIB:
        case LC_LOAD_WEAK_DYLIB:
        case LC_REEXPORT_DYLIB:
            if (im->ndeps < MAX_DEPS) {
                uint32_t no = mrd32(im, off + 8);
                im->dep_name[im->ndeps] = strndup((const char *)im->m + off + no, cs - no);
                im->dep_image[im->ndeps] = -1;
                im->ndeps++;
            }
            break;
        }
        off += cs;
    }
    /* at the preferred address unless that is taken: then slid, and the local relocations applied */
    im->slide = pick_slide(im);
    seg_range(im, &im->lo, &im->hi);
    im->lo += im->slide;
    im->hi += im->slide;
    if (getenv("QRX_DARWIN_IMAGES")) fprintf(stderr, "qrx-darwin: image %08x-%08x %s\n", im->lo, im->hi, im->path);
    if (im->slide && getenv("QRX_DARWIN_TRACE_FILES"))
        fprintf(stderr, "qrx-darwin: %s slid by %08x\n", im->path, im->slide);
    map_segments(q, im);
    rebase_image(q, im);
    index_exports(im);

    for (i = 0; i < im->ndeps; i++) {
        char file[PATH_MAX];
        if (resolve_dylib(im, im->dep_name[i], file, sizeof file)) {
            int d = load_image(q, file, 0);
            images[idx].dep_image[i] = d;      /* images[] may not move, but im is stable anyway */
        }
    }
    return idx;
}

/* the address an undefined symbol of image im binds to */
static uint32_t resolve_symbol(qd_t *q, image_t *im, uint32_t symidx)
{
    const char *name = symname(im, symidx);
    uint16_t desc = (uint16_t)((im->m[im->symoff + 12 * symidx + 6] << 8) | im->m[im->symoff + 12 * symidx + 7]);
    int ordinal = (im->flags & MH_TWOLEVEL) ? (desc >> 8) & 0xFF : 0;
    uint32_t a;
    if (ordinal > 0 && ordinal <= im->ndeps && im->dep_image[ordinal - 1] >= 0) {
        if ((a = image_export(&images[im->dep_image[ordinal - 1]], name)))
            return a;
    }
    if (ordinal == 0 || ordinal == 0xFE || ordinal == 0xFF || ordinal > im->ndeps) {
        /* flat namespace, self or the main executable: every PowerPC image first */
        for (int k = 0; k < nimages; k++)
            if ((a = image_export(&images[k], name)))
                return a;
    }
    return qd_system_symbol(q, name);
}

static int sym_undefined(const image_t *im, uint32_t i)
{
    uint8_t t = im->m[im->symoff + 12 * i + 4];
    return !(t & N_STAB) && ((t & N_TYPE) == N_UNDF || (t & N_TYPE) == N_PBUD);
}

static uint32_t sym_value(const image_t *im, uint32_t i) { return mrd32(im, im->symoff + 12 * i + 8); }

static void dyld_func_lookup(qd_t *q);
static void lazy_binder(qd_t *q);

static void bind_image(qd_t *q, image_t *im)
{
    uint32_t off = 28, c;
    for (c = 0; c < im->ncmds; c++) {
        uint32_t cmd = mrd32(im, off), cs = mrd32(im, off + 4);
        if (cmd == LC_SEGMENT) {
            uint32_t nsects = mrd32(im, off + 48), s;
            for (s = 0; s < nsects; s++) {
                uint32_t so = off + 56 + 68 * s;
                const char *sect = (const char *)im->m + so, *seg = (const char *)im->m + so + 16;
                uint32_t addr = mrd32(im, so + 32) + im->slide, size = mrd32(im, so + 36);
                uint32_t flags = mrd32(im, so + 56), r1 = mrd32(im, so + 60), r2 = mrd32(im, so + 64);
                uint32_t type = flags & 0xFF, k;
                if (type == S_LAZY_SYMBOL_POINTERS || type == S_NON_LAZY_SYMBOL_POINTERS) {
                    for (k = 0; k < size / 4; k++) {
                        if (r1 + k >= im->nindirectsyms)
                            break;
                        uint32_t ind = mrd32(im, im->indirectsymoff + 4 * (r1 + k)), v;
                        if (ind & (INDIRECT_SYMBOL_LOCAL | INDIRECT_SYMBOL_ABS)) {
                            if (!(ind & INDIRECT_SYMBOL_ABS) && im->slide && !was_rebased(im, addr + 4 * k))
                                qd_w32(q, addr + 4 * k, qd_r32(q, addr + 4 * k) + im->slide);
                            continue;
                        }
                        if (ind >= im->nsyms)
                            continue;
                        bind_lazy = type == S_LAZY_SYMBOL_POINTERS;
                        v = sym_undefined(im, ind) ? resolve_symbol(q, im, ind) : sym_value(im, ind) + im->slide;
                        bind_lazy = 0;
                        qd_w32(q, addr + 4 * k, v);
                    }
                } else if (type == S_SYMBOL_STUBS) {
                    (void)r2;       /* PowerPC stubs load through the lazy pointers bound above */
                } else if (!strncmp(seg, "__DATA", 16) && !strncmp(sect, "__dyld", 16) && size >= 8) {
                    qd_w32(q, addr, qd_stub_for(q, "dyld_lazy_symbol_binding_entry_point", lazy_binder));
                    qd_w32(q, addr + 4, qd_stub_for(q, "dyld_func_lookup", dyld_func_lookup));
                }
            }
        }
        off += cs;
    }
    /* external relocations: data words that refer to imported symbols */
    uint32_t base = (im->flags & 0x20 /* MH_SPLIT_SEGS */) ? im->first_wseg : seg_base(im);
    for (c = 0; c < im->nextrel; c++) {
        uint32_t a = mrd32(im, im->extreloff + 8 * c), w = mrd32(im, im->extreloff + 8 * c + 4);
        if (a & 0x80000000u)
            continue;                  /* scattered: not external */
        uint32_t symidx = w >> 8, len = (w >> 5) & 3, ext = (w >> 4) & 1, type = w & 0xF;
        if (!ext || len != 2 || type != 0 || symidx >= im->nsyms)
            continue;
        uint32_t where = base + a, s = resolve_symbol(q, im, symidx);
        /* prebound: the word holds the prebound address (the N_PBUD symbol's value) plus an addend */
        uint32_t old = sym_undefined(im, symidx) ? sym_value(im, symidx) : 0;
        qd_w32(q, where, qd_r32(q, where) - old + s);
    }
}

/* ---- running PowerPC code ---- */
static void unimplemented(qd_t *q)
{
    int n = (int)q->p.cpu.gpr[0];
    fprintf(stderr, "qrx-darwin: unimplemented %s (called from %08x)\n", stubs[n].name, q->p.cpu.lr);
    if (getenv("QRX_DARWIN_LENIENT")) {
        qd_ret(q, 0);
        return;
    }
    qd_exit(q, 134);
}

double qd_farg(qd_t *q, int i)
{
    double d;
    memcpy(&d, &q->p.cpu.fpr[1 + i], 8);
    return d;
}

void qd_fret(qd_t *q, double d) { memcpy(&q->p.cpu.fpr[1], &d, 8); }

void qd_exit(qd_t *q, int code)
{
    if (btrace_n) btrace_dump();
    q->exited = 1;
    q->exit_code = code;
}

void qd_set_errno(qd_t *q, int e)
{
    static int watch = -2;
    if (watch == -2) watch = getenv("QRX_DARWIN_TRACE_ERRNO") ? atoi(getenv("QRX_DARWIN_TRACE_ERRNO")) : -1;
    if (watch >= 0 && e == watch) fprintf(stderr, "qrx-darwin: errno %d (lr %08x)\n", e, q->p.cpu.lr);
    if (q->errno_addr)
        qd_w32(q, q->errno_addr, (uint32_t)e);   /* Linux and Darwin numbers agree below 35 */
}

static void segv(int sig, siginfo_t *si, void *uc)
{
    (void)uc;
    uintptr_t a = (uintptr_t)si->si_addr;
    if (a >= (uintptr_t)Q.mem && a < (uintptr_t)Q.mem + ((size_t)1 << 32))
        fprintf(stderr, "qrx-darwin: access to PowerPC address %08lx (pc near %08x%s%s, lr %08x)\n",
                (unsigned long)(a - (uintptr_t)Q.mem), Q.p.cpu.pc, Q.p.cpu.pc >= QD_STUBS && Q.p.cpu.pc < QD_STUBS_END ? " in " : "",
                Q.p.cpu.pc >= QD_STUBS && Q.p.cpu.pc < QD_STUBS_END && Q.p.cpu.gpr[0] < (uint32_t)nstubs
                    ? stubs[Q.p.cpu.gpr[0]].name : "", Q.p.cpu.lr);
    else
        fprintf(stderr, "qrx-darwin: host fault at %p (signal %d), PowerPC pc %08x%s%s, lr %08x\n", si->si_addr, sig, Q.p.cpu.pc,
                Q.p.cpu.pc >= QD_STUBS && Q.p.cpu.pc < QD_STUBS_END ? " in " : "",
                Q.p.cpu.pc >= QD_STUBS && Q.p.cpu.pc < QD_STUBS_END && Q.p.cpu.gpr[0] < (uint32_t)nstubs ? stubs[Q.p.cpu.gpr[0]].name : "",
                Q.p.cpu.lr);
    if (!(a >= (uintptr_t)Q.mem && a < (uintptr_t)Q.mem + ((size_t)1 << 32))) {
        void *bt[24];                          /* host frames, for addr2line */
        int n = backtrace(bt, 24);
        backtrace_symbols_fd(bt, n, 2);
    }
    _exit(139);
}

void qd_preempt(qd_t *q);

/* run until the return magic is reached at depth d, or the program exits */
static void run(qd_t *q, int until_depth)
{
    for (;;) {
        if (q->exited)
            return;
        qrx_ppc_status_t st;
        if (btrace_n && !q->jit) {
            uint32_t k;
            for (k = 0, st = QRX_PPC_OK; k < (1u << 20) && st == QRX_PPC_OK && !q->exited; k++) {
                uint32_t pc = q->p.cpu.pc;
                st = qrx_ppc_step(&q->p);
                if (q->p.cpu.pc != pc + 4) {
                    uint32_t *e = btrace_ring[btrace_pos++ & 65535];
                    e[0] = pc; e[1] = q->p.cpu.pc; e[2] = q->p.cpu.gpr[3];
                }
                if (q->p.cpu.pc == btrace_stop || btrace_req) { btrace_req = 0; btrace_dump(); }
                if (q->p.cpu.pc == regs_at) {    /* QRX_DARWIN_REGS_AT=pc: registers and the stack frame */
                    fprintf(stderr, "qrx-darwin: regs at %08x:", regs_at);
                    for (int r = 0; r < 32; r++) fprintf(stderr, "%s r%d=%08x", r % 8 ? "" : "\n ", r, q->p.cpu.gpr[r]);
                    fprintf(stderr, "\n stack:");
                    for (int o = 0; o < 160; o += 4) fprintf(stderr, "%s %08x", o % 32 ? "" : "\n ", qd_r32(q, q->p.cpu.gpr[1] + o));
                    fprintf(stderr, "\n");
                    {
                        uint32_t sp = q->p.cpu.gpr[1];
                        fprintf(stderr, " chain: %x", q->p.cpu.lr);
                        for (int d = 0; d < 12 && sp; d++) { sp = qd_r32(q, sp); if (!sp) break; fprintf(stderr, " %x", qd_r32(q, sp + 8)); }
                        fprintf(stderr, "\n");
                    }
                    const char *rm = getenv("QRX_DARWIN_REGS_MEM");   /* reg:offset:words[,..]: memory a register points at */
                    for (int k = 0; rm && *rm; k++) {
                        unsigned rg, off, nw;
                        int deref = *rm == '*';                 /* *reg:..: through the word the register points at */
                        if (sscanf(rm + deref, "%u:%u:%u", &rg, &off, &nw) != 3 || rg > 31) break;
                        uint32_t base = q->p.cpu.gpr[rg];
                        if (deref && base) base = qd_r32(q, base);
                        fprintf(stderr, " mem r%u+%u:", rg, off);
                        for (unsigned w = 0; w < nw && base; w++) fprintf(stderr, " %08x", qd_r32(q, base + off + 4 * w));
                        fprintf(stderr, "\n");
                        rm = strchr(rm, ',');
                        if (rm) rm++;
                    }
                }
            }
        } else if (watch_addr && !q->jit) {    /* QRX_DARWIN_WATCH with QRX_DARWIN_JIT=0: the storing instruction */
            uint32_t k;
            for (k = 0, st = QRX_PPC_OK; k < (1u << 24) && st == QRX_PPC_OK; k++) {
                uint32_t pc = q->p.cpu.pc, lr = q->p.cpu.lr;
                st = qrx_ppc_step(&q->p);
                uint32_t v = qd_r32(q, watch_addr);
                if (v != watch_val) {
                    fprintf(stderr, "qrx-darwin: watch %08x: %08x -> %08x at pc %08x (lr %08x, t%x)\n", watch_addr,
                            watch_val, v, pc, lr, qd_thread_self(q) & 0xff);
                    watch_val = v;
                    for (int r = 0; r < 32; r++)
                        fprintf(stderr, "r%d=%08x%s", r, q->p.cpu.gpr[r], r % 8 == 7 ? "\n" : " ");
                    if (getenv("QRX_DARWIN_WATCH_DUMP")) {   /* words at the address in that register */
                        int r = atoi(getenv("QRX_DARWIN_WATCH_DUMP"));
                        uint32_t a = r >= 0 && r < 32 ? q->p.cpu.gpr[r] : 0;
                        for (int k = 0; a && k < 16; k++)
                            fprintf(stderr, "%08x%s", qd_r32(q, a + 4 * k), k % 8 == 7 ? "\n" : " ");
                    }
                }
            }
        } else
            st = qrx_ppc_run_a64(&q->p, q->jit, 1u << 24);
        q->runs++;
        if (st == QRX_PPC_OK) {
            qd_preempt(q);          /* time slice used up: let the other threads run */
            continue;
        }
        if (st == QRX_PPC_TRAP && qd_r32(q, q->p.cpu.srr0) == 0x44000002u) {
            uint32_t n = q->p.cpu.gpr[0];
            if (n == 0x7FFF && q->p.cpu.srr0 == QD_RETURN_MAGIC + 4) {
                if (q->depth == until_depth)
                    return;
                fprintf(stderr, "qrx-darwin: unbalanced return\n");
                qd_exit(q, 134);
                return;
            }
            if (n > 0 && n < (uint32_t)nstubs && q->p.cpu.srr0 >= QD_STUBS && q->p.cpu.srr0 < QD_STUBS_END) {
                q->calls++;
                if (q->trace) {
                    const char *sn = !strncmp(stubs[n].name, "_objc_msgSend", 13) && q->p.cpu.gpr[4] > 0x1000 ? qd_str(q, q->p.cpu.gpr[4]) : NULL;
                    fprintf(stderr, "[%s(%x, %x, %x) lr %x t%x]%s%s\n", stubs[n].name, q->p.cpu.gpr[3], q->p.cpu.gpr[4], q->p.cpu.gpr[5], q->p.cpu.lr, qd_thread_self(q) & 0xff,
                            sn ? " " : "", sn ? sn : "");
                }
                if (stack_on && !strcmp(stubs[n].name + 1, stack_on)) {    /* debug: who calls it */
                    uint32_t sp = q->p.cpu.gpr[1];
                    fprintf(stderr, "qrx-darwin: stack %s:", stack_on);
                    fprintf(stderr, " %x", q->p.cpu.lr);
                    for (int d = 0; d < 24 && sp && sp < 0xC0000000u; d++) {
                        sp = qd_r32(q, sp);
                        if (!sp) break;
                        fprintf(stderr, " %x", qd_r32(q, sp + 8));
                    }
                    fputc('\n', stderr);
                }
                uint32_t call_lr = q->p.cpu.lr;
                stubs[n].fn(q);
                if (ret_watch && q->p.cpu.gpr[3] == ret_value)  /* QRX_DARWIN_TRACE_RET: who answers this */
                    fprintf(stderr, "qrx-darwin: %s returned %x (lr %x t%x)\n", stubs[n].name, ret_value, call_lr, qd_thread_self(q) & 0xff);
                if (q->trace > 1)               /* -tt: results too */
                    fprintf(stderr, "  -> %x\n", q->p.cpu.gpr[3]);
                if (watch_addr) {
                    uint32_t v = qd_r32(q, watch_addr);
                    if (v != watch_val) {
                        fprintf(stderr, "qrx-darwin: watch %08x: %08x -> %08x in %s (lr %08x)\n", watch_addr, watch_val, v,
                                stubs[n].name, q->p.cpu.lr);
                        watch_val = v;
                    }
                }
                continue;
            }
            fprintf(stderr, "qrx-darwin: system call %u at %08x (direct Darwin system calls are not supported yet)\n",
                    n, q->p.cpu.srr0);
            qd_exit(q, 134);
            return;
        }
        if (st == QRX_PPC_HALT) {
            fprintf(stderr, "qrx-darwin: jump to 0 (from lr %08x)\n", q->p.cpu.lr);
        } else if (st == QRX_PPC_FAULT) {
            fprintf(stderr, "qrx-darwin: bad access at %08x, pc %08x, lr %08x%s\n", q->p.fault_addr, q->p.cpu.pc, q->p.cpu.lr, q->exited ? " (after exit)" : "");
            if (getenv("QRX_DARWIN_FAULT_CHAIN")) {   /* the PowerPC return addresses up the stack */
                uint32_t sp = q->p.cpu.gpr[1];
                fprintf(stderr, "qrx-darwin: chain:");
                for (int d = 0; d < 24 && sp && sp < QD_SPACE; d++) { sp = qd_r32(q, sp); if (!sp || sp >= QD_SPACE) break; fprintf(stderr, " %x", qd_r32(q, sp + 8)); }
                fputc('\n', stderr);
            }
        } else {
            uint32_t pc = st == QRX_PPC_TRAP ? q->p.cpu.srr0 : q->p.cpu.pc;
            fprintf(stderr, "qrx-darwin: %s at %08x: %08x", st == QRX_PPC_TRAP ? "trap" : "unknown instruction",
                    pc, pc < QD_SPACE ? qd_r32(q, pc) : 0);
            for (int k = 0; k < nimages; k++)       /* where: image and offset from its first segment */
                if (pc >= images[k].lo && pc < images[k].hi)
                    fprintf(stderr, " (%s +%x, lr %08x)", images[k].path, pc - images[k].lo, q->p.cpu.lr);
            fputc('\n', stderr);
        }
        qd_exit(q, 139);
        return;
    }
}

uint32_t qd_code_ptr(qd_t *q, uint32_t fn, uint32_t *toc)
{
    for (int k = 0; k < 2; k++)
        if (fn >= q->tv_lo[k] && fn + 8 <= q->tv_hi[k]) {
            if (toc) *toc = qd_r32(q, fn + 4);
            return qd_r32(q, fn);
        }
    return fn;
}


/* the __eh_frame section of the image that holds pc (for C++ exception unwinding, qd_cxx.c) */
int qd_eh_frame_for(qd_t *q, uint32_t pc, uint32_t *start, uint32_t *size)
{
    (void)q;
    for (int k = 0; k < nimages; k++) {
        image_t *im = &images[k];
        if (pc < im->lo || pc >= im->hi) continue;
        uint32_t off = 28;
        for (uint32_t i = 0; i < im->ncmds; i++) {
            uint32_t cmd = mrd32(im, off), cs = mrd32(im, off + 4);
            if (cmd == LC_SEGMENT) {
                uint32_t ns = mrd32(im, off + 48), so = off + 56;
                for (uint32_t j = 0; j < ns; j++, so += 68)
                    if (!strncmp((const char *)im->m + so, "__eh_frame", 16)) {
                        *start = mrd32(im, so + 32) + im->slide;
                        *size = mrd32(im, so + 36);
                        return 1;
                    }
            }
            off += cs;
        }
        return 0;
    }
    return 0;
}

uint32_t qd_call(qd_t *q, uint32_t fn, int n, const uint32_t *args)
{
    qrx_ppc_state_t saved = q->p.cpu;
    int i;
    uint32_t toc = saved.gpr[2], vec = fn;
    fn = qd_code_ptr(q, fn, &toc);
    q->p.cpu.gpr[2] = toc;
    static int trace_cb = -1;
    if (trace_cb < 0) trace_cb = getenv("QRX_DARWIN_TRACE_CALLBACKS") != NULL;
    if (trace_cb)
        fprintf(stderr, "qrx-darwin: callback %08x (vector %08x) (%08x, %08x [%08x]) thread %x\n", fn, vec,
                n > 0 ? args[0] : 0, n > 1 ? args[1] : 0, n > 1 && args[1] > 0x1000 && args[1] < QD_SPACE - 4 ? qd_r32(q, args[1]) : 0,
                qd_thread_self(q) & 0xFF);
    /* a fresh frame below the caller's, with room for its parameter area */
    uint32_t sp = (saved.gpr[1] - 256) & ~15u;
    qd_w32(q, sp, saved.gpr[1]);
    for (i = 0; i < n && i < 8; i++)
        q->p.cpu.gpr[3 + i] = args[i];
    q->p.cpu.gpr[1] = sp;
    q->p.cpu.gpr[12] = fn;                    /* PIC code expects its address in r12 */
    q->p.cpu.ctr = fn;
    q->p.cpu.lr = QD_RETURN_MAGIC;
    q->p.cpu.pc = fn;
    q->depth++;
    run(q, q->depth);
    q->depth--;
    uint32_t r = q->p.cpu.gpr[3];
    q->call_f1 = q->p.cpu.fpr[1];
    q->call_r4 = q->p.cpu.gpr[4];
    q->p.cpu = saved;           /* the native caller's arguments stay readable; the result is returned */
    return r;
}

/* ---- threads: cooperative, one PowerPC state each, switched at time slices and blocking calls.
 * Each thread runs the PowerPC code on its own host stack (ucontext), so native code that calls
 * back into PowerPC can be suspended too. ---- */
#define MAX_THREADS 32
typedef struct {
    int used, done;
    ucontext_t ctx;
    void *host_stack;
    qrx_ppc_state_t cpu;
    int depth;
    uint32_t fn, arg, result, id;
    double wake;
    int stopped;                        /* Thread Manager: kStoppedThreadState */
    uint32_t sw_in, sw_in_arg, sw_out, sw_out_arg;   /* Thread Manager switchers: (ThreadID, param) */
    int coop;                           /* a cooperative Thread Manager thread (and the main thread with them) */
    uint32_t stack_top, stack_size;     /* the PowerPC stack (0: the main thread's) */
} thread_t;
static thread_t threads[MAX_THREADS] = { [0] = { .used = 1, .id = 0x8F3FF000u } };
static int cur_thread, nthreads_live = 1;

static double mono(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static int coop_owner;                  /* the cooperative thread that has the (virtual) processor */
static int in_switcher;                 /* a switcher runs: no switching meanwhile */
static void run_switcher(qd_t *q, uint32_t proc, uint32_t id, uint32_t param)
{
    if (!proc) return;
    uint32_t args[2] = { id, param };
    /* threads are switched at any instruction (time slices), so the whole register state is kept */
    qrx_ppc_state_t saved = q->p.cpu;
    int depth = q->depth;
    in_switcher = 1;
    qd_call(q, proc, 2, args);
    in_switcher = 0;
    q->p.cpu = saved;
    q->depth = depth;
}
static void switch_to(qd_t *q, int n)
{
    int c = cur_thread;
    if (n == c)
        return;
    if (!threads[c].done)              /* a finished or disposed thread has no switchers any more */
        run_switcher(q, threads[c].sw_out, threads[c].id, threads[c].sw_out_arg);
    threads[c].cpu = q->p.cpu;
    threads[c].depth = q->depth;
    cur_thread = n;
    q->p.cpu = threads[n].cpu;
    q->depth = threads[n].depth;
    swapcontext(&threads[c].ctx, &threads[n].ctx);
    /* back in thread c */
    if (!threads[c].done)
        run_switcher(q, threads[c].sw_in, threads[c].id, threads[c].sw_in_arg);
}

/* the next runnable thread after the current one (the current one if none) */
static int pick(int allow_self, int preempting)
{
    double t = 0;
    for (int k = 1; k <= MAX_THREADS; k++) {
        int n = (cur_thread + k) % MAX_THREADS;
        thread_t *th = &threads[n];
        if (!th->used || th->done || th->stopped || (n == cur_thread && !allow_self))
            continue;
        /* cooperative threads change only where the program yields (YieldToThread, blocking calls);
         * a time slice goes to the preemptive threads (pthreads) and back */
        static int all = -1;
        if (all < 0) all = getenv("QRX_DARWIN_PREEMPT_ALL") != NULL;
        if (preempting && th->coop && n != coop_owner && !all)
            continue;
        if (th->wake) {
            if (!t) t = mono();
            if (th->wake > t) continue;
            th->wake = 0;
        }
        return n;
    }
    return -1;
}

/* let the other threads run once; sleep_s > 0: this thread waits that long */
static void yield_(qd_t *q, double sleep_s, int preempting)
{
    if (nthreads_live <= 1 || in_switcher) {
        if (sleep_s > 0) usleep((useconds_t)(sleep_s * 1e6));
        return;
    }
    if (sleep_s > 0)
        threads[cur_thread].wake = mono() + sleep_s;
    for (;;) {
        int n = pick(1, preempting);
        if (n >= 0) {
            if (threads[n].coop) coop_owner = n;
            switch_to(q, n);
            return;
        }
        usleep(500);                    /* everybody sleeps */
    }
}

void qd_yield(qd_t *q, double sleep_s) { yield_(q, sleep_s, 0); }

void qd_preempt(qd_t *q)
{
    qrx_ppc_state_t saved = q->p.cpu;   /* interrupted at any instruction: nothing may change */
    qd_classic_pump(q);                 /* Time Manager tasks fire like interrupts */
    qd_sound_pump(q);                   /* and Sound Manager callbacks, so queued sound keeps flowing */
    q->p.cpu = saved;
    if (nthreads_live > 1)
        yield_(q, 0, 1);
}

static void thread_main(void)
{
    qd_t *q = &Q;
    thread_t *th = &threads[cur_thread];
    q->depth = 1;
    if (th->sw_in) {                    /* switched in for the first time */
        qrx_ppc_state_t start = q->p.cpu;
        run_switcher(q, th->sw_in, th->id, th->sw_in_arg);
        q->p.cpu = start;
        q->depth = 1;
    }
    run(q, 1);
    th->result = q->p.cpu.gpr[3];
    th->done = 1;
    nthreads_live--;
    for (;;) {                          /* never comes back here: hand over even to the last live thread */
        int n = pick(0, 0);
        if (n >= 0) {
            if (threads[n].coop) coop_owner = n;
            switch_to(q, n);
        } else
            usleep(500);
    }
}

uint32_t qd_thread_create(qd_t *q, uint32_t fn, uint32_t arg)
{
    int n;
    for (n = 1; n < MAX_THREADS; n++)
        if (!threads[n].used || threads[n].done)
            break;
    if (n >= MAX_THREADS)
        return 0;
    thread_t *th = &threads[n];
    free(th->host_stack);
    memset(th, 0, sizeof *th);
    th->used = 1;
    th->fn = fn;
    th->arg = arg;
    th->id = 0x8F3FF000u + 0x10 * (uint32_t)n;
    qd_tsd_reset(th->id);
    size_t hs = 1u << 20;
    th->host_stack = malloc(hs);
    getcontext(&th->ctx);
    th->ctx.uc_stack.ss_sp = th->host_stack;
    th->ctx.uc_stack.ss_size = hs;
    th->ctx.uc_link = NULL;
    makecontext(&th->ctx, thread_main, 0);
    /* the PowerPC side: own stack, r3 = argument, returning to the magic */
    uint32_t stack = qd_vm_alloc(q, 1u << 20);
    memset(&th->cpu, 0, sizeof th->cpu);
    th->cpu = q->p.cpu;                  /* FPSCR, MSR etc. as in the creator */
    memset(th->cpu.gpr, 0, sizeof th->cpu.gpr);
    th->stack_top = stack + (1u << 20);
    th->stack_size = 1u << 20;
    th->cpu.gpr[1] = stack + (1u << 20) - 64;
    qd_w32(q, th->cpu.gpr[1], 0);
    th->cpu.gpr[3] = arg;
    uint32_t toc = 0;
    fn = qd_code_ptr(q, fn, &toc);
    th->cpu.gpr[2] = toc;
    th->cpu.gpr[12] = fn;
    th->cpu.ctr = fn;
    th->cpu.lr = QD_RETURN_MAGIC;
    th->cpu.pc = fn;
    th->depth = 1;
    nthreads_live++;
    return th->id;
}

uint32_t qd_thread_self(qd_t *q) { (void)q; return threads[cur_thread].id; }
/* a thread's PowerPC stack (id 0: the current thread): top and size */
void qd_thread_stack(uint32_t id, uint32_t *top, uint32_t *size)
{
    thread_t *th = &threads[cur_thread];
    for (int n = 0; id && n < MAX_THREADS; n++)
        if (threads[n].used && threads[n].id == id) { th = &threads[n]; break; }
    *top = th->stack_top ? th->stack_top : QD_STACK_TOP;
    *size = th->stack_top ? th->stack_size : QD_STACK_SIZE;
}

/* wait for a thread; returns its result */
int qd_thread_join(qd_t *q, uint32_t id, uint32_t *result)
{
    for (int n = 1; n < MAX_THREADS; n++)
        if (threads[n].used && threads[n].id == id) {
            while (!threads[n].done && !q->exited)
                qd_yield(q, 0.001);
            if (result) *result = threads[n].result;
            return 0;
        }
    return 3;   /* ESRCH */
}

void qd_thread_exit(qd_t *q, uint32_t value)
{
    if (cur_thread == 0) {
        qd_exit(q, 0);
        return;
    }
    threads[cur_thread].result = value;
    threads[cur_thread].done = 1;
    nthreads_live--;
    for (;;)
        qd_yield(q, 0);
}

static thread_t *thread_by_id(uint32_t id)
{
    for (int n = 0; n < MAX_THREADS; n++)
        if (threads[n].used && !threads[n].done && threads[n].id == id) return &threads[n];
    return NULL;
}
/* Thread Manager states: a stopped thread is not scheduled until it is made ready again */
void qd_thread_set_stopped(qd_t *q, uint32_t id, int stopped)
{
    thread_t *th = thread_by_id(id);
    if (!th) return;
    th->stopped = stopped;
    if (stopped && th == &threads[cur_thread])
        while (th->stopped && nthreads_live > 1) qd_yield(q, 0);
}
void qd_thread_set_switcher(uint32_t id, uint32_t proc, uint32_t param, int in)
{
    thread_t *th = thread_by_id(id);
    if (!th) return;
    if (in) { th->sw_in = proc; th->sw_in_arg = param; }
    else { th->sw_out = proc; th->sw_out_arg = param; }
}
/* Thread Manager threads are cooperative, and so is the thread that makes them */
void qd_thread_set_coop(uint32_t id)
{
    thread_t *th = thread_by_id(id);
    if (th) th->coop = 1;
    if (!threads[cur_thread].coop) { threads[cur_thread].coop = 1; coop_owner = cur_thread; }
}
/* Mach thread calls (JavaScriptCore's collector scans the other threads' stacks): a thread's
 * registers, and holding it off the scheduler meanwhile */
int qd_thread_regs(qd_t *q, uint32_t id, qrx_ppc_state_t *out)
{
    thread_t *th = thread_by_id(id);
    if (!th) return -1;
    *out = th == &threads[cur_thread] ? q->p.cpu : th->cpu;
    return 0;
}
int qd_thread_suspend(uint32_t id, int on)
{
    thread_t *th = thread_by_id(id);
    if (!th) return -1;
    if (th != &threads[cur_thread]) th->stopped = on;    /* never itself: nothing would resume it */
    return 0;
}
int qd_thread_is_stopped(uint32_t id) { thread_t *th = thread_by_id(id); return th ? th->stopped : -1; }
void qd_thread_kill(qd_t *q, uint32_t id)
{
    thread_t *th = thread_by_id(id);
    if (!th) return;
    if (th == &threads[cur_thread]) { qd_thread_exit(q, 0); return; }
    if (th == &threads[0]) return;
    th->done = 1;
    nthreads_live--;
}

/* dyld's lookup interface (crt1 asks for __dyld_make_delayed_module_initializer_calls etc.) */
static void dyld_noop(qd_t *q) { qd_ret(q, 0); }
static void dyld_func_lookup(qd_t *q)
{
    const char *name = qd_str(q, qd_arg(q, 0));
    uint32_t out = qd_arg(q, 1);
    const qd_export_t *e = name ? qd_lookup(name) : NULL;
    uint32_t a;
    if (e && e->fn)
        a = qd_system_symbol(q, e->name);
    else
        a = qd_stub_for(q, name ? strdup(name) : "dyld?", dyld_noop);
    if (q->trace)
        fprintf(stderr, "[dyld_func_lookup %s]\n", name ? name : "?");
    qd_w32(q, out, a);
    qd_ret(q, 1);
}

static void lazy_binder(qd_t *q)
{
    fprintf(stderr, "qrx-darwin: lazy binding requested (all pointers are bound at load)\n");
    qd_exit(q, 134);
}

/* the file of the image holding an address (NSBundle bundleForClass:), of the i-th image */
const char *qd_image_path_for(uint32_t addr)
{
    for (int i = 0; i < nimages; i++)
        if (addr >= images[i].lo && addr < images[i].hi) return images[i].path;
    return NULL;
}
const char *qd_image_path_at(int i) { return i >= 0 && i < nimages ? images[i].path : NULL; }

/* the image's Objective-C classes, categories and references (before its initialisers, like dyld) */
static void map_objc(qd_t *q, image_t *im)
{
    qd_objc_section_t sec[32];
    int n = 0;
    uint32_t off = 28;
    for (uint32_t c = 0; c < im->ncmds; c++) {
        uint32_t cmd = mrd32(im, off), cs = mrd32(im, off + 4);
        if (cmd == LC_SEGMENT && !strncmp((const char *)im->m + off + 8, "__OBJC", 16)) {
            uint32_t nsects = mrd32(im, off + 48);
            for (uint32_t s = 0; s < nsects && n < 32; s++) {
                uint32_t so = off + 56 + 68 * s;
                static char names[MAX_IMAGES][32][17];
                char *nm = names[im - images][n];
                memcpy(nm, im->m + so, 16);
                nm[16] = 0;
                sec[n].name = nm;
                sec[n].addr = mrd32(im, so + 32) + im->slide;
                sec[n].size = mrd32(im, so + 36);
                n++;
            }
        }
        off += cs;
    }
    if (n) qd_objc_map_image(q, sec, n);
}

/* initialisers: dylibs first (in load order, dependencies before dependants), then the program */
static void run_initialisers(qd_t *q, int idx)
{
    image_t *im = &images[idx];
    if (im->initialised)
        return;
    im->initialised = 1;
    for (int i = 0; i < im->ndeps; i++)
        if (im->dep_image[i] >= 0)
            run_initialisers(q, im->dep_image[i]);
    uint32_t argv[4] = { 0 };
    map_objc(q, im);
    if (im->init_routine)
        qd_call(q, im->init_routine + im->slide, 0, argv);
    uint32_t off = 28, c;
    for (c = 0; c < im->ncmds && !q->exited; c++) {
        uint32_t cmd = mrd32(im, off), cs = mrd32(im, off + 4);
        if (cmd == LC_SEGMENT) {
            uint32_t nsects = mrd32(im, off + 48), s;
            for (s = 0; s < nsects; s++) {
                uint32_t so = off + 56 + 68 * s;
                if ((mrd32(im, so + 56) & 0xFF) != S_MOD_INIT_FUNC_POINTERS)
                    continue;
                uint32_t addr = mrd32(im, so + 32) + im->slide, size = mrd32(im, so + 36);
                for (uint32_t k = 0; k < size / 4 && !q->exited; k++)
                    qd_call(q, qd_r32(q, addr + 4 * k), 0, argv);
            }
        }
        off += cs;
    }
}

/* a Mach-O bundle or dylib loaded at run time (CFBundleLoadExecutable: plug-ins, HID Utilities):
 * placed, bound and initialised like the program's own images; returns the image index or -1 */
int qd_load_bundle(qd_t *q, const char *path)
{
    struct stat st;
    uint8_t m[4];
    FILE *f = stat(path, &st) || !S_ISREG(st.st_mode) ? NULL : fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(m, 1, 4, f);
    fclose(f);
    uint32_t magic = n == 4 ? (uint32_t)m[0] << 24 | m[1] << 16 | m[2] << 8 | m[3] : 0;
    if (magic != MH_MAGIC && magic != FAT_MAGIC) return -1;
    int first = nimages, idx = load_image(q, path, 0);
    for (int k = nimages - 1; k >= first; k--)
        bind_image(q, &images[k]);
    for (int k = first; k < nimages && !q->exited; k++)
        run_initialisers(q, k);
    if (getenv("QRX_DARWIN_TRACE_FILES"))
        fprintf(stderr, "qrx-darwin: loaded bundle %s (image %d)\n", path, idx);
    return idx;
}
uint32_t qd_bundle_symbol(qd_t *q, int idx, const char *name)
{
    (void)q;
    return idx >= 0 && idx < nimages ? image_export(&images[idx], name) : 0;
}

/* dyld's image list and NSSymbol API over the PowerPC images (index 0: the program) */
static uint32_t image_header(const image_t *im)
{
    uint32_t off = 28;
    for (uint32_t i = 0; i < im->ncmds; i++) {
        if (mrd32(im, off) == LC_SEGMENT && mrd32(im, off + 32) == 0 && mrd32(im, off + 36))
            return mrd32(im, off + 24) + im->slide;     /* the segment that maps the file's start */
        off += mrd32(im, off + 4);
    }
    return 0;
}
static int image_of_header(uint32_t h)
{
    for (int k = 0; k < nimages; k++)
        if (image_header(&images[k]) == h) return k;
    return -1;
}
static void d_image_count(qd_t *q) { qd_ret(q, (uint32_t)nimages); }
static void d_get_image_header(qd_t *q) { uint32_t i = qd_arg(q, 0); qd_ret(q, i < (uint32_t)nimages ? image_header(&images[i]) : 0); }
static void d_get_image_slide(qd_t *q) { uint32_t i = qd_arg(q, 0); qd_ret(q, i < (uint32_t)nimages ? images[i].slide : 0); }
static void d_get_image_name(qd_t *q)
{
    static uint32_t names[MAX_IMAGES];
    uint32_t i = qd_arg(q, 0);
    if (i >= (uint32_t)nimages) { qd_ret(q, 0); return; }
    if (!names[i]) names[i] = qd_strdup(q, i == 0 && q->exe_path ? q->exe_path : images[i].path);
    qd_ret(q, names[i]);
}
/* NSSymbol: the symbol's address itself */
static void d_NSLookupSymbolInImage(qd_t *q)
{
    int k = image_of_header(qd_arg(q, 0));
    const char *n = qd_str(q, qd_arg(q, 1));
    qd_ret(q, k >= 0 && n ? image_export(&images[k], n) : 0);
}
static void d_NSLookupAndBindSymbol(qd_t *q)
{
    const char *n = qd_str(q, qd_arg(q, 0));
    uint32_t a = 0;
    for (int k = 0; n && k < nimages && !a; k++) a = image_export(&images[k], n);
    if (!a && n && qd_lookup(n)) a = qd_system_symbol(q, n);
    qd_ret(q, a);
}
static void d_NSIsSymbolNameDefined(qd_t *q)
{
    const char *n = qd_str(q, qd_arg(q, 0));
    int ok = 0;
    for (int k = 0; n && k < nimages && !ok; k++) ok = image_export(&images[k], n) != 0;
    qd_ret(q, ok || (n && qd_lookup(n)));
}
static void d_NSAddressOfSymbol(qd_t *q) { qd_ret(q, qd_arg(q, 0)); }
static void d_dyld_get_image_header_containing_address(qd_t *q)
{
    uint32_t a = qd_arg(q, 0);
    for (int k = 0; k < nimages; k++)
        if (a >= images[k].lo && a < images[k].hi) { qd_ret(q, image_header(&images[k])); return; }
    qd_ret(q, 0);
}
const qd_export_t qd_dyld[] = {
    { "__dyld_image_count", d_image_count }, { "__dyld_get_image_header", d_get_image_header },
    { "__dyld_get_image_vmaddr_slide", d_get_image_slide }, { "__dyld_get_image_name", d_get_image_name },
    { "_NSLookupSymbolInImage", d_NSLookupSymbolInImage }, { "__dyld_NSLookupSymbolInImage", d_NSLookupSymbolInImage },
    { "_NSLookupAndBindSymbol", d_NSLookupAndBindSymbol }, { "_NSIsSymbolNameDefined", d_NSIsSymbolNameDefined },
    { "_NSAddressOfSymbol", d_NSAddressOfSymbol }, { "__dyld_NSAddressOfSymbol", d_NSAddressOfSymbol },
    { "__dyld_get_image_header_containing_address", d_dyld_get_image_header_containing_address },
    { "_dyld_get_image_header_containing_address", d_dyld_get_image_header_containing_address },
    { NULL, NULL },
};

/* HFS+ is case-insensitive: a component that does not exist is looked up ignoring case */
void qd_fold_case(char *path)
{
    struct stat st;
    if (!path[0] || !stat(path, &st))
        return;
    char *p = path + 1;
    for (;;) {
        char *sl = strchr(p, '/');
        if (sl) *sl = 0;
        if (stat(path, &st)) {
            char *last = strrchr(path, '/');
            const char *dir = last == path ? "/" : path;
            if (last) {
                *last = 0;
                DIR *d = opendir(last == path ? "/" : dir);
                *last = '/';
                if (d) {
                    struct dirent *e;
                    while ((e = readdir(d)))
                        if (!strcasecmp(e->d_name, last + 1) && strlen(e->d_name) == strlen(last + 1)) {
                            memcpy(last + 1, e->d_name, strlen(e->d_name));
                            break;
                        }
                    closedir(d);
                }
            }
        }
        if (!sl) break;
        *sl = '/';
        p = sl + 1;
    }
}

const char *qd_host_path(qd_t *q, const char *mac_path, char *buf, size_t size)
{
    (void)q;
    snprintf(buf, size, "%s", mac_path);
    qd_fold_case(buf);
    return buf;
}

/* "Foo.app" -> Foo.app/Contents/MacOS/<CFBundleExecutable> (or the only file there) */
static const char *app_executable(const char *path, char *out, size_t size)
{
    struct stat st;
    if (stat(path, &st) || !S_ISDIR(st.st_mode))
        return path;
    char plist[PATH_MAX];
    snprintf(plist, sizeof plist, "%s/Contents/Info.plist", path);
    FILE *f = fopen(plist, "rb");
    if (f) {
        char buf[65536];
        size_t n = fread(buf, 1, sizeof buf - 1, f);
        fclose(f);
        buf[n] = 0;
        char *k = strstr(buf, "<key>CFBundleExecutable</key>");
        if (k && (k = strstr(k, "<string>"))) {
            k += 8;
            char *e = strstr(k, "</string>");
            if (e) {
                *e = 0;
                snprintf(out, size, "%s/Contents/MacOS/%s", path, k);
                return out;
            }
        }
    }
    die("%s: no CFBundleExecutable", path);
    return NULL;
}

int main(int argc, char **argv)
{
    qd_t *q = &Q;
    int i = 1;
    if (getenv("QRX_DARWIN_BTRACE_AT")) btrace_stop = (uint32_t)strtoul(getenv("QRX_DARWIN_BTRACE_AT"), NULL, 16);
    if (getenv("QRX_DARWIN_REGS_AT")) { regs_at = (uint32_t)strtoul(getenv("QRX_DARWIN_REGS_AT"), NULL, 16); if (!btrace_n) btrace_n = 1; }
    stack_on = getenv("QRX_DARWIN_STACK_ON");
    if (getenv("QRX_DARWIN_TRACE_RET")) { ret_watch = 1; ret_value = (uint32_t)strtoul(getenv("QRX_DARWIN_TRACE_RET"), NULL, 16); }
    if (getenv("QRX_DARWIN_BTRACE")) btrace_n = (uint32_t)strtoul(getenv("QRX_DARWIN_BTRACE"), NULL, 0);
    if (getenv("QRX_DARWIN_WATCH")) watch_addr = (uint32_t)strtoul(getenv("QRX_DARWIN_WATCH"), NULL, 16) & ~3u;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (!strcmp(argv[i], "-t"))
            q->trace = 1;
        else if (!strcmp(argv[i], "-tt"))
            q->trace = 2;
        else if (!strcmp(argv[i], "-s"))
            setenv("QRX_DARWIN_STATS", "1", 1);
        else if (!strcmp(argv[i], "--missing") && i + 1 < argc) {
            /* triage: which of the C names in a file (one per line) have no implementation */
            FILE *f = fopen(argv[++i], "r");
            char b[512], m[520], found[520];
            unsigned n = 0;
            while (f && fgets(b, sizeof b, f)) {
                b[strcspn(b, "\r\n")] = 0;
                if (!*b) continue;
                snprintf(m, sizeof m, "_%s", b);
                if (!qd_lookup_gl(m, found, sizeof found)) { printf("%s\n", b); n++; }
            }
            if (f) fclose(f);
            fprintf(stderr, "qrx-darwin: %u names not implemented\n", n);
            return 0;
        }
        else
            break;
    }
    if (i >= argc) {
        fprintf(stderr, "usage: qrx-darwin [-t] [-s] PROGRAM|APP.app [ARGS...]\n"
                        "  runs a Mac OS X PowerPC program (QRX_DARWIN_JIT=0: interpreter only,\n"
                        "  QRX_DARWIN_MISSING=1: list unbound system symbols, QRX_DARWIN_LENIENT=1: they return 0)\n");
        return 2;
    }
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = segv;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    signal(SIGUSR1, btrace_signal);      /* with QRX_DARWIN_BTRACE: dump the branch ring now */

    char exe[PATH_MAX], real[PATH_MAX];
    const char *path = app_executable(argv[i], exe, sizeof exe);
    if (!realpath(path, real))
        die("%s: %s", path, strerror(errno));
    q->exe_path = real;
    space_init(q);
    extern void qd_libsystem_init(qd_t *q);
    qd_libsystem_init(q);

    uint32_t pef_main = 0;
    int main_img = -1;
    if (qd_pef_is_pef(real)) {
        pef_main = qd_pef_load(q, real);
        if (pef_main) qd_open_app_resources(real);
        qd_set_default_dir(real);
        if (!pef_main)
            die("%s: cannot load this CFM program", real);
    } else {
        main_img = load_image(q, real, 1);
        /* X.app/Contents/MacOS/X: Contents/Resources/X.rsrc is the application's resource file */
        char rs[PATH_MAX], *m = strstr(real, "/Contents/MacOS/");
        if (m && !strchr(m + 16, '/')) {
            snprintf(rs, sizeof rs, "%.*s/Contents/Resources/%s.rsrc", (int)(m - real), real, m + 16);
            extern int qd_open_app_rsrc_file(const char *path);
            if (!access(rs, R_OK)) qd_open_app_rsrc_file(rs);
        }
    }
    for (int k = nimages - 1; k >= 0; k--)
        bind_image(q, &images[k]);
    if (unresolved_count)
        fprintf(stderr, "qrx-darwin: %u system symbols not implemented yet (QRX_DARWIN_MISSING=1 lists them)\n",
                unresolved_count);

    /* the stack the kernel builds: argc, argv[], 0, envp[], 0, exec path, 0 */
    /* a URL among the arguments is not an argument on a Mac: it arrives as a 'GURL' Apple event */
    for (int k = i + 1; k < argc; k++)
        if (strstr(argv[k], "://") && !getenv("QRX_DARWIN_URL_ARGV")) { qd_ae_queue_url(argv[k]); memmove(argv + k, argv + k + 1, sizeof *argv * (size_t)(argc - k)); argc--; k--; }
    uint32_t sp = QD_STACK_TOP - 4096, nargs = (uint32_t)(argc - i);
    extern char **environ;
    int nenv = 0;
    while (environ[nenv])
        nenv++;
    uint32_t *ptrs = calloc(nargs + nenv + 8, 4);
    uint32_t strs = QD_STACK_TOP - 4096 - 65536, sp_str = strs;
    #define PUSHSTR(s) ({ uint32_t _a = sp_str; size_t _n = strlen(s) + 1; \
        if (sp_str + _n > QD_STACK_TOP - 4096) die("arguments too long"); \
        memcpy(q->mem + sp_str, s, _n); sp_str += (uint32_t)_n; _a; })
    uint32_t np = 0;
    ptrs[np++] = nargs;
    ptrs[np++] = PUSHSTR(real);                       /* argv[0]: the program's path */
    for (int k = i + 1; k < argc; k++)
        ptrs[np++] = PUSHSTR(argv[k]);
    ptrs[np++] = 0;
    for (int k = 0; k < nenv; k++)
        if (strncmp(environ[k], "QRX_", 4))
            ptrs[np++] = PUSHSTR(environ[k]);
    ptrs[np++] = 0;
    ptrs[np++] = PUSHSTR(real);                       /* apple[0]: exec path */
    ptrs[np++] = 0;
    sp = (strs - 4 * np - 64) & ~15u;
    for (uint32_t k = 0; k < np; k++)
        qd_w32(q, sp + 4 * k, ptrs[k]);
    q->p.cpu.gpr[1] = sp - 64;                         /* room below for the initialisers' frames */

    if (pef_main) {
        /* CFM: the fragment's init routine, then the main vector; returning from it ends the program */
        q->p.cpu.gpr[1] = sp;
        for (int k = 0; k < nimages && !q->exited; k++)
            run_initialisers(q, k);
        if (!q->exited)
            qd_pef_init(q);
        if (!q->exited)
            qd_call(q, pef_main, 0, NULL);
        if (!q->exited)
            qd_exit(q, 0);
    }
    for (int k = 1; k < nimages && !q->exited; k++)
        run_initialisers(q, k);
    if (!q->exited)
        run_initialisers(q, main_img);
    q->p.cpu.gpr[1] = sp;
    q->p.cpu.pc = images[main_img].entry;
    q->p.cpu.lr = 0;
    q->p.cpu.gpr[3] = 0;
    if (!q->exited)
        run(q, -1);
    if (getenv("QRX_DARWIN_STATS")) {
        fprintf(stderr, "qrx-darwin: %llu runs, %llu calls into the HLE, %d images, %d stubs\n", q->runs, q->calls,
                nimages, nstubs - 1);
        if (q->jit) {
            qrx_a64_stats_t s;
            qrx_a64_stats(q->jit, &s);
            fprintf(stderr, "qrx-darwin: JIT %llu blocks, %llu instructions translated, %llu interpreted\n",
                    (unsigned long long)s.blocks, (unsigned long long)s.jit_insns, (unsigned long long)s.interp_insns);
        }
    }
    fflush(NULL);
    return q->exit_code;
}
