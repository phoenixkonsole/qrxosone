/*
 * QRXOS4: the AmigaOS 4 loader and interface dispatch (see qrx_os4.h).
 */
#include "qrx_os4.h"
#include "qrx_mos_fast.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <strings.h>
#include <math.h>

#include "os4gen/qrx_os4_gen.h"

#define MEMF_CLEAR (1u << 16)

/* struct InterfaceData (exec/interfaces.h) */
#define IFD_LIBBASE 16u
#define IFD_REFCOUNT 20u
#define IFD_VERSION 24u
#define IFD_FLAGS 28u
#define IFD_POSSIZE 36u
#define IFD_IEXEC 44u
#define EXECBASE_PRIVATE07 670u   /* exec's private interface */
#define QRX_OS4_DEF_EXECPRIVATE (-2)
#define QRX_OS4_DEF_BOOPSI (-3)        /* h_Entry of the system BOOPSI classes */
#define QRX_OS4_DEF_MUI (-4)
#define QRX_OS4_DEF_MESA (-11)             /* mesa.library on the GL door (qrx_os4_mesa.c) */
#define QRX_OS4_DEF_MINIGL (-12)           /* minigl.library: opens, every call answers 0 */
#define QRX_OS4_DEF_PTHREADS (-9)            /* pthreads.library "main" (qrx_os4_pthreads.c) */
#define QRX_OS4_DEF_PTSCHED (-10)            /* its "ptsched" */
#define QRX_OS4_DEF_AHI (-8)               /* ahi.device's IAHI (no XML in the SDK) */
static uint32_t ahi_method(qrx_mos_t *m, uint32_t slot);
#define QRX_OS4_DEF_DYNSTART (-5)          /* the entry of a dynamically linked program */
#define QRX_OS4_DEF_MATH (-7)             /* clib4 math functions done natively */
#define QRX_OS4_DEF_AFTERMAIN (-6)         /* where main returns to (newlib start) */           /* muimaster.library: not in the AmigaOS 4 SDK */   /* read by the startup code of 2009's newlib */

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }

/* ------------------------------------------------------------------ loader */

int qrx_os4_is_os4(const uint8_t *d, uint32_t size)
{
    return size >= 52 && !memcmp(d, "\x7f" "ELF", 4) && d[4] == 1 && d[5] == 2 &&
           be16(d + 16) == 2 /* ET_EXEC */ && be16(d + 18) == 20 /* EM_PPC */;
}

static qrx_mos_status_t fail(qrx_mos_t *m, qrx_mos_status_t st, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(m->error, sizeof(m->error), fmt, ap);
    va_end(ap);
    return st;
}

static void setup_interfaces(qrx_mos_t *m, qrx_os4_t *o);
static uint32_t make_iface(qrx_mos_t *m, qrx_os4_t *o, int def, uint32_t libbase, uint16_t nslots,
                           const char *name);
static uint32_t os4_magic(qrx_mos_t *m, uint32_t pc);
static void math_patch(qrx_mos_t *m, qrx_os4_t *o, uint32_t iface);

typedef struct {
    uint32_t image, image_size, delta, ctors, dtors, sda, entry;
    uint32_t data_lo, data_hi;     /* the writable segment (data and bss), loaded addresses */
} os4img_t;
static uint32_t dispatch(qrx_mos_t *m, qrx_os4_t *o, qrx_os4_iface_t *f, uint32_t slot);

/* Every image load_image loaded (the program, LoadSeg'ed programs, libraries from files): its
 * code is PowerPC code for exec's IsNative (AmiSSL emulates the callbacks it thinks are 68k). */
static struct { uint32_t lo, hi; } images[256];
static unsigned nimages;

static int in_image(uint32_t a)
{
    unsigned i;
    for (i = 0; i < nimages; i++)
        if (a >= images[i].lo && a < images[i].hi)
            return 1;
    return 0;
}

int qrx_os4_in_image(uint32_t a)
{
    return in_image(a);
}

/* Loads an AmigaOS 4 ELF image (program or library) into one block of guest memory and applies
 * its relocations. */
static void near_reserve(qrx_mos_t *m, uint32_t image_size);
static qrx_mos_status_t load_image(qrx_mos_t *m, const uint8_t *d, uint32_t size, os4img_t *img)
{
    uint32_t phoff, phnum, phentsize, shoff, shnum, shentsize, i, lo = 0xFFFFFFFFu, hi = 0, raw;
    int nosyms = 0;

    memset(img, 0, sizeof(*img));
    if (!qrx_os4_is_os4(d, size))
        return fail(m, QRX_MOS_ERR_FORMAT, "not an AmigaOS 4 executable (ELF32 BE PPC ET_EXEC)");
    phoff = be32(d + 28);
    shoff = be32(d + 32);
    phentsize = be16(d + 42);
    phnum = be16(d + 44);
    shentsize = be16(d + 46);
    shnum = be16(d + 48);
    if ((uint64_t)phoff + (uint64_t)phnum * phentsize > size || (uint64_t)shoff + (uint64_t)shnum * shentsize > size)
        return fail(m, QRX_MOS_ERR_FORMAT, "truncated ELF headers");

    /* One block for all PT_LOAD segments, at their relative positions. */
    for (i = 0; i < phnum; i++) {
        const uint8_t *ph = d + phoff + i * phentsize;
        if (be32(ph) != 1)
            continue;
        if (be32(ph + 8) < lo)
            lo = be32(ph + 8);
        if (be32(ph + 8) + be32(ph + 20) > hi)
            hi = be32(ph + 8) + be32(ph + 20);
    }
    if (hi <= lo)
        return fail(m, QRX_MOS_ERR_FORMAT, "no loadable segment");
    /* A program stripped after linking with -q keeps its relocations but loses the symbol
     * table they name (sh_link 0). Its sections hold the final values for the link address,
     * so moving it by a multiple of 64 KiB only adds the distance to the absolute words and
     * high halves; the low halves stay. */
    for (i = 0; i < shnum; i++) {
        const uint8_t *sh = d + shoff + i * shentsize;
        uint32_t ln = be32(sh + 24), ti = be32(sh + 28);
        if (be32(sh + 4) != 4 /* SHT_RELA */ || ti >= shnum || !(be32(d + shoff + ti * shentsize + 8) & 2u))
            continue;
        if (ln == 0 || ln >= shnum || be32(d + shoff + ln * shentsize + 4) != 2 /* SHT_SYMTAB */)
            nosyms = 1;
    }
    raw = qrx_mos_alloc(m, hi - lo + (nosyms ? 0x20000u : 64u), MEMF_CLEAR);
    if (!raw)
        return fail(m, QRX_MOS_ERR_MEMORY, "no memory for the %u-byte image", hi - lo);
    img->image = nosyms ? ((raw + 0xFFFFu) & ~0xFFFFu) + (lo & 0xFFFFu) : (raw + 31u) & ~31u;
    img->image_size = hi - lo;
    if (nimages < 256) {
        images[nimages].lo = img->image;
        images[nimages].hi = img->image + img->image_size;
        nimages++;
    }
    img->delta = img->image - lo;
    if (qrx_mos_env_on("QRX_OS4_LOADLOG"))      /* where an ELF lands: its link address + delta */
        qrx_mos_log(m, "ELF image 0x%08x..0x%08x, link 0x%08x, delta 0x%08x", img->image,
                    img->image + img->image_size, lo, img->delta);
    for (i = 0; i < phnum; i++) {
        const uint8_t *ph = d + phoff + i * phentsize;
        uint32_t off = be32(ph + 4), va = be32(ph + 8), fsz = be32(ph + 16);
        if (be32(ph) != 1)
            continue;
        if (fsz && (uint64_t)off + fsz > size)      /* a bss-only segment may name any offset */
            return fail(m, QRX_MOS_ERR_FORMAT, "segment outside the file");
        qrx_mos_put(m, va + img->delta, d + off, fsz);
        if ((be32(ph + 24) & 2u) && !img->data_lo) {                 /* PF_W */
            img->data_lo = va + img->delta;
            img->data_hi = va + img->delta + be32(ph + 20);
        }
    }

    /* Symbols: _SDA_BASE_ for r13. */
    img->sda = 0;
    for (i = 0; i < shnum; i++) {
        const uint8_t *sh = d + shoff + i * shentsize;
        if (be32(sh + 4) == 2 /* SHT_SYMTAB */) {
            const uint8_t *strsh = d + shoff + be32(sh + 24) * shentsize;
            uint32_t n = be32(sh + 20) / 16, k;
            for (k = 0; k < n; k++) {
                const uint8_t *s = d + be32(sh + 16) + k * 16;
                uint32_t nm = be32(strsh + 16) + be32(s);
                if (nm < size && !strcmp((const char *)d + nm, "_SDA_BASE_"))
                    img->sda = be32(s + 4) + img->delta;
            }
        }
    }

    /* .ctors and .dtors: the startup code of older newlibs leaves them to newlib.library */
    if (be16(d + 50) < shnum) {
        const uint8_t *strsh = d + shoff + be16(d + 50) * shentsize;
        for (i = 0; i < shnum; i++) {
            const uint8_t *sh = d + shoff + i * shentsize;
            uint32_t nm = be32(strsh + 16) + be32(sh);
            if (nm >= size || !(be32(sh + 8) & 2u))
                continue;
            if (!strcmp((const char *)d + nm, ".ctors"))
                img->ctors = be32(sh + 12) + img->delta;
            else if (!strcmp((const char *)d + nm, ".dtors"))
                img->dtors = be32(sh + 12) + img->delta;
        }
    }

    /* Relocations kept by ld -q: only the absolute ones change when the image moves. */
    for (i = 0; i < shnum; i++) {
        const uint8_t *sh = d + shoff + i * shentsize, *symsh, *tsh;
        uint32_t n, k;
        if (be32(sh + 4) != 4 /* SHT_RELA */)
            continue;
        tsh = d + shoff + be32(sh + 28) * shentsize;          /* the section it applies to */
        if (!(be32(tsh + 8) & 2u))                             /* not SHF_ALLOC: debug info */
            continue;
        symsh = d + shoff + be32(sh + 24) * shentsize;
        n = be32(sh + 20) / 12;
        for (k = 0; k < n && nosyms; k++) {        /* no symbol table: see above */
            const uint8_t *r = d + be32(sh + 16) + k * 12;
            uint32_t where = be32(r) + img->delta, type = be32(r + 4) & 0xFF;
            if (!qrx_mos_valid(m, where, 4))
                return fail(m, QRX_MOS_ERR_RELOC, "relocation outside the image at 0x%08x", where);
            switch (type) {
            case 1:  /* ADDR32 */
            case 24: qrx_mos_wr32(m, where, qrx_mos_rd32(m, where) + img->delta); break;  /* UADDR32 */
            case 5:  /* ADDR16_HI */
            case 6:  qrx_mos_wr16(m, where, (uint16_t)(qrx_mos_rd16(m, where) + (img->delta >> 16))); break;
            case 2: case 7: case 8: case 9:     /* absolute branches */
                return fail(m, QRX_MOS_ERR_RELOC, "relocation type %u without a symbol table", type);
            default:
                break;  /* relative ones and low halves stay */
            }
            m->relocs++;
        }
        for (k = 0; k < n && !nosyms; k++) {
            const uint8_t *r = d + be32(sh + 16) + k * 12;
            uint32_t where = be32(r) + img->delta, info = be32(r + 4), add = be32(r + 8);
            uint32_t type = info & 0xFF, symi = info >> 8;
            const uint8_t *sym = d + be32(symsh + 16) + symi * 16;
            uint16_t shndx = be16(sym + 14);
            uint32_t v;
            if (shndx == 0 && symi != 0 && (sym[12] >> 4) != 2 /* STB_WEAK */)
                return fail(m, QRX_MOS_ERR_UNDEFINED, "undefined symbol in relocation %u of %s", k, "image");
            /* an undefined weak symbol is 0 (__register_frame_info...) */
            v = be32(sym + 4) + add + (shndx == 0xFFF1 || (shndx == 0 && symi != 0) ? 0u : img->delta);
            if (!qrx_mos_valid(m, where, 4))
                return fail(m, QRX_MOS_ERR_RELOC, "relocation outside the image at 0x%08x", where);
            switch (type) {
            case 0:  /* NONE */
            case 10: /* REL24 */
            case 11: /* REL14 */
            case 12: /* REL14_BRTAKEN */
            case 13: /* REL14_BRNTAKEN */
            case 18: /* PLTREL24: a branch, resolved by the static link */
            case 23: /* LOCAL24PC */
            case 26: /* REL32 */
            case 32: /* SDAREL16 */
            case 109: /* EMB_SDA21 */
            case 210: /* AMIGAOS_BREL: from the data base (-mbaserel, AmiSSL) */
            case 211: /* AMIGAOS_BREL_LO */
            case 212: /* AMIGAOS_BREL_HI */
            case 213: /* AMIGAOS_BREL_HA */
                break;  /* relative: the whole image moves */
            case 1:                                                                  /* ADDR32 */
            case 24: qrx_mos_wr32(m, where, v); break;                               /* UADDR32 */
            case 7:  /* ADDR14 */
            case 8:  /* ADDR14_BRTAKEN */
            case 9:  qrx_mos_wr32(m, where, (qrx_mos_rd32(m, where) & 0xFFFF0003u) | (v & 0xFFFCu)); break;
            case 25: qrx_mos_wr16(m, where, (uint16_t)v); break;                     /* UADDR16 */
            case 2:  qrx_mos_wr32(m, where, (qrx_mos_rd32(m, where) & 0xFC000003u) | (v & 0x03FFFFFCu)); break;
            case 3:
            case 4:  qrx_mos_wr16(m, where, (uint16_t)v); break;                     /* ADDR16, _LO */
            case 5:  qrx_mos_wr16(m, where, (uint16_t)(v >> 16)); break;             /* _HI */
            case 6:  qrx_mos_wr16(m, where, (uint16_t)((v + 0x8000u) >> 16)); break; /* _HA */
            default:
                return fail(m, QRX_MOS_ERR_RELOC, "relocation type %u not supported", type);
            }
            m->relocs++;
        }
    }
    img->entry = be32(d + 24) + img->delta;
    qrx_mos_jit_flush(m);               /* new code: the guest JIT's old blocks may lie there */
    return QRX_MOS_OK;
}

qrx_mos_status_t qrx_os4_load(qrx_mos_t *m, qrx_os4_t *o, const uint8_t *d, uint32_t size)
{
    os4img_t img;
    qrx_mos_status_t st;
    memset(o, 0, sizeof(*o));
    if (qrx_os4_dyn_is_dynamic(d, size)) {
        /* linked against shared objects: after the interfaces, the dynamic linker runs from
         * the program's first instruction (dyn_start) */
        uint32_t entry = 0, sda = 0, g;
        m->ext = o;
        m->ext_magic = os4_magic;
        m->keep_tasks = 1;
        setup_interfaces(m, o);
        st = qrx_os4_dyn_load(m, o, d, size, &entry, &sda);
        if (st != QRX_MOS_OK)
            return fail(m, st, "%s", m->error[0] ? m->error : "dynamic linking failed");
        o->image = entry & ~0xFFFFu;
        o->image_size = 0x01000000u;
        m->sda_base = sda;
        o->dyn_entry = entry;
        g = make_iface(m, o, QRX_OS4_DEF_DYNSTART, 0, 1, "dynamic.start");
        m->entry = g ? qrx_mos_rd32(m, g + QRX_OS4_IFACE_DATA) : entry;
        return QRX_MOS_OK;
    }
    st = load_image(m, d, size, &img);
    if (st != QRX_MOS_OK)
        return st;
    near_reserve(m, img.image_size);
    o->image = img.image;
    o->image_size = img.image_size;
    o->delta = img.delta;
    o->ctors = img.ctors;
    o->dtors = img.dtors;
    m->sda_base = img.sda;
    m->entry = img.entry;
    m->ext = o;
    m->ext_magic = os4_magic;
    m->keep_tasks = 1;
    setup_interfaces(m, o);
    return QRX_MOS_OK;
}

/* -------------------------------------------------------------- interfaces */

/* a library's name in the SDK's tables, with or without its drawer ("gadgets/layout.gadget") */
static int same_lib(const char *table, const char *name)
{
    const char *a = strrchr(table, '/'), *b = strrchr(name, '/');
    return !strcmp(table, name) || !strcmp(a ? a + 1 : table, b ? b + 1 : name);
}

static int find_def(const char *openname, const char *iface)
{
    uint32_t i;
    for (i = 0; i < QRX_OS4_NIFACEDEFS; i++)
        if (same_lib(qrx_os4_ifacedefs[i].openname, openname) && !strcmp(qrx_os4_ifacedefs[i].iface, iface))
            return (int)i;
    return -1;
}

/* 1 if the SDK has interfaces for this library at all (application.library has no "main"). */
static int find_openname(const char *openname)
{
    uint32_t i;
    for (i = 0; i < QRX_OS4_NIFACEDEFS; i++)
        if (same_lib(qrx_os4_ifacedefs[i].openname, openname))
            return 1;
    return 0;
}

static int mos_lib_index(qrx_mos_t *m, const char *openname)
{
    uint32_t i;
    for (i = 0; i < m->nlibs; i++)
        if (!strcmp(m->libs[i].def->name, openname))
            return (int)i;
    return -1;
}

static uint32_t make_iface(qrx_mos_t *m, qrx_os4_t *o, int def, uint32_t libbase, uint16_t nslots,
                           const char *name)
{
    uint32_t i, g;
    qrx_os4_iface_t *f;
    for (i = 0; i < o->nifaces; i++)       /* one interface per library and name is enough */
        if (o->ifaces[i].def == def && o->ifaces[i].libbase == libbase && !strcmp(o->ifaces[i].name, name))
            return o->ifaces[i].guest;
    if (o->nifaces >= sizeof(o->ifaces) / sizeof(o->ifaces[0]))
        return 0;
    g = qrx_mos_perm(m, QRX_OS4_IFACE_DATA + 4u * nslots, 16);
    if (!g)
        return 0;
    f = &o->ifaces[o->nifaces];
    f->guest = g;
    f->def = def;
    f->libbase = libbase;
    f->nslots = nslots;
    f->name = name;
    f->mos_lib = def >= 0 ? mos_lib_index(m, qrx_os4_ifacedefs[def].openname) : -1;
    /* struct InterfaceData: a packed struct Node (14 bytes), then naturally aligned fields */
    qrx_mos_wr8(m, g + 8, 0);                        /* ln_Type */
    qrx_mos_wr32(m, g + 10, qrx_mos_perm_str(m, name));
    qrx_mos_wr32(m, g + IFD_LIBBASE, libbase);
    qrx_mos_wr32(m, g + IFD_REFCOUNT, 1);
    qrx_mos_wr32(m, g + IFD_VERSION, 1);
    qrx_mos_wr32(m, g + IFD_POSSIZE, QRX_OS4_IFACE_DATA + 4u * nslots);
    qrx_mos_wr32(m, g + IFD_IEXEC, qrx_mos_rd32(m, m->sysbase + QRX_OS4_EXEC_MAININTERFACE));
    for (i = 0; i < nslots; i++)
        qrx_mos_wr32(m, g + QRX_OS4_IFACE_DATA + 4u * i, QRX_OS4_MAGIC(o->nifaces, i));
    o->nifaces++;
    return g;
}

static uint32_t newlib_nslots(void)
{
    uint32_t max = 0, i;
    for (i = 0; i < QRX_OS4_NNEWLIB; i++)
        if (qrx_os4_newlib_names[i].offset > max)
            max = qrx_os4_newlib_names[i].offset;
    return (max - QRX_OS4_IFACE_DATA) / 4u + 1u;
}

/* newlib.library's function at a slot offset, from a table made at the first call (a search
 * of all 907 names in each call was a good part of a C library call's time) */
static const char *newlib_name(uint32_t off)
{
    static const char **by_slot;
    static uint32_t n;
    uint32_t i, s;
    if (!by_slot) {
        n = newlib_nslots();
        by_slot = (const char **)calloc(n, sizeof(*by_slot));
        if (!by_slot)
            return NULL;
        for (i = 0; i < QRX_OS4_NNEWLIB; i++) {
            s = (qrx_os4_newlib_names[i].offset - QRX_OS4_IFACE_DATA) / 4u;
            if (s < n && !by_slot[s])
                by_slot[s] = qrx_os4_newlib_names[i].name;
        }
    }
    s = (off - QRX_OS4_IFACE_DATA) / 4u;
    return off >= QRX_OS4_IFACE_DATA && s < n ? by_slot[s] : NULL;
}

/* A library base for libraries QRXMorphOS does not have (newlib.library, others with an SDK
 * interface): enough for GetInterface and the version checks of startup code. */
static uint32_t fake_library(qrx_mos_t *m, const char *name, uint16_t version)
{
    uint32_t b = qrx_mos_perm(m, 128, 16), n = qrx_mos_perm_str(m, name);
    qrx_mos_wr8(m, b + 8, 9);
    qrx_mos_wr32(m, b + 10, n);
    qrx_mos_wr16(m, b + 20, version);
    qrx_mos_wr16(m, b + 22, 10);        /* programs compare revisions too (Allegro: elf 53.2+) */
    qrx_mos_wr32(m, b + 24, n);
    return b;
}

static const char *lib_name_of(qrx_mos_t *m, uint32_t base, char *buf, uint32_t n)
{
    buf[0] = 0;
    if (base && qrx_mos_valid(m, base + 10, 4))
        qrx_mos_str(m, qrx_mos_rd32(m, base + 10), buf, n);
    return buf;
}

/* ------------------------------------------------------------ AmigaOS 4 libraries from files */

/* A library loaded from its ELF file (clib4.library...): its own PowerPC code, its interfaces
 * built from the vector tables its Resident names, as exec's library manager does. */
typedef struct {
    char name[64];
    uint32_t base;
    uint32_t libiface;              /* "__library" */
    struct { char name[32]; uint32_t iface; } ifaces[8];
    unsigned nifaces;
    uint32_t seglist, data_lo, data_hi, sda, elfh;   /* for elf.library's CopyDataSegment */
} os4lib_t;
#define MAX_OS4LIBS 16
static os4lib_t os4libs[MAX_OS4LIBS];
static unsigned nos4libs;

static os4lib_t *os4lib_by_base(uint32_t base)
{
    unsigned i;
    for (i = 0; base && i < nos4libs; i++)
        if (os4libs[i].base == base)
            return &os4libs[i];
    return NULL;
}

/* The whole file through QRXMorphOS' dos.library (assigns, PROGDIR: and the current directory). */
uint8_t *qrx_os4_read_all(qrx_mos_t *m, const char *path, uint32_t *len)
{
    uint32_t name = qrx_mos_alloc(m, (uint32_t)strlen(path) + 1u, MEMF_CLEAR), fh, buf, got;
    uint32_t d[8] = { 0xFFFFFFFFu, name, 1005u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
    uint8_t *out = NULL;
    size_t n = 0;
    if (!name)
        return NULL;
    qrx_mos_put(m, name, path, (uint32_t)strlen(path));
    fh = qrx_os4_mos_call(m, "dos.library", -30, d, NULL);
    qrx_mos_dealloc(m, name);
    if (!fh)
        return NULL;
    buf = qrx_mos_alloc(m, 1u << 20, 0);
    while (buf) {
        uint32_t rd[8] = { 0xFFFFFFFFu, fh, buf, 1u << 20, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
        uint8_t *no;
        got = qrx_os4_mos_call(m, "dos.library", -42, rd, NULL);
        if (got == 0 || got == 0xFFFFFFFFu)
            break;
        no = (uint8_t *)realloc(out, n + got);
        if (!no)
            break;
        out = no;
        memcpy(out + n, m->mem + buf, got);
        n += got;
    }
    if (buf)
        qrx_mos_dealloc(m, buf);
    {
        uint32_t cd[8] = { 0xFFFFFFFFu, fh, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
        qrx_os4_mos_call(m, "dos.library", -36, cd, NULL);
    }
    *len = (uint32_t)n;
    return out;
}

uint32_t qrx_os4_jump_stub(qrx_mos_t *m, uint32_t lr, uint32_t target)
{
    uint32_t stub = qrx_mos_perm(m, 32, 4);
    if (!stub)
        return 0;
    qrx_mos_wr32(m, stub, 0x3C000000u | (lr >> 16));              /* lis r0,lr@h */
    qrx_mos_wr32(m, stub + 4, 0x60000000u | (lr & 0xFFFFu));      /* ori r0,r0,lr@l */
    qrx_mos_wr32(m, stub + 8, 0x7C0803A6u);                        /* mtlr r0 */
    qrx_mos_wr32(m, stub + 12, 0x3D800000u | (target >> 16));      /* lis r12,t@h */
    qrx_mos_wr32(m, stub + 16, 0x618C0000u | (target & 0xFFFFu));  /* ori r12,r12,t@l */
    qrx_mos_wr32(m, stub + 20, 0x7D8903A6u);                       /* mtctr r12 */
    qrx_mos_wr32(m, stub + 24, 0x4E800420u);                       /* bctr */
    return stub;
}

uint32_t qrx_os4_ret0_stub(qrx_mos_t *m)
{
    static qrx_mos_t *for_m;
    static uint32_t stub;
    if (for_m != m || !stub) {
        stub = qrx_mos_perm(m, 8, 4);
        qrx_mos_wr32(m, stub, 0x38600000u);      /* li r3,0 */
        qrx_mos_wr32(m, stub + 4u, 0x4E800020u); /* blr */
        for_m = m;
    }
    return stub;
}

#define TAGV(list, t, def) qrx_os4_tag_value(m, (list), (t), (def))

/* A library base and its interfaces from CLT_ tags (a Resident's, or IExec->CreateLibrary's):
 * registered for GetInterface; CLT_InitFunc runs; the base, 0 on failure. */
static uint32_t make_os4_library(qrx_mos_t *m, uint32_t init, uint32_t res, const char *name, uint32_t seglist,
                                 uint32_t env, uint32_t data_lo, uint32_t data_hi)
{
    uint32_t dsize, base, iexec, ifl, i, r;
    os4lib_t *L;
    if (nos4libs >= MAX_OS4LIBS)
        return 0;
    dsize = TAGV(init, 0x8000000Au, 34u);
    if (dsize < 34u)
        dsize = 34u;
    /* struct ExtendedLibrary follows the base: Parent, ILibrary, IDevice, Interfaces, ExtFlags,
     * MainIFace at +32 (amisslmaster sets its copy's r2 there) */
    base = qrx_mos_alloc(m, ((dsize + 3u) & ~3u) + 64u, MEMF_CLEAR);
    if (!base)
        return 0;
    qrx_mos_wr8(m, base + 8, 9);                                  /* NT_LIBRARY */
    if (res) {
        qrx_mos_wr8(m, base + 9, qrx_mos_rd8(m, res + 13u));
        qrx_mos_wr32(m, base + 10, qrx_mos_rd32(m, res + 14u));   /* ln_Name */
        qrx_mos_wr16(m, base + 20, qrx_mos_rd8(m, res + 11u));    /* lib_Version */
        qrx_mos_wr32(m, base + 24, qrx_mos_rd32(m, res + 18u));   /* lib_IdString */
    }
    qrx_mos_wr16(m, base + 18, dsize);                            /* lib_PosSize */
    L = &os4libs[nos4libs];
    memset(L, 0, sizeof(*L));
    snprintf(L->name, sizeof(L->name), "%s", name);
    L->base = base;
    L->seglist = seglist;
    L->data_lo = data_lo;
    L->data_hi = data_hi;
    L->sda = env;
    iexec = qrx_mos_rd32(m, m->sysbase + QRX_OS4_EXEC_MAININTERFACE);
    ifl = TAGV(init, 0x80000009u, 0);                             /* CLT_Interfaces */
    for (i = 0; ifl && i < 8; i++) {
        uint32_t mit = qrx_mos_rd32(m, ifl + 4u * i), vt, n = 0, idsize, mem, ifc, k;
        if (!mit)
            break;
        vt = TAGV(mit, 0x80000001u, 0);
        while (vt && n < 32768 && qrx_mos_rd32(m, vt + 4u * n) != 0xFFFFFFFFu)   /* AmiSSL: over 4096 */
            n++;
        idsize = TAGV(mit, 0x80000004u, 0);
        mem = qrx_mos_alloc(m, idsize + QRX_OS4_IFACE_DATA + 4u * n, MEMF_CLEAR);
        if (!mem)
            break;
        ifc = mem + idsize;
        qrx_mos_wr8(m, ifc + 8, 0);
        qrx_mos_wr32(m, ifc + 10, TAGV(mit, 0x80000009u, 0));     /* ln_Name */
        qrx_mos_wr32(m, ifc + IFD_LIBBASE, base);
        qrx_mos_wr32(m, ifc + IFD_VERSION, TAGV(mit, 0x80000006u, 1));
        qrx_mos_wr32(m, ifc + IFD_FLAGS, TAGV(mit, 0x80000005u, 0));
        qrx_mos_wr32(m, ifc + IFD_POSSIZE, QRX_OS4_IFACE_DATA + 4u * n);
        qrx_mos_wr32(m, ifc + 40u, idsize);                       /* NegativeSize */
        qrx_mos_wr32(m, ifc + IFD_IEXEC, iexec);
        qrx_mos_wr32(m, ifc + 48u, env);                          /* EnvironmentVector: r2 */
        for (k = 0; k < n; k++) {
            uint32_t f = qrx_mos_rd32(m, vt + 4u * k);
            qrx_mos_wr32(m, ifc + QRX_OS4_IFACE_DATA + 4u * k, f ? f : qrx_os4_ret0_stub(m));
        }
        qrx_mos_str(m, TAGV(mit, 0x80000009u, 0), L->ifaces[L->nifaces].name, sizeof(L->ifaces[0].name));
        L->ifaces[L->nifaces].iface = ifc;
        if (!strcmp(L->ifaces[L->nifaces].name, "__library"))
            L->libiface = ifc;
        L->nifaces++;
        if (TAGV(mit, 0x80000003u, 0)) {                          /* MIT_InitFunc(self) */
            uint32_t a[1] = { ifc };
            qrx_mos_call_ppc(m, TAGV(mit, 0x80000003u, 0), a, 1);
        }
    }
    {
        uint32_t ext = base + ((dsize + 3u) & ~3u), k;
        qrx_mos_wr32(m, ext, base);
        qrx_mos_wr32(m, ext + 4u, L->libiface);
        qrx_mos_wr32(m, ext + 12u, ext + 16u);            /* an empty Interfaces list */
        qrx_mos_wr32(m, ext + 20u, ext + 12u);
        for (k = 0; k < L->nifaces; k++)
            if (!strcmp(L->ifaces[k].name, "main"))
                qrx_mos_wr32(m, ext + 32u, L->ifaces[k].iface);
    }
    nos4libs++;
    if (TAGV(init, 0x80000003u, 0)) {                             /* CLT_InitFunc(base, seglist, IExec) */
        uint32_t a[3] = { base, seglist, iexec };
        r = qrx_mos_call_ppc(m, TAGV(init, 0x80000003u, 0), a, 3);
        if (!r) {
            qrx_mos_log(m, "%s: its init function failed", name);
            nos4libs--;
            return 0;
        }
        L->base = base = r;
    }
    return base;
}

/* Loads name (as given, from PROGDIR:, then LIBS:) and opens it: the library base, 0 none. */

/* ELF images elf.library opened from memory or a file (Hollywood's plugins inside a program):
 * loaded like a library image; a handle is 'ELFM', index */
typedef struct {
    uint8_t *file;        /* a copy of the ELF file */
    uint32_t size;
    os4img_t img;
} elfmem_t;
#define MAX_ELFMEM 64
static elfmem_t elfmem[MAX_ELFMEM];

static uint32_t elf_file_size(qrx_mos_t *m, uint32_t a)
{
    /* the end of the headers and of every section in the file */
    uint32_t shoff, shnum, shent, end, i;
    if (!qrx_mos_valid(m, a, 52))
        return 0;
    shoff = qrx_mos_rd32(m, a + 32);
    shent = qrx_mos_rd16(m, a + 46);
    shnum = qrx_mos_rd16(m, a + 48);
    end = shoff + shnum * shent;
    if (!qrx_mos_valid(m, a + shoff, shnum * shent))
        return 0;
    for (i = 0; i < shnum; i++) {
        uint32_t sh = a + shoff + i * shent;
        if (qrx_mos_rd32(m, sh + 4) != 8 /* SHT_NOBITS */ &&
            qrx_mos_rd32(m, sh + 16) + qrx_mos_rd32(m, sh + 20) > end)
            end = qrx_mos_rd32(m, sh + 16) + qrx_mos_rd32(m, sh + 20);
    }
    return qrx_mos_valid(m, a, end) ? end : 0;
}

static uint32_t elf_open_mem(qrx_mos_t *m, const uint8_t *d, uint32_t size)
{
    unsigned i;
    uint32_t h;
    for (i = 0; i < MAX_ELFMEM && elfmem[i].file; i++)
        ;
    if (i == MAX_ELFMEM || !(elfmem[i].file = (uint8_t *)malloc(size)))
        return 0;
    memcpy(elfmem[i].file, d, size);
    elfmem[i].size = size;
    if (load_image(m, elfmem[i].file, size, &elfmem[i].img) != QRX_MOS_OK) {
        qrx_mos_log(m, "elf.library: OpenElf of a %u-byte image: %s", size, m->error);
        free(elfmem[i].file);
        elfmem[i].file = NULL;
        return 0;
    }
    if (!(h = qrx_mos_perm(m, 16, 4)))
        return 0;
    qrx_mos_wr32(m, h, 0x454C464Du);          /* 'ELFM' */
    qrx_mos_wr32(m, h + 4, i);
    if (m->trace)
        qrx_mos_log(m, "elf.library: image of %u bytes at 0x%08x (handle %08x)", size, elfmem[i].img.image, h);
    return h;
}

/* a symbol's loaded value by name, 0 when not there */
static int elf_symbol(elfmem_t *e, const char *name, uint32_t *value, uint8_t sym[16])
{
    const uint8_t *d = e->file;
    uint32_t shoff = be32(d + 32), shent = be16(d + 46), shnum = be16(d + 48), i, k;
    for (i = 0; i < shnum; i++) {
        const uint8_t *sh = d + shoff + i * shent, *strsh;
        uint32_t n;
        if (be32(sh + 4) != 2 && be32(sh + 4) != 11)          /* SYMTAB, DYNSYM */
            continue;
        strsh = d + shoff + be32(sh + 24) * shent;
        n = be32(sh + 20) / 16;
        for (k = 0; k < n; k++) {
            const uint8_t *sy = d + be32(sh + 16) + k * 16;
            uint32_t nm = be32(strsh + 16) + be32(sy);
            if (nm < e->size && be16(sy + 14) != 0 && !strcmp((const char *)d + nm, name)) {
                uint16_t shndx = be16(sy + 14);
                *value = be32(sy + 4) + (shndx == 0xFFF1 ? 0u : e->img.delta);
                memcpy(sym, sy, 16);
                return 1;
            }
        }
    }
    return 0;
}

static uint32_t load_os4_library(qrx_mos_t *m, qrx_os4_t *o, const char *name, uint32_t version,
                                 const char *full)
{
    /* full is the name as the program gave it: "AmiSSL/amissl_v41x.library" lives in LIBS:AmiSSL */
    static const char *const where[] = { "%s", "PROGDIR:%s", "LIBS:%s", "PROGDIR:Libs/%s", "LIBS:%s", "PROGDIR:Libs/%s" };
    char path[256];
    uint8_t *data = NULL;
    uint32_t len = 0, i, res = 0, init, base, dsize, ifl, iexec, r;
    os4img_t img;
    os4lib_t *L;
    for (i = 0; i < nos4libs; i++)
        if (!strcmp(os4libs[i].name, name)) {
            /* opened again (by another process): its Open runs for that opener too, as exec's
             * OpenLibrary does; clib4 makes each opener's C context (its heap...) there */
            L = &os4libs[i];
            if (L->libiface && qrx_mos_rd32(m, L->libiface + QRX_OS4_IFACE_DATA + 16u) != qrx_os4_ret0_stub(m)) {
                uint32_t a[2] = { L->libiface, version };
                r = qrx_mos_call_ppc(m, qrx_mos_rd32(m, L->libiface + QRX_OS4_IFACE_DATA + 16u), a, 2);
                if (!r) {
                    qrx_mos_log(m, "%s: Open(%u) failed", name, version);
                    return 0;
                }
                return r;        /* what Open gives: AmiSSL gives each opener a copy of its own */
            }
            return L->base;
        }
    if (nos4libs >= MAX_OS4LIBS)
        return 0;
    for (i = 0; !data && i < sizeof(where) / sizeof(where[0]); i++) {
        if (i == 0 && !strchr(full, ':') && !strchr(full, '/'))
            continue;
        if (i >= 4 && (strchr(full, ':') || !strchr(full, '/')))
            continue;
        snprintf(path, sizeof(path), where[i], i == 0 || i >= 4 ? full : name);
        data = qrx_os4_read_all(m, path, &len);
    }
    if (!data)
        return 0;
    if (!qrx_os4_is_os4(data, len) || load_image(m, data, len, &img) != QRX_MOS_OK) {
        qrx_mos_log(m, "%s: not an AmigaOS 4 library QRXOS4 can load (%s)", path, m->error);
        free(data);
        return 0;
    }
    free(data);
    /* the Resident: RTC_MATCHWORD and rt_MatchTag pointing to itself */
    for (i = 0; i + 26u <= img.image_size; i += 2u) {
        uint32_t a = img.image + i;
        if (qrx_mos_rd16(m, a) == 0x4AFCu && qrx_mos_rd32(m, a + 2u) == a) {
            res = a;
            break;
        }
    }
    init = res ? qrx_mos_rd32(m, res + 22u) : 0;
    if (!res || !(qrx_mos_rd8(m, res + 10u) & 0x80u) || !init) {
        qrx_mos_log(m, "%s: no AmigaOS 4 Resident (RTF_AUTOINIT with CLT tags)", path);
        return 0;
    }
    /* a seglist of its own: libraries like amisslmaster take a 0 one for a CreateLibrary copy
     * and then skip their setup (IExec...) */
    {
        uint32_t seg = qrx_mos_alloc(m, 16, MEMF_CLEAR);
        base = make_os4_library(m, init, res, name, seg ? (seg + 4u) >> 2 : 0,
                                img.data_lo ? img.data_lo : img.sda, img.data_lo, img.data_hi);
    }
    if (!base)
        return 0;
    L = &os4libs[nos4libs - 1];
    if (L->libiface && qrx_mos_rd32(m, L->libiface + QRX_OS4_IFACE_DATA + 16u) != qrx_os4_ret0_stub(m)) {
        uint32_t a[2] = { L->libiface, version };                 /* __library->Open(version) */
        r = qrx_mos_call_ppc(m, qrx_mos_rd32(m, L->libiface + QRX_OS4_IFACE_DATA + 16u), a, 2);
        if (!r) {
            qrx_mos_log(m, "%s: Open(%u) failed (Open at 0x%08x, image 0x%08x)", path, version,
                        qrx_mos_rd32(m, L->libiface + QRX_OS4_IFACE_DATA + 16u), img.image);
            return 0;
        }
        base = r;
    }
    if (strstr(name, "clib4.library")) {
        for (i = 0; i < L->nifaces; i++)
            if (!strcmp(L->ifaces[i].name, "main"))
                math_patch(m, o, L->ifaces[i].iface);
    }
    if (m->trace)
        qrx_mos_log(m, "loaded %s (%u interfaces) -> base %08x, image %08x-%08x", path, L->nifaces, base, img.image, img.image + img.image_size);
    return base;
}


/* clib4's math functions run as PowerPC code; the G4 has no fsqrt, so clib4 takes square roots
 * bit by bit, and pixman (WebKit's software compositing) takes one per pixel of a gradient. The
 * interface entries of the functions below go to native ones instead: each is first checked
 * against clib4's own on a few values and only replaced when they agree (to the bit for the
 * exact ones, within 2 units in the last place for the others). Arguments outside the plain
 * domain (NaN, infinities, results that set errno) still go to clib4's code. */
enum { MD1 = 1, MD2, MF1, MF2 };
static const struct { const char *name; uint16_t off; uint8_t kind, exact; } mathfns[] = {
    { "sqrt", 868, MD1, 1 }, { "sqrtf", 1032, MF1, 1 }, { "floor", 816, MD1, 1 }, { "ceil", 772, MD1, 1 },
    { "floorf", 992, MF1, 1 }, { "ceilf", 972, MF1, 1 }, { "fmod", 820, MD2, 1 },
    { "pow", 844, MD2, 0 }, { "powf", 1020, MF2, 0 }, { "cbrt", 1196, MD1, 0 }, { "cbrtf", 1056, MF1, 0 },
    { "sin", 860, MD1, 0 }, { "cos", 776, MD1, 0 }, { "tan", 872, MD1, 0 }, { "atan", 764, MD1, 0 },
    { "atan2", 768, MD2, 0 }, { "exp", 808, MD1, 0 }, { "log", 832, MD1, 0 }, { "log10", 836, MD1, 0 },
    { "sinf", 1024, MF1, 0 }, { "cosf", 976, MF1, 0 }, { "tanf", 1036, MF1, 0 }, { "atanf", 964, MF1, 0 },
    { "atan2f", 968, MF2, 0 }, { "expf", 984, MF1, 0 }, { "logf", 1008, MF1, 0 }, { "hypot", 1232, MD2, 0 },
    { "hypotf", 1092, MF2, 0 }, { "acos", 756, MD1, 0 }, { "asin", 760, MD1, 0 },
};
#define NMATH (sizeof(mathfns) / sizeof(mathfns[0]))
static uint32_t math_orig[NMATH], math_iface;

static double math_native(unsigned i, double x, double y)
{
    const char *n = mathfns[i].name;
    if (mathfns[i].kind == MF1 || mathfns[i].kind == MF2) {
        float fx = (float)x, fy = (float)y, r;
        if (!strcmp(n, "sqrtf")) r = sqrtf(fx);
        else if (!strcmp(n, "floorf")) r = floorf(fx);
        else if (!strcmp(n, "ceilf")) r = ceilf(fx);
        else if (!strcmp(n, "powf")) r = powf(fx, fy);
        else if (!strcmp(n, "cbrtf")) r = cbrtf(fx);
        else if (!strcmp(n, "sinf")) r = sinf(fx);
        else if (!strcmp(n, "cosf")) r = cosf(fx);
        else if (!strcmp(n, "tanf")) r = tanf(fx);
        else if (!strcmp(n, "atanf")) r = atanf(fx);
        else if (!strcmp(n, "atan2f")) r = atan2f(fx, fy);
        else if (!strcmp(n, "expf")) r = expf(fx);
        else if (!strcmp(n, "logf")) r = logf(fx);
        else r = hypotf(fx, fy);
        return (double)r;
    }
    if (!strcmp(n, "sqrt")) return sqrt(x);
    if (!strcmp(n, "floor")) return floor(x);
    if (!strcmp(n, "ceil")) return ceil(x);
    if (!strcmp(n, "fmod")) return fmod(x, y);
    if (!strcmp(n, "pow")) return pow(x, y);
    if (!strcmp(n, "cbrt")) return cbrt(x);
    if (!strcmp(n, "sin")) return sin(x);
    if (!strcmp(n, "cos")) return cos(x);
    if (!strcmp(n, "tan")) return tan(x);
    if (!strcmp(n, "atan")) return atan(x);
    if (!strcmp(n, "atan2")) return atan2(x, y);
    if (!strcmp(n, "exp")) return exp(x);
    if (!strcmp(n, "log")) return log(x);
    if (!strcmp(n, "log10")) return log10(x);
    if (!strcmp(n, "hypot")) return hypot(x, y);
    if (!strcmp(n, "acos")) return acos(x);
    return asin(x);
}

static uint64_t dbits(double d) { uint64_t b; memcpy(&b, &d, 8); return b; }
static double bitsd(uint64_t b) { double d; memcpy(&d, &b, 8); return d; }

/* clib4's own function i on (x, y) */
static double math_ppc(qrx_mos_t *m, unsigned i, double x, double y)
{
    /* qrx_mos_call_ppc gives back the caller's registers, f1 included: a stub calls the
     * function (r4) and stores its f1 at r5 */
    static const uint32_t code[] = {
        0x9421FFE0u, 0x7C0802A6u, 0x90010024u, 0x90A10010u,   /* stwu r1,-32(r1); mflr r0; stw r0,36(r1); stw r5,16(r1) */
        0x7C8903A6u, 0x4E800421u, 0x80A10010u, 0xD8250000u,   /* mtctr r4; bctrl; lwz r5,16(r1); stfd f1,0(r5) */
        0x80010024u, 0x7C0803A6u, 0x38210020u, 0x4E800020u    /* lwz r0,36(r1); mtlr r0; addi r1,r1,32; blr */
    };
    static uint32_t stub, out;
    uint32_t a[3], k;
    uint64_t f1 = m->ppc.cpu.fpr[1], f2 = m->ppc.cpu.fpr[2], r;
    if (!stub) {
        stub = qrx_mos_perm(m, sizeof(code), 4);
        out = qrx_mos_perm(m, 8, 8);
        if (!stub || !out)
            return math_native(i, x, y);
        for (k = 0; k < sizeof(code) / sizeof(code[0]); k++)
            qrx_mos_wr32(m, stub + 4u * k, code[k]);
    }
    a[0] = math_iface;
    a[1] = math_orig[i];
    a[2] = out;
    m->ppc.cpu.fpr[1] = dbits(x);
    m->ppc.cpu.fpr[2] = dbits(y);
    qrx_mos_call_ppc(m, stub, a, 3);
    r = (uint64_t)qrx_mos_rd32(m, out) << 32 | qrx_mos_rd32(m, out + 4);
    m->ppc.cpu.fpr[1] = f1;
    m->ppc.cpu.fpr[2] = f2;
    return bitsd(r);
}

static void math_patch(qrx_mos_t *m, qrx_os4_t *o, uint32_t iface)
{
    static const double tx[4] = { 0.5, 2.0, 3.7, 0.123 }, ty[4] = { 2.0, 0.5, 1.7, 3.0 };
    uint32_t magic = make_iface(m, o, QRX_OS4_DEF_MATH, 0, (uint16_t)NMATH, "clib4.math");
    unsigned i, k, done = 0;
    if (!magic || getenv("QRX_OS4_NO_NATIVE_MATH"))
        return;
    math_iface = iface;
    for (i = 0; i < NMATH; i++) {
        int ok = 1;
        math_orig[i] = qrx_mos_rd32(m, iface + mathfns[i].off);
        if (!math_orig[i] || math_orig[i] >= 0xF0000000u)
            continue;
        for (k = 0; k < 4 && ok; k++) {
            double x = tx[k], y = ty[k], a, b;
            int64_t d;
            if (mathfns[i].kind == MF1 || mathfns[i].kind == MF2) {
                x = (float)x;
                y = (float)y;
            }
            a = math_ppc(m, i, x, y);
            b = math_native(i, x, y);
            d = (int64_t)(dbits(a) - dbits(b));
            if (mathfns[i].kind == MF1 || mathfns[i].kind == MF2)
                d >>= 29;                     /* float ulps */
            if (mathfns[i].exact ? d != 0 : (d > 2 || d < -2))
                ok = 0;
        }
        if (!ok) {
            qrx_mos_log(m, "clib4 %s at +%u: differs from the native one, stays clib4's", mathfns[i].name,
                        mathfns[i].off);
            continue;
        }
        qrx_mos_wr32(m, iface + mathfns[i].off, qrx_mos_rd32(m, magic + QRX_OS4_IFACE_DATA + 4u * i));
        done++;
    }
    if (m->trace)
        qrx_mos_log(m, "clib4: %u math functions native", done);
}

static uint32_t math_call(qrx_mos_t *m, uint32_t slot)
{
    double x = bitsd(m->ppc.cpu.fpr[1]), y = bitsd(m->ppc.cpu.fpr[2]), r;
    if (slot >= NMATH)
        return m->ppc.cpu.gpr[3];
    r = math_native(slot, x, y);
    if (!isfinite(x) || !isfinite(y) || !isfinite(r) ||
        ((!strcmp(mathfns[slot].name, "log") || !strcmp(mathfns[slot].name, "log10") ||
          !strcmp(mathfns[slot].name, "logf")) && x <= 0.0))
        r = math_ppc(m, slot, x, y);              /* errno and the special cases: clib4's */
    m->ppc.cpu.fpr[1] = dbits(r);
    return m->ppc.cpu.gpr[3];
}

/* What AmigaOS 4's CreateNewProc sets in a new struct Process besides QRXMorphOS': its own
 * process ID (pr_ProcessID 248, pr_ParentID 244), the parent's pr_UID (320: clib4 keeps its
 * C context there, its pthreads share it) and NP_EntryCode/NP_EntryData (296/300). */
static void os4_newproc(qrx_mos_t *m, uint32_t p, uint32_t tags)
{
    static uint32_t next_pid = 2;
    uint32_t parent = m->process;
    if (!qrx_mos_rd32(m, parent + 248))
        qrx_mos_wr32(m, parent + 248, 1);
    qrx_mos_wr32(m, p + 244, qrx_mos_rd32(m, parent + 248));
    qrx_mos_wr32(m, p + 248, next_pid++);
    qrx_mos_wr32(m, p + 320, qrx_mos_rd32(m, parent + 320));
    qrx_mos_wr32(m, p + 296, qrx_os4_tag_value(m, tags, 0x80000408u, 0));
    qrx_mos_wr32(m, p + 300, qrx_os4_tag_value(m, tags, 0x80000409u, 0));
    {
        /* NP_NotifyOnDeathSigTask (NULL: the parent), NP_NotifyOnDeathSignalBit (SIGB_CHILD 13) */
        uint32_t st = qrx_os4_tag_value(m, tags, 0x80000405u, 0xDEADBEEFu);
        int i = qrx_mos_task_index(m, p);
        if (st != 0xDEADBEEFu && i >= 0) {
            m->tasks[i].death_task = st ? st : parent;
            m->tasks[i].death_sigs = 1u << (qrx_os4_tag_value(m, tags, 0x80000406u, 13) & 31u);
        }
    }
}

/* LoadSeg of an AmigaOS 4 program: the image loaded and relocated, a one-segment seglist
 * { size, next = 0, 'QOS4', entry } whose BPTR the program gets; RunCommand and CreateNewProc
 * find the entry there. */
#define SEG_MAGIC 0x514F5334u            /* 'QOS4' */
#define MAX_SEGS 16
static struct { uint32_t seg, entry, sda, ctors, dtors; } segs[MAX_SEGS];
static unsigned nsegs;

static uint32_t os4_loadseg(qrx_mos_t *m, qrx_os4_t *o, const char *path)
{
    uint32_t len = 0, seg;
    uint8_t *data = qrx_os4_read_all(m, path, &len);
    os4img_t img;
    (void)o;
    if (!data) {
        qrx_mos_log(m, "LoadSeg(\"%s\"): no such file", path);
        return 0;
    }
    if (!qrx_os4_is_os4(data, len) || nsegs >= MAX_SEGS || load_image(m, data, len, &img) != QRX_MOS_OK) {
        qrx_mos_log(m, "LoadSeg(\"%s\"): not an AmigaOS 4 program QRXOS4 can load (%s)", path, m->error);
        free(data);
        return 0;
    }
    free(data);
    seg = qrx_mos_alloc(m, 16, MEMF_CLEAR);
    if (!seg)
        return 0;
    qrx_mos_wr32(m, seg, 16);
    qrx_mos_wr32(m, seg + 8, SEG_MAGIC);
    qrx_mos_wr32(m, seg + 12, img.entry);
    segs[nsegs].seg = (seg + 4u) >> 2;
    segs[nsegs].entry = img.entry;
    segs[nsegs].sda = img.sda;
    segs[nsegs].ctors = img.ctors;
    segs[nsegs].dtors = img.dtors;
    nsegs++;
    qrx_mos_log(m, "LoadSeg(\"%s\"): %u bytes at 0x%08x, entry 0x%08x", path, img.image_size, img.image, img.entry);
    {
        extern int qrx_os4_trace_after_loadseg;
        if (qrx_os4_trace_after_loadseg)
            m->trace = 1;
    }
    return (seg + 4u) >> 2;
}

/* The entry of a seglist LoadSeg made, 0 if it is not one. */
uint32_t qrx_os4_seg_entry(qrx_mos_t *m, uint32_t bptr, uint32_t *sda)
{
    unsigned i;
    (void)m;
    for (i = 0; bptr && i < nsegs; i++)
        if (segs[i].seg == bptr) {
            if (sda)
                *sda = segs[i].sda;
            return segs[i].entry;
        }
    return 0;
}

static uint32_t lib_by_name(qrx_mos_t *m, qrx_os4_t *o, const char *name, uint32_t version)
{
    uint32_t b;
    char want[96];
    const char *p = strrchr(name, '/'), *q = strrchr(name, ':');
    if (q && (!p || q > p))
        p = q;
    snprintf(want, sizeof(want), "%s", p ? p + 1 : name);
    if (!strcmp(want, "muimaster.library")) {
        static uint32_t mui;
        if (!mui)
            mui = fake_library(m, "muimaster.library", 21);
        return mui;
    }
    if (!strcmp(want, "mesa.library") && m->trace == 0 && qrx_mos_env_on("QRX_OS4_MESADEBUG"))
        qrx_mos_log(m, "mesa.library: the board's GL door is %s", qrx_os4_mesa_available() ? "there" : "not there");
    if (!strcmp(want, "mesa.library") && qrx_os4_mesa_available()) {
        /* QRX OS One 64 with the board's GL door: QRXOS4's own mesa.library (the real one needs a
         * Radeon with Warp3D Nova); version 1.2 as the programs ask */
        static uint32_t mesa;
        if (!mesa) {
            mesa = fake_library(m, "mesa.library", 1);
            qrx_mos_wr16(m, mesa + 22, 2);
        }
        return mesa;
    }
    if (!strcmp(want, "minigl.library")) {
        /* MiniGL (OpenGL 1.x on Warp3D) is not there; programs that link it with libauto (SDL's
         * OpenGL renderer: Freeciv) abort when it does not open, though they draw without it.
         * It opens and every call answers 0, so mglCreateContext fails and SDL draws otherwise */
        static uint32_t mgl;
        if (!mgl) {
            mgl = fake_library(m, "minigl.library", 2);
            qrx_mos_log(m, "minigl.library: not there, a library whose calls answer 0");
        }
        return mgl;
    }
    if (!strcmp(want, "pthreads.library")) {
        static uint32_t pt;
        if (!pt)
            pt = fake_library(m, "pthreads.library", 53);
        return pt;
    }
    if (!strcmp(want, "newlib.library")) {
        if (!o->newlib_base)
            o->newlib_base = fake_library(m, "newlib.library", 53);
        return o->newlib_base;
    }
    {
        /* a MUI custom class (iGame opens mui/TextEditor.mcc and mui/NListview.mcc before it
         * makes objects of them): MUI is the host's Zune here, which makes the objects by class
         * name. The class is there when Zune has it (SYS:Classes/Zune); then a base opens. */
        size_t wl = strlen(want);
        char zp[160], hp[512];
        struct stat st;
        if (wl > 4 && (!strcasecmp(want + wl - 4, ".mcc") || !strcasecmp(want + wl - 4, ".mcp"))) {
            static struct { char name[48]; uint32_t base; } mccs[24];
            uint32_t i;
            for (i = 0; i < 24 && mccs[i].name[0]; i++)
                if (!strcasecmp(mccs[i].name, want))
                    return mccs[i].base;
            snprintf(zp, sizeof(zp), "SYS:Classes/Zune/%s", want);
            if (!qrx_mos_host_path(m, zp, hp, sizeof(hp)) || stat(hp, &st) != 0)
                snprintf(hp, sizeof(hp), "%s/Classes/Zune/%s", m->root, want);   /* a host run */
            if (i < 24 && stat(hp, &st) == 0) {
                snprintf(mccs[i].name, sizeof(mccs[i].name), "%s", want);
                mccs[i].base = fake_library(m, mccs[i].name, 50);
                return mccs[i].base;
            }
        }
    }
    /* AmigaOS 4 programs ask for V50-V54; QRXMorphOS' libraries say 50 or 51: any version */
    b = qrx_mos_find_lib(m, want, version);
    if (!b)
        b = qrx_mos_find_lib(m, want, 0);
    if (b)
        return b;
    /* an AmigaOS 4 library of its own file (the program's drawer, LIBS:) */
    if ((b = load_os4_library(m, o, want, version, name)) != 0)
        return b;
    if (find_def(want, "main") >= 0 || find_openname(want) || qrx_os4_reaction_known(want)) {
        /* AmigaOS 4 libraries QRXMorphOS lacks: a base, so that their calls are logged */
        uint32_t i;
        static struct { char name[64]; uint32_t base; } known[32];
        for (i = 0; i < 32 && known[i].name[0]; i++)
            if (!strcmp(known[i].name, want))
                return known[i].base;
        if (i < 32) {
            snprintf(known[i].name, sizeof(known[i].name), "%s", want);
            known[i].base = fake_library(m, want, 54);
            qrx_mos_log(m, "%s: no implementation yet, its calls are logged", want);
            return known[i].base;
        }
    }
    return 0;
}

static uint32_t get_interface(qrx_mos_t *m, qrx_os4_t *o, uint32_t base, const char *iname)
{
    char lname[96];
    int def;
    if (!base)
        return 0;
    {
        os4lib_t *L = os4lib_by_base(base);
        unsigned k;
        if (L) {
            for (k = 0; k < L->nifaces; k++)
                if (!strcmp(L->ifaces[k].name, iname)) {
                    uint32_t ifc = L->ifaces[k].iface;
                    qrx_mos_wr32(m, ifc + IFD_REFCOUNT, qrx_mos_rd32(m, ifc + IFD_REFCOUNT) + 1u);
                    return ifc;
                }
            return 0;
        }
    }
    if (base == o->newlib_base && o->newlib_base) {
        if (strcmp(iname, "main"))
            return 0;
    {
        uint32_t g = make_iface(m, o, -1, base, (uint16_t)newlib_nslots(), "newlib.main"), i, k;
        /* the simple functions the door's host answers itself (qrx_mos_fast.h): the interface's call
         * window and their slots; QRX_OS4_NOFASTNL leaves them all to the guest */
        if (g && !getenv("QRX_OS4_NOFASTNL")) {
            static const char *const fastnl[QRX_MOS_FAST_NL] = QRX_MOS_FAST_NL_NAMES;
            m->fast_nl_pc = QRX_OS4_MAGIC(o->nifaces - 1u, 0) & 0xFFFF0000u;
            for (k = 0; k < QRX_MOS_FAST_NL; k++) {
                m->fast_nl_slot[k] = 0xFFFFu;
                for (i = 0; i < QRX_OS4_NNEWLIB; i++)
                    if (!strcmp(qrx_os4_newlib_names[i].name, fastnl[k]))
                        m->fast_nl_slot[k] = (uint16_t)((qrx_os4_newlib_names[i].offset - QRX_OS4_IFACE_DATA) / 4u);
            }
        }
        /* fgetc/getc/feof: a PowerPC fast path reading the FILE's buffer (newlib's _p at 0, _r at 4,
         * filled by the call itself, qrx_os4_newlib.c); only an empty buffer leaves the
         * program (in QRX OS One 64 every call leaves the PowerPC door: programs reading a
         * file byte by byte, BoingDemo its 3.4 MB module, took minutes) */
        for (i = 0; g && i < QRX_OS4_NNEWLIB; i++) {
            const char *n = qrx_os4_newlib_names[i].name;
            uint32_t slot_addr = g + qrx_os4_newlib_names[i].offset, hle, stub;
            static const uint32_t code[11] = {
                0x80830004u, 0x2C040000u, 0x40810024u, 0x3884FFFFu, 0x90830004u, 0x80A30000u,
                0x88C50000u, 0x38A50001u, 0x90A30000u, 0x7CC33378u, 0x4E800020u };
            /* feof: bytes in the buffer, so not at the end: li r3,0; blr */
            static const uint32_t eof[11] = {
                0x80830004u, 0x2C040000u, 0x40810024u, 0x38600000u, 0x4E800020u, 0x60000000u,
                0x60000000u, 0x60000000u, 0x60000000u, 0x60000000u, 0x60000000u };
            int is_eof = !strcmp(n, "feof");
            if (strcmp(n, "fgetc") && strcmp(n, "getc") && !is_eof)
                continue;
            if (qrx_mos_rd32(m, slot_addr) < 0xF0000000u)   /* (already one) */
                continue;
            hle = qrx_mos_rd32(m, slot_addr);
            stub = qrx_mos_perm(m, 16 * 4, 16);
            if (!stub)
                continue;
            for (k = 0; k < 11; k++)
                qrx_mos_wr32(m, stub + 4 * k, is_eof ? eof[k] : code[k]);
            qrx_mos_wr32(m, stub + 44, 0x3D800000u | (hle >> 16));          /* lis r12,hle@h */
            qrx_mos_wr32(m, stub + 48, 0x618C0000u | (hle & 0xFFFFu));      /* ori r12,r12,hle@l */
            qrx_mos_wr32(m, stub + 52, 0x7D8903A6u);                         /* mtctr r12 */
            qrx_mos_wr32(m, stub + 56, 0x4E800420u);                         /* bctr */
            qrx_mos_wr32(m, slot_addr, stub);
        }
        return g;
    }
    }
    lib_name_of(m, base, lname, sizeof(lname));
    if (!strcmp(lname, "pthreads.library")) {
        if (!strcmp(iname, "main"))
            return make_iface(m, o, QRX_OS4_DEF_PTHREADS, base, (uint16_t)qrx_os4_pthreads_slots(), "pthreads.main");
        if (!strcmp(iname, "ptsched"))
            return make_iface(m, o, QRX_OS4_DEF_PTSCHED, base, 16, "pthreads.ptsched");
        return 0;
    }
    if (!strcmp(lname, "ahi.device"))
        return strcmp(iname, "main") ? 0 : make_iface(m, o, QRX_OS4_DEF_AHI, base, 40, "ahi.main");
    if (!strcmp(lname, "minigl.library"))
        return strcmp(iname, "main") ? 0 : make_iface(m, o, QRX_OS4_DEF_MINIGL, base, 600, "minigl.main");
    if (!strcmp(lname, "muimaster.library"))
        return strcmp(iname, "main") ? 0 : make_iface(m, o, QRX_OS4_DEF_MUI, base, 64, "muimaster.main");
    if (!strcmp(lname, "mesa.library") && qrx_os4_mesa_nslots()) {
        uint32_t g;
        if (strcmp(iname, "main"))
            return 0;
        g = make_iface(m, o, QRX_OS4_DEF_MESA, base, (uint16_t)qrx_os4_mesa_nslots(), "mesa.main");
        if (g)      /* the GL calls the door's host puts into the stream itself (the last interface) */
            qrx_os4_mesa_fast_setup(m, QRX_OS4_MAGIC(o->nifaces - 1u, 0) & 0xFFFF0000u);
        return g;
    }
    def = find_def(lname, iname);
    if (def < 0 && !strcmp(iname, "main") && qrx_os4_reaction_known(lname))
        def = find_def("gadgets/slider.gadget", "main");     /* (gradientslider: a ..._GetClass at 4) */
    if (def < 0) {
        /* once per name: LuaJIT asks for exec's "mmu" at each trace it compiles */
        static char said[16][64];
        char key[64];
        unsigned k;
        snprintf(key, sizeof(key), "%s/%s", lname, iname);
        for (k = 0; k < 16 && said[k][0] && strcmp(said[k], key); k++)
            ;
        if (k == 16 || !said[k][0]) {
            if (k < 16)
                snprintf(said[k], sizeof(said[k]), "%s", key);
            qrx_mos_log(m, "GetInterface(%s, \"%s\"): unknown interface", lname, iname);
        }
        return 0;
    }
    {
        char *full = (char *)malloc(strlen(lname) + strlen(iname) + 2);
        uint32_t g;
        sprintf(full, "%s.%s", qrx_os4_ifacedefs[def].lib, iname);
        g = make_iface(m, o, def, base, qrx_os4_ifacedefs[def].nmethods, full);
        if (g && !strcmp(full, "utility.main") && !getenv("QRX_OS4_NOFASTEXEC")) {
            /* MoveMem and SetMem: the door's host (qrx_mos_fast.h); the utility interface made last */
            static const char *const fastut[QRX_MOS_FAST_UT] = QRX_MOS_FAST_UT_NAMES;
            unsigned k, i, n;
            for (n = 0; n < o->nifaces && o->ifaces[n].guest != g; n++)
                ;
            m->fast_ut_pc = n < o->nifaces ? QRX_OS4_MAGIC(n, 0) & 0xFFFF0000u : 0;
            for (k = 0; k < QRX_MOS_FAST_UT; k++) {
                m->fast_ut_slot[k] = 0xFFFFu;
                for (i = 0; i < qrx_os4_ifacedefs[def].nmethods; i++)
                    if (!strcmp(qrx_os4_ifacedefs[def].m[i].name, fastut[k]))
                        m->fast_ut_slot[k] = (uint16_t)i;
            }
        }
        return g;
    }
}

uint32_t qrx_os4_open(qrx_mos_t *m, qrx_os4_t *o, const char *lib, const char *iface, uint32_t *base)
{
    uint32_t b = lib_by_name(m, o, lib, 0);
    if (base)
        *base = b;
    return b ? get_interface(m, o, b, iface) : 0;
}

static void setup_interfaces(qrx_mos_t *m, qrx_os4_t *o)
{
    int def = find_def("exec.library", "main");
    uint32_t iexec;
    /* IExecPrivate of the interfaces made below points to IExec: write a 0 first, then IExec */
    qrx_mos_wr32(m, m->sysbase + QRX_OS4_EXEC_MAININTERFACE, 0);
    iexec = make_iface(m, o, def, m->sysbase, qrx_os4_ifacedefs[def].nmethods, "exec.main");
    if (iexec && !getenv("QRX_OS4_NOFASTEXEC")) {
        /* FindTask(NULL) and the uncontended semaphores: the door's host (qrx_mos_fast.h) */
        static const char *const fastex[QRX_MOS_FAST_EX] = QRX_MOS_FAST_EX_NAMES;
        unsigned k, i;
        m->fast_ex_pc = QRX_OS4_MAGIC(o->nifaces - 1u, 0) & 0xFFFF0000u;
        for (k = 0; k < QRX_MOS_FAST_EX; k++) {
            m->fast_ex_slot[k] = 0xFFFFu;
            for (i = 0; i < qrx_os4_ifacedefs[def].nmethods; i++)
                if (!strcmp(qrx_os4_ifacedefs[def].m[i].name, fastex[k]))
                    m->fast_ex_slot[k] = (uint16_t)i;
        }
    }
    qrx_mos_wr32(m, m->sysbase + QRX_OS4_EXEC_MAININTERFACE, iexec);
    qrx_mos_wr32(m, iexec + IFD_IEXEC, iexec);
    {
        /* ExecBase's private interface (Private07). The startup code of 2007's newlib reads
         * its library (+16), subtracts ExecBase from that library's +36 to index its start
         * tags, and calls the method at +128 with a hook and those tags: that starts the
         * program (exec_private_start). The library's +36 is ExecBase, so the index is 0. */
        uint32_t lib = qrx_mos_perm(m, 64, 16);
        qrx_mos_wr32(m, lib + 36u, m->sysbase);
        qrx_mos_wr32(m, m->sysbase + EXECBASE_PRIVATE07,
                     make_iface(m, o, QRX_OS4_DEF_EXECPRIVATE, lib, 64, "exec.private"));
    }
    {
        uint32_t am = make_iface(m, o, QRX_OS4_DEF_AFTERMAIN, 0, 1, "newlib.aftermain");
        o->after_main = am ? qrx_mos_rd32(m, am + QRX_OS4_IFACE_DATA) : 0;
    }
    {
        uint32_t b = make_iface(m, o, QRX_OS4_DEF_BOOPSI, 0, 8, "boopsi.classes");
        qrx_os4_boopsi_init(m, o, b ? qrx_mos_rd32(m, b + QRX_OS4_IFACE_DATA) : 0);
    }
    {
        /* AmigaOS 4.1's versions (53-54) in the library bases: programs check them themselves
         * (7-Zip, AmiCommander end quietly with 20 below) */
        uint32_t i;
        for (i = 0; i < m->nlibs; i++)
            if (qrx_mos_rd16(m, m->libs[i].base + 20) < 54)
                qrx_mos_wr16(m, m->libs[i].base + 20, 54);
        /* dos.library 54.120: PuTTY 1.0 asks for it ("the child-exit wait fix": the death signal of
         * NP_NotifyOnDeathSigTask comes after the child's last instruction, as os4_newproc's does) */
        for (i = 0; i < m->nlibs; i++)
            if (m->libs[i].def && !strcmp(m->libs[i].def->name, "dos.library") &&
                qrx_mos_rd16(m, m->libs[i].base + 22) < 120)
                qrx_mos_wr16(m, m->libs[i].base + 22, 120);
        /* graphics.library 54.100: WritePixelArray, ReadPixelArray, CompositeTagList, LockBitMapTagList
         * of the graphics interface (qrx_os4_gfx.c); V-MPlayer's video outputs ask for it */
        for (i = 0; i < m->nlibs; i++)
            if (m->libs[i].def && !strcmp(m->libs[i].def->name, "graphics.library") &&
                qrx_mos_rd16(m, m->libs[i].base + 22) < 100)
                qrx_mos_wr16(m, m->libs[i].base + 22, 100);
    }
    qrx_os4_newlib_init(m, o);
}

/* -------------------------------------------------------------- dispatch */

/* SysV argument n (0 = r3): r3..r10, then the parameter save area of the caller's frame. */
uint32_t qrx_os4_arg(qrx_mos_t *m, unsigned n)
{
    if (n < 8)
        return m->ppc.cpu.gpr[3 + n];
    return qrx_mos_rd32(m, m->ppc.cpu.gpr[1] + 8u + 4u * (n - 8u));
}

/* A tag list from the variable arguments starting at argument n: copied into guest memory
 * (freed by the caller with qrx_mos_dealloc). TAG_DONE ends it, TAG_MORE's pointer too. */
uint32_t qrx_os4_varargs(qrx_mos_t *m)
{
    return m->ppc.cpu.gpr[1] + 8u;
}

uint32_t qrx_os4_tags(qrx_mos_t *m, unsigned n)
{
    /* AmigaOS 4's interfaces are compiled with linearvarargs: the variable arguments are in
     * the caller's parameter area (8(r1) on), whatever the fixed ones left of r3-r10 */
    uint32_t src = qrx_os4_varargs(m), cnt = 0, list;
    (void)n;
    while (cnt < 256) {
        uint32_t tag = qrx_mos_rd32(m, src + cnt * 8u);
        cnt++;
        if (tag == 0 || tag == 2 /* TAG_MORE */)
            break;
    }
    list = qrx_mos_alloc(m, cnt * 8u + 8u, MEMF_CLEAR);
    if (list)
        qrx_mos_put(m, list, m->mem + src, cnt * 8u);
    return list;
}

uint32_t qrx_os4_tag_value(qrx_mos_t *m, uint32_t list, uint32_t tag, uint32_t def)
{
    uint32_t i;
    for (i = 0; list && i < 256; i++) {
        uint32_t t = qrx_mos_rd32(m, list + i * 8u);
        if (t == 0)
            break;
        if (t == 2) {                           /* TAG_MORE */
            list = qrx_mos_rd32(m, list + i * 8u + 4u);
            i = (uint32_t)-1;
            continue;
        }
        if (t == tag)
            return qrx_mos_rd32(m, list + i * 8u + 4u);
    }
    return def;
}

/* Code memory near the program's own. A JIT on the PowerPC branches between its machine code and
 * its VM with 26-bit relative branches: LuaJIT (Pragtical) wants its code within about 14 MB of
 * lj_vm_exit_handler and probes, through clib4's mmap, for such memory: AllocVecTags, a look at the
 * address, FreeVec, again. The heap has long moved on by then. A pool of 8 MB right behind the
 * program's image serves a block of the same size asked for again right after it was freed. */
#define NEAR_SIZE (8u << 20)
#define NEAR_PAGE 4096u
static uint32_t near_pool;
static uint8_t near_used[NEAR_SIZE / NEAR_PAGE];
static uint32_t near_len[NEAR_SIZE / NEAR_PAGE];     /* pages of the block that starts here */
static uint32_t near_last_size, near_last_addr;
static int near_last_freed;

static void near_reserve(qrx_mos_t *m, uint32_t image_size)
{
    uint32_t raw;
    if (near_pool || image_size < (1u << 20) || getenv("QRX_OS4_NONEAR"))
        return;
    raw = qrx_mos_alloc(m, NEAR_SIZE + NEAR_PAGE, 0);
    if (raw)
        near_pool = (raw + NEAR_PAGE - 1u) & ~(NEAR_PAGE - 1u);
}
static uint32_t near_alloc(uint32_t size)
{
    uint32_t n = (size + NEAR_PAGE - 1u) / NEAR_PAGE, i, k;
    if (!near_pool)
        return 0;
    for (i = 0; i + n <= NEAR_SIZE / NEAR_PAGE; i++) {
        for (k = 0; k < n && !near_used[i + k]; k++)
            ;
        if (k == n) {
            memset(near_used + i, 1, n);
            near_len[i] = n;
            return near_pool + i * NEAR_PAGE;
        }
        i += k;
    }
    return 0;
}
static int near_free(uint32_t p)
{
    uint32_t i;
    if (!near_pool || p < near_pool || p >= near_pool + NEAR_SIZE || (p - near_pool) % NEAR_PAGE)
        return 0;
    i = (p - near_pool) / NEAR_PAGE;
    if (near_len[i])
        memset(near_used + i, 0, near_len[i]);
    near_len[i] = 0;
    return 1;
}

#define AVT_Type 0x80000064u   /* tags of AllocVecTags (exec/exectags.h) */
#define AVT_Contiguous 0x80000065u
#define AVT_Lock 0x80000066u
#define AVT_Alignment 0x80000067u
#define AVT_PhysicalAlignment 0x80000068u
#define AVT_ClearWithValue 0x80000069u

/* Exec and other methods QRXOS4 handles itself, before the classic slots. */
/* A QRXMorphOS library vector: d holds D0-D7, a A0-A5 (0xFFFFFFFF leaves a register). */
uint32_t qrx_os4_mos_call(qrx_mos_t *m, const char *lib, int32_t lvo, const uint32_t d[8], const uint32_t a[6])
{
    int li = mos_lib_index(m, lib), i;
    if (li < 0)
        return 0;
    for (i = 0; i < 8; i++)
        if (d && d[i] != 0xFFFFFFFFu)
            qrx_mos_setreg(m, QRX_MOS_EH_D(i), d[i]);
    for (i = 0; i < 6; i++)
        if (a && a[i] != 0xFFFFFFFFu)
            qrx_mos_setreg(m, QRX_MOS_EH_A(i), a[i]);
    qrx_mos_setreg(m, QRX_MOS_EH_A(6), m->libs[li].base);
    return qrx_mos_lib_call(m, (uint32_t)li, lvo);
}

#define NO 0xFFFFFFFFu
#define ASOT_IOREQUEST 0u
#define ASOT_HOOK 1u
#define ASOT_INTERRUPT 2u
#define ASOT_LIST 3u
#define ASOT_NODE 5u
#define ASOT_PORT 6u
#define ASOT_MESSAGE 7u
#define ASOT_SEMAPHORE 8u
#define ASOT_TAGLIST 9u
#define ASOT_MEMPOOL 10u
#define ASOT_ITEMPOOL 11u
#define ASOT_MUTEX 13u

/* AllocSysObject(type, tags): exec objects through their classic constructors. */
static uint32_t alloc_sysobject(qrx_mos_t *m, uint32_t type, uint32_t tags)
{
    uint32_t TU = 0x80000000u, size = qrx_os4_tag_value(m, tags, TU + 10, 0), p;
    switch (type) {
    case ASOT_IOREQUEST: {
        uint32_t d[8] = { size ? size : 48u, NO, NO, NO, NO, NO, NO, NO };
        uint32_t a[6] = { qrx_os4_tag_value(m, tags, TU + 11, 0), NO, NO, NO, NO, NO };
        uint32_t dup = qrx_os4_tag_value(m, tags, TU + 12, 0);
        if (dup) {
            uint32_t n = qrx_mos_alloc_size(m, dup);
            p = qrx_mos_alloc(m, n ? n : 48u, MEMF_CLEAR);
            if (p) {
                qrx_mos_put(m, p, m->mem + dup, n ? n : 48u);
                if (a[0])
                    qrx_mos_wr32(m, p + 14, a[0]);           /* its own mn_ReplyPort */
                qrx_mos_wr8(m, p + 8, 7);                    /* not in use: NT_REPLYMSG */
            }
            return p;
        }
        if (!a[0]) {          /* no reply port yet: a plain IORequest, the port comes later */
            p = qrx_mos_alloc(m, size ? size : 48u, MEMF_CLEAR);
            if (p) {
                qrx_mos_wr8(m, p + 8, 7);                    /* NT_REPLYMSG */
                qrx_mos_wr16(m, p + 18, size ? size : 48u);  /* mn_Length */
            }
            return p;
        }
        return qrx_os4_mos_call(m, "exec.library", -654, d, a);
    }
    case ASOT_HOOK:
        p = qrx_mos_alloc(m, size > 24 ? size : 24u, MEMF_CLEAR);
        if (p) {
            qrx_mos_wr32(m, p + 8, qrx_os4_tag_value(m, tags, TU + 11, 0));
            qrx_mos_wr32(m, p + 12, qrx_os4_tag_value(m, tags, TU + 12, 0));
            qrx_mos_wr32(m, p + 16, qrx_os4_tag_value(m, tags, TU + 13, 0));
        }
        return p;
    case ASOT_LIST:
        p = qrx_mos_alloc(m, size > 14 ? size : 14u, MEMF_CLEAR);
        if (p) {
            qrx_mos_wr32(m, p, p + 4u);
            qrx_mos_wr32(m, p + 8, p);
            qrx_mos_wr8(m, p + 12, (uint8_t)qrx_os4_tag_value(m, tags, TU + 11, 0));
        }
        return p;
    case ASOT_NODE:
    case ASOT_INTERRUPT:
        return qrx_mos_alloc(m, size > 22 ? size : 22u, MEMF_CLEAR);
    case ASOT_MESSAGE:
        p = qrx_mos_alloc(m, size > 20 ? size : 20u, MEMF_CLEAR);
        if (p) {
            qrx_mos_wr8(m, p + 8, 5);                        /* NT_MESSAGE */
            qrx_mos_wr32(m, p + 10, qrx_os4_tag_value(m, tags, TU + 13, 0));
            qrx_mos_wr32(m, p + 14, qrx_os4_tag_value(m, tags, TU + 11, 0));
            qrx_mos_wr16(m, p + 18, qrx_os4_tag_value(m, tags, TU + 12, size > 20 ? size : 20u));
        }
        return p;
    case ASOT_PORT: {
        p = qrx_os4_mos_call(m, "exec.library", -666, NULL, NULL);   /* CreateMsgPort */
        if (p)
            qrx_mos_wr32(m, p + 10, qrx_os4_tag_value(m, tags, TU + 14, 0));
        return p;
    }
    case ASOT_SEMAPHORE:
    case ASOT_MUTEX: {
        uint32_t a[6];
        p = qrx_mos_alloc(m, size > 46 ? size : 46u, MEMF_CLEAR);
        if (!p)
            return 0;
        a[0] = p; a[1] = a[2] = a[3] = a[4] = a[5] = NO;
        qrx_os4_mos_call(m, "exec.library", -558, NULL, a);       /* InitSemaphore */
        qrx_mos_wr32(m, p + 10, qrx_os4_tag_value(m, tags, TU + 11, 0));
        return p;
    }
    case ASOT_TAGLIST: {
        uint32_t n = qrx_os4_tag_value(m, tags, TU + 10, 1);       /* ASOTAGS_NumEntries */
        return qrx_mos_alloc(m, n * 8u + 8u, MEMF_CLEAR);
    }
    case ASOT_MEMPOOL: {
        uint32_t d[8] = { qrx_os4_tag_value(m, tags, TU + 10, 0), qrx_os4_tag_value(m, tags, TU + 11, 8192),
                          qrx_os4_tag_value(m, tags, TU + 12, 4096), NO, NO, NO, NO, NO };
        return qrx_os4_mos_call(m, "exec.library", -696, d, NULL);  /* CreatePool */
    }
    case ASOT_ITEMPOOL:                       /* ItemPoolAlloc hands out items of one size */
        p = qrx_mos_alloc(m, 16, MEMF_CLEAR);
        if (p) {
            qrx_mos_wr32(m, p, 0x49504F4Cu);     /* 'IPOL' */
            qrx_mos_wr32(m, p + 4, qrx_os4_tag_value(m, tags, TU + 11, 16));   /* ASOITEM_ItemSize */
            qrx_mos_wr32(m, p + 8, qrx_os4_tag_value(m, tags, TU + 10, 0));    /* ASOITEM_MFlags */
        }
        return p;
    default:
        qrx_mos_log(m, "AllocSysObject type %u not supported", type);
        return 0;
    }
}

static void free_sysobject(qrx_mos_t *m, uint32_t type, uint32_t obj)
{
    uint32_t a[6] = { obj, NO, NO, NO, NO, NO };
    if (!obj)
        return;
    if (type == ASOT_PORT)
        qrx_os4_mos_call(m, "exec.library", -672, NULL, a);
    else if (type == ASOT_MEMPOOL)
        qrx_os4_mos_call(m, "exec.library", -702, NULL, a);
    else if (qrx_mos_alloc_size(m, obj))
        qrx_mos_dealloc(m, obj);
}

static int own_method(qrx_mos_t *m, qrx_os4_t *o, qrx_os4_iface_t *f, const char *name,
                      uint32_t *r)
{
    uint32_t self = qrx_os4_arg(m, 0);
    const char *lib = f->def >= 0 ? qrx_os4_ifacedefs[f->def].lib : "newlib";

    if (!strcmp(name, "Obtain")) {
        uint32_t c = qrx_mos_rd32(m, self + IFD_REFCOUNT) + 1u;
        qrx_mos_wr32(m, self + IFD_REFCOUNT, c);
        *r = c;
        return 1;
    }
    if (!strcmp(name, "Release")) {
        uint32_t c = qrx_mos_rd32(m, self + IFD_REFCOUNT);
        if (c)
            c--;
        qrx_mos_wr32(m, self + IFD_REFCOUNT, c);
        *r = c;
        return 1;
    }
    if (!strcmp(name, "Expunge") || !strcmp(name, "Clone")) {
        *r = 0;
        return 1;
    }
    if (name[0] == 'A' && !strcmp(name, "AllocTaskMemEntry") && !strcmp(lib, "exec")) {
        /* (memList): AllocEntry's new MemList, NULL when it failed (AllocEntry gives the failing
         * requirements with bit 31 then). The entries stay until the program ends, as QRXMorphOS
         * frees no task's tc_MemEntry. Wesnoth's threads use it. */
        uint32_t d[8] = { 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                          0xFFFFFFFFu };
        uint32_t a[6] = { qrx_os4_arg(m, 1), 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
        uint32_t ml = qrx_os4_mos_call(m, "exec.library", -222, d, a);
        *r = ml & 0x80000000u ? 0 : ml;
        return 1;
    }
    if (qrx_os4_gfx_method(m, o, lib, name, r))
        return 1;
    if (!strcmp(lib, "diskfont") && qrx_os4_font_method(m, name, r))
        return 1;
    if (qrx_os4_reaction_method(m, o, lib, name, r))
        return 1;
    if (!strcmp(lib, "intuition") && qrx_os4_boopsi_method(m, o, name, r))
        return 1;
    if (!strcmp(lib, "intuition") && (!strcmp(name, "AddGadget") || !strcmp(name, "RemoveGadget") ||
                                      !strcmp(name, "AddGList") || !strcmp(name, "RemoveGList") ||
                                      !strcmp(name, "RefreshGList") || !strcmp(name, "SetWindowPointerA") ||
                                      !strcmp(name, "SetPointer") || !strcmp(name, "ClearPointer"))) {
        /* the program's own gadgets stay out of the AROS window; the system pointer stays */
        *r = !strcmp(name, "AddGadget") || !strcmp(name, "AddGList") ? 0xFFFFu : 0u;
        return 1;
    }
    if (!strcmp(lib, "utility") && (!strcmp(name, "SNPrintf") || !strcmp(name, "VSNPrintf") ||
                                    !strcmp(name, "ASPrintf") || !strcmp(name, "VASPrintf"))) {
        extern uint32_t qrx_os4_format_linear(qrx_mos_t *m, uint32_t buf, uint32_t size, uint32_t fmt, uint32_t args);
        if (strstr(name, "SNPrintf")) {
            /* (buf, size, fmt, ...) / (buf, size, fmt, va_list): the length */
            uint32_t args = name[0] == 'V' ? qrx_os4_arg(m, 4) : qrx_os4_varargs(m);
            *r = qrx_os4_format_linear(m, qrx_os4_arg(m, 1), qrx_os4_arg(m, 2), qrx_os4_arg(m, 3), args);
        } else {
            /* (fmt, ...): a new string from AllocVec, freed with FreeVec */
            uint32_t args = name[0] == 'V' ? qrx_os4_arg(m, 2) : qrx_os4_varargs(m);
            uint32_t n = qrx_os4_format_linear(m, 0, 0, qrx_os4_arg(m, 1), args), b;
            b = qrx_mos_alloc(m, n + 1u, 0);                     /* FreeVec takes it back */
            if (b)
                qrx_os4_format_linear(m, b, n + 1u, qrx_os4_arg(m, 1), args);
            *r = b;
        }
        return 1;
    }
    if (!strcmp(lib, "utility") && !strcmp(name, "CallHookPkt")) {
        *r = qrx_os4_call_hook(m, qrx_os4_arg(m, 1), qrx_os4_arg(m, 2), qrx_os4_arg(m, 3));
        return 1;
    }
    if (!strcmp(lib, "dos") && (!strcmp(name, "LoadSeg") || !strcmp(name, "UnLoadSeg") ||
                                !strcmp(name, "GetSegListInfo") || !strcmp(name, "GetSegListInfoTags"))) {
        *r = 0;
        if (!strcmp(name, "LoadSeg")) {
            char path[256];
            qrx_mos_str(m, qrx_os4_arg(m, 1), path, sizeof(path));
            *r = os4_loadseg(m, o, path);
        } else if (!strcmp(name, "UnLoadSeg")) {
            *r = (uint32_t)-1;          /* the image stays: its code may still run in a process */
        } else {
            /* (seglist, tags): GSLI_ElfHandle of a library loaded from its file (amisslmaster
             * copies its data segment for each opener through elf.library) */
            uint32_t seg = qrx_os4_arg(m, 1), tags = !strcmp(name, "GetSegListInfoTags") ? qrx_os4_tags(m, 2) : qrx_os4_arg(m, 2);
            uint32_t where = qrx_os4_tag_value(m, tags, 0x80000FA0u + 4u, 0), i;
            for (i = 0; seg && i < nos4libs; i++)
                if (os4libs[i].seglist == seg && os4libs[i].data_lo) {
                    if (!os4libs[i].elfh && (os4libs[i].elfh = qrx_mos_alloc(m, 16, MEMF_CLEAR)) != 0) {
                        qrx_mos_wr32(m, os4libs[i].elfh, 0x454C4648u);     /* 'ELFH' */
                        qrx_mos_wr32(m, os4libs[i].elfh + 4u, i);
                    }
                    if (where)
                        qrx_mos_wr32(m, where, os4libs[i].elfh);
                    *r = 1;
                }
            if (!strcmp(name, "GetSegListInfoTags") && tags)
                qrx_mos_dealloc(m, tags);
        }
        return 1;
    }
    if (!strcmp(lib, "dos") && (!strcmp(name, "CreateNewProcTagList") || !strcmp(name, "CreateNewProc"))) {
        /* NP_Seglist of an AmigaOS 4 program LoadSeg loaded: a process that runs its
         * _start(argstr, arglen, SysBase); everything else is QRXMorphOS' CreateNewProc */
        uint32_t tags = qrx_os4_arg(m, 1), seg = qrx_os4_tag_value(m, tags, 0x800003E9u, 0), entry, sda = 0;
        uint32_t n = 0, copy, i, p, args;
        if (!seg || !(entry = qrx_os4_seg_entry(m, seg, &sda))) {
            uint32_t d[8] = { 0xFFFFFFFFu, tags, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                              0xFFFFFFFFu, 0xFFFFFFFFu };
            int ti;
            *r = qrx_os4_mos_call(m, "dos.library", -498, d, NULL);
            /* AmigaOS 4 calls NP_Entry as entry(argstr, arglen, SysBase) */
            if (*r && (ti = qrx_mos_task_index(m, *r)) >= 0) {
                uint32_t a = qrx_os4_tag_value(m, tags, 0x800003FDu, 0);
                m->tasks[ti].cpu.gpr[3] = a;
                m->tasks[ti].cpu.gpr[4] = a ? (uint32_t)strlen((const char *)m->mem + a) : 0;
                m->tasks[ti].cpu.gpr[5] = m->sysbase;
            }
            /* NP_UserData (NP_Dummy + 26): the new task's tc_UserData */
            if (*r && qrx_os4_tag_value(m, tags, 0x80000402u, 0))
                qrx_mos_wr32(m, *r + 88, qrx_os4_tag_value(m, tags, 0x80000402u, 0));
            if (*r)
                os4_newproc(m, *r, tags);
            return 1;
        }
        while (n < 128 && qrx_mos_rd32(m, tags + 8u * n))
            n++;
        copy = qrx_mos_alloc(m, 8u * n + 16u, MEMF_CLEAR);
        *r = 0;
        if (!copy)
            return 1;
        qrx_mos_wr32(m, copy, 0x800003EBu);                          /* NP_Entry */
        qrx_mos_wr32(m, copy + 4, entry);
        for (i = 0; i < n; i++) {
            uint32_t t = qrx_mos_rd32(m, tags + 8u * i);
            qrx_mos_wr32(m, copy + 8u + 8u * i, t == 0x800003E9u || t == 2u ? 1u /* TAG_IGNORE */ : t);
            qrx_mos_wr32(m, copy + 12u + 8u * i, qrx_mos_rd32(m, tags + 8u * i + 4u));
        }
        {
            uint32_t d[8] = { 0xFFFFFFFFu, copy, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                              0xFFFFFFFFu, 0xFFFFFFFFu };
            p = qrx_os4_mos_call(m, "dos.library", -498, d, NULL);
        }
        qrx_mos_dealloc(m, copy);
        if (p) {
            int ti = qrx_mos_task_index(m, p);
            os4_newproc(m, p, tags);
            args = qrx_os4_tag_value(m, tags, 0x800003FDu, 0);
            if (!args)
                args = qrx_mos_perm_str(m, "\n");
            {
                /* a CLI (pr_CLI, BPTR at 172), as with NP_Cli: without one the program's startup
                 * code waits for a Workbench message */
                uint32_t cli = qrx_mos_alloc(m, 64, MEMF_CLEAR), cn = qrx_mos_alloc(m, 64, MEMF_CLEAR);
                if (cli && cn) {
                    const char *nm = "wkengine";
                    char pn[60] = "";
                    uint32_t pname = qrx_os4_tag_value(m, tags, 0x800003FEu, 0);   /* NP_CommandName */
                    if (pname)
                        qrx_mos_str(m, pname, pn, sizeof(pn));
                    if (pn[0])
                        nm = pn;
                    qrx_mos_wr8(m, cn, (uint8_t)strlen(nm));
                    qrx_mos_put(m, cn + 1, nm, (uint32_t)strlen(nm));
                    qrx_mos_wr32(m, cli + 16, cn >> 2);                    /* cli_CommandName */
                    qrx_mos_wr32(m, cli + 52, 16384);                      /* cli_DefaultStack (longs) */
                    qrx_mos_wr32(m, p + 172, cli >> 2);
                }
            }
            if (ti >= 0) {
                m->tasks[ti].cpu.gpr[3] = args;
                m->tasks[ti].cpu.gpr[4] = (uint32_t)strlen((const char *)m->mem + args);
                m->tasks[ti].cpu.gpr[5] = m->sysbase;
                if (sda)
                    m->tasks[ti].cpu.gpr[13] = sda;
            }
            qrx_mos_log(m, "CreateNewProc: AmigaOS 4 program at 0x%08x as process 0x%08x", entry, p);
        }
        *r = p;
        return 1;
    }
    if (!strcmp(lib, "dos"))
        return qrx_os4_dos_method(m, o, name, r);
    if (!strcmp(lib, "timer") && (!strcmp(name, "GetUpTime") || !strcmp(name, "MicroDelay"))) {
        /* GetUpTime(struct TimeVal *): the time since QRXOS4 started; MicroDelay(us) returns */
        static struct timeval t0;
        struct timeval tv;
        gettimeofday(&tv, NULL);
        if (!t0.tv_sec)
            t0 = tv;
        if (!strcmp(name, "GetUpTime") && qrx_mos_valid(m, qrx_os4_arg(m, 1), 8)) {
            long long us = (long long)(tv.tv_sec - t0.tv_sec) * 1000000 + (tv.tv_usec - t0.tv_usec);
            qrx_mos_wr32(m, qrx_os4_arg(m, 1), (uint32_t)(us / 1000000));
            qrx_mos_wr32(m, qrx_os4_arg(m, 1) + 4, (uint32_t)(us % 1000000));
        }
        *r = 0;
        return 1;
    }
    if (!strcmp(lib, "utility") && (!strcmp(name, "ClearMem") || !strcmp(name, "SetMem") ||
                                    !strcmp(name, "MoveMem"))) {
        uint32_t a1 = qrx_os4_arg(m, 1), a2 = qrx_os4_arg(m, 2), a3 = qrx_os4_arg(m, 3);
        *r = 0;
        if (!strcmp(name, "ClearMem") && qrx_mos_valid(m, a1, a2))
            memset(m->mem + a1, 0, a2);
        else if (!strcmp(name, "SetMem") && qrx_mos_valid(m, a1, a3)) {
            memset(m->mem + a1, (int)a2, a3);
            *r = a1;                    /* APTR SetMem(): the destination (clib4's memset returns it) */
        }
        else if (!strcmp(name, "MoveMem") && qrx_mos_valid(m, a1, a3) && qrx_mos_valid(m, a2, a3))
            memmove(m->mem + a2, m->mem + a1, a3);
        return 1;
    }
    if (!strcmp(lib, "utility") && (!strcmp(name, "Strlcpy") || !strcmp(name, "Strlcat"))) {
        /* (dst, src, size): the length of the string it tried to make */
        uint32_t dst = qrx_os4_arg(m, 1), src = qrx_os4_arg(m, 2), size = qrx_os4_arg(m, 3), dl = 0, sl = 0, i;
        while (qrx_mos_valid(m, src + sl, 1) && qrx_mos_rd8(m, src + sl))
            sl++;
        if (!strcmp(name, "Strlcat"))
            while (dl < size && qrx_mos_rd8(m, dst + dl))
                dl++;
        for (i = 0; size && dl + i + 1u < size && i < sl; i++)
            qrx_mos_wr8(m, dst + dl + i, qrx_mos_rd8(m, src + i));
        if (size && dl < size)
            qrx_mos_wr8(m, dst + dl + i, 0);
        *r = dl + sl;
        return 1;
    }
    if (!strcmp(lib, "utility") && !strcmp(name, "Strlen")) {
        /* (string): its length (irssi 1.4.5) */
        uint32_t s = qrx_os4_arg(m, 1), l = 0;
        while (s && qrx_mos_valid(m, s + l, 1) && qrx_mos_rd8(m, s + l))
            l++;
        *r = l;
        return 1;
    }
    if (!strcmp(lib, "utility") && !strcmp(name, "Random")) {
        /* (state): a 32-bit LCG on the caller's state */
        uint32_t st = qrx_os4_arg(m, 1), v = st ? qrx_mos_rd32(m, st) : 0;
        v = v * 1664525u + 1013904223u;
        if (st)
            qrx_mos_wr32(m, st, v);
        *r = v;
        return 1;
    }
    if (!strcmp(lib, "elf")) {
        /* the part of elf.library libraries with a data segment per opener use */
        uint32_t h = qrx_os4_arg(m, 1);
        os4lib_t *E = h && qrx_mos_valid(m, h, 8) && qrx_mos_rd32(m, h) == 0x454C4648u &&
                      qrx_mos_rd32(m, h + 4u) < nos4libs ? &os4libs[qrx_mos_rd32(m, h + 4u)] : NULL;
        *r = 0;
        elfmem_t *M = h && qrx_mos_valid(m, h, 8) && qrx_mos_rd32(m, h) == 0x454C464Du &&
                      qrx_mos_rd32(m, h + 4u) < MAX_ELFMEM && elfmem[qrx_mos_rd32(m, h + 4u)].file ?
                      &elfmem[qrx_mos_rd32(m, h + 4u)] : NULL;
        if (!strcmp(name, "OpenElf") || !strcmp(name, "OpenElfTags")) {
            uint32_t tags = !strcmp(name, "OpenElfTags") ? qrx_os4_tags(m, 1) : qrx_os4_arg(m, 1);
            uint32_t mem = qrx_os4_tag_value(m, tags, 0x80000003u, 0);       /* OET_MemoryAddr */
            uint32_t fn = qrx_os4_tag_value(m, tags, 0x80000001u, 0);        /* OET_Filename */
            *r = qrx_os4_tag_value(m, tags, 0x80000004u, 0);                 /* OET_ElfHandle */
            if (!*r && mem) {
                uint32_t size = elf_file_size(m, mem);
                *r = size ? elf_open_mem(m, m->mem + mem, size) : 0;
            } else if (!*r && fn) {
                char gp[512], hp[1024];
                FILE *f;
                qrx_mos_str(m, fn, gp, sizeof(gp));
                if (qrx_mos_host_path(m, gp, hp, sizeof(hp)) && (f = fopen(hp, "rb")) != NULL) {
                    long n;
                    uint8_t *buf;
                    fseek(f, 0, SEEK_END);
                    n = ftell(f);
                    fseek(f, 0, SEEK_SET);
                    if (n > 0 && (buf = (uint8_t *)malloc((size_t)n)) != NULL) {
                        if (fread(buf, 1, (size_t)n, f) == (size_t)n)
                            *r = elf_open_mem(m, buf, (uint32_t)n);
                        free(buf);
                    }
                    fclose(f);
                }
            }
            if (!strcmp(name, "OpenElfTags") && tags)
                qrx_mos_dealloc(m, tags);
        } else if (M && !strcmp(name, "SymbolQuery")) {
            /* (handle, n, queries): Elf32_SymbolQuery is Flags, Name, NameLength, Value, Found (16
             * bits), pad, Elf32_Sym */
            uint32_t n = qrx_os4_arg(m, 2), q = qrx_os4_arg(m, 3), k, found = 0;
            for (k = 0; k < n && q && qrx_mos_valid(m, q + 36u * k, 36); k++) {
                uint32_t e = q + 36u * k, v = 0;
                uint8_t sym[16];
                char nm[256] = "";
                qrx_mos_str(m, qrx_mos_rd32(m, e + 4), nm, sizeof(nm));
                if ((qrx_mos_rd32(m, e) & 1u) && elf_symbol(M, nm, &v, sym)) {
                    qrx_mos_wr32(m, e + 12, v);
                    qrx_mos_wr16(m, e + 16, 1);
                    qrx_mos_put(m, e + 20, sym, 16);
                    found++;
                } else {
                    qrx_mos_wr16(m, e + 16, 0);
                }
                if (m->trace)
                    qrx_mos_log(m, "elf.library SymbolQuery %s -> %08x", nm, v);
            }
            *r = found;
        } else if (M && (!strcmp(name, "GetSection") || !strcmp(name, "GetSectionTags") ||
                         !strcmp(name, "GetSectionHeader") || !strcmp(name, "GetSectionHeaderTags"))) {
            /* GST_SectionIndex or GST_SectionName: the loaded section (or its header) */
            uint32_t tags = name[strlen(name) - 1] == 's' ? qrx_os4_tags(m, 2) : qrx_os4_arg(m, 2);
            uint32_t idx = qrx_os4_tag_value(m, tags, 0x80000001u, 0xFFFFFFFFu);
            uint32_t sn = qrx_os4_tag_value(m, tags, 0x80000002u, 0);
            const uint8_t *d = M->file;
            uint32_t shoff = be32(d + 32), shent = be16(d + 46), shnum = be16(d + 48), i;
            char want[128] = "";
            if (sn)
                qrx_mos_str(m, sn, want, sizeof(want));
            for (i = 0; i < shnum; i++) {
                const uint8_t *sh = d + shoff + i * shent, *strsh = d + shoff + be16(d + 50) * shent;
                uint32_t nm = be32(strsh + 16) + be32(sh);
                if (i == idx || (sn && nm < M->size && !strcmp((const char *)d + nm, want))) {
                    if (strstr(name, "Header")) {
                        uint32_t g = qrx_mos_perm(m, 40, 4);
                        if (g) {
                            qrx_mos_put(m, g, sh, 40);
                            if (be32(sh + 8) & 2u)
                                qrx_mos_wr32(m, g + 12, be32(sh + 12) + M->img.delta);
                        }
                        *r = g;
                    } else {
                        *r = (be32(sh + 8) & 2u) ? be32(sh + 12) + M->img.delta : 0;
                    }
                    break;
                }
            }
            if (name[strlen(name) - 1] == 's' && tags)
                qrx_mos_dealloc(m, tags);
        } else if (M && (!strcmp(name, "ElfLoadSeg") || !strcmp(name, "ElfLoadSegTags"))) {
            /* the image is loaded and relocated already; ELS_ProgramEntry: where its entry is */
            uint32_t tags = name[strlen(name) - 1] == 's' ? qrx_os4_tags(m, 2) : qrx_os4_arg(m, 2), t;
            for (t = tags; t && qrx_mos_valid(m, t, 8) && qrx_mos_rd32(m, t) != 0; t += 8) {
                if (m->trace)
                    qrx_mos_log(m, "elf.library ElfLoadSeg tag %08x = %08x", qrx_mos_rd32(m, t), qrx_mos_rd32(m, t + 4));
                if (qrx_mos_rd32(m, t) == 0x80000003u && qrx_mos_valid(m, qrx_mos_rd32(m, t + 4), 4))
                    qrx_mos_wr32(m, qrx_mos_rd32(m, t + 4), be32(M->file + 24) + M->img.delta);
            }
            if (name[strlen(name) - 1] == 's' && tags)
                qrx_mos_dealloc(m, tags);
            *r = 0;                                /* ELF32_NO_ERROR */
        } else if (M && (!strcmp(name, "GetElfAttrs") || !strcmp(name, "GetElfAttrsTags"))) {
            /* EAT_NumSections, EAT_ElfHeader, EAT_SectionStringTable, EAT_FileName: into ULONGs */
            uint32_t tags = name[strlen(name) - 1] == 's' ? qrx_os4_tags(m, 2) : qrx_os4_arg(m, 2), t, n = 0;
            for (t = tags; t && qrx_mos_valid(m, t, 8) && qrx_mos_rd32(m, t) != 0; t += 8) {
                uint32_t tg = qrx_mos_rd32(m, t), p = qrx_mos_rd32(m, t + 4), v = 0;
                if (m->trace)
                    qrx_mos_log(m, "elf.library GetElfAttrs tag %08x -> %08x", tg, p);
                if (tg == 0x80000001u)
                    v = be16(M->file + 48);
                else if (tg == 0x80000005u)
                    v = be16(M->file + 50);
                else if (tg == 0x80000004u) {
                    if (p && qrx_mos_valid(m, p, 52))
                        qrx_mos_put(m, p, M->file, 52);
                    n++;
                    continue;
                } else
                    continue;
                if (p && qrx_mos_valid(m, p, 4))
                    qrx_mos_wr32(m, p, v);
                n++;
            }
            if (name[strlen(name) - 1] == 's' && tags)
                qrx_mos_dealloc(m, tags);
            *r = n;
        } else if (M && (!strcmp(name, "RelocateSection") || !strcmp(name, "RelocateSectionTags"))) {
            *r = 1;                                /* the image was relocated when it was opened */
        } else if (M && (!strcmp(name, "CloseElf") || !strcmp(name, "CloseElfTags"))) {
            /* the code stays loaded (a plugin's functions may still be referenced); the
             * handle and the file copy go */
            free(M->file);
            M->file = NULL;
            qrx_mos_wr32(m, h, 0);
        } else if (!strcmp(name, "CopyDataSegment") && E) {
            uint32_t size = E->data_hi - E->data_lo, cp = qrx_mos_alloc(m, size, MEMF_CLEAR);
            if (cp) {
                memmove(m->mem + cp, m->mem + E->data_lo, size);
                if (qrx_os4_arg(m, 2))
                    qrx_mos_wr32(m, qrx_os4_arg(m, 2), 0);  /* r2 = copy + this: BREL counts from the segment */
            }
            *r = cp;
        } else if (!strcmp(name, "FreeDataSegmentCopy")) {
            if (qrx_os4_arg(m, 2) && qrx_mos_alloc_size(m, qrx_os4_arg(m, 2)))
                qrx_mos_dealloc(m, qrx_os4_arg(m, 2));
        } else if (strcmp(name, "CloseElf") && strcmp(name, "CloseElfTags")) {
            qrx_mos_log(m, "elf.library %s: not done", name);
        }
        return 1;
    }
    if (!strcmp(lib, "exec") && (!strcmp(name, "CreateLibrary") || !strcmp(name, "CreateLibraryTags"))) {
        /* a library base with its interfaces from CLT_ tags (amisslmaster makes one per opener) */
        uint32_t tags = !strcmp(name, "CreateLibraryTags") ? qrx_os4_tags(m, 1) : qrx_os4_arg(m, 1);
        *r = tags ? make_os4_library(m, tags, 0, "(CreateLibrary)", qrx_os4_tag_value(m, tags, 0x8000000Bu, 0),
                                      m->ppc.cpu.gpr[2], 0, 0) : 0;
        return 1;
    }
    if (!strcmp(lib, "exec") && (!strcmp(name, "GetHead") || !strcmp(name, "GetTail") ||
                                 !strcmp(name, "GetSucc") || !strcmp(name, "GetPred"))) {
        /* list walking without the end markers: 0 at the end */
        uint32_t a = qrx_os4_arg(m, 1), n = 0;
        if (a && qrx_mos_valid(m, a, 12)) {
            if (!strcmp(name, "GetHead"))
                n = qrx_mos_rd32(m, a);
            else if (!strcmp(name, "GetTail"))
                n = qrx_mos_rd32(m, a + 8);
            else if (!strcmp(name, "GetSucc"))
                n = qrx_mos_rd32(m, a);
            else
                n = qrx_mos_rd32(m, a + 4);
            /* the list's own head and tail nodes have no successor or predecessor */
            if (n && (!qrx_mos_valid(m, n, 8) || !qrx_mos_rd32(m, n + (!strcmp(name, "GetPred") ||
                                                                     !strcmp(name, "GetTail") ? 4u : 0u))))
                n = 0;
        }
        *r = n;
        return 1;
    }
    if (!strcmp(lib, "exec") && !strcmp(name, "DeletePort")) {
        /* amiga.lib's DeletePort as an exec method: DeleteMsgPort */
        uint32_t a[6] = { qrx_os4_arg(m, 1), 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
        if (a[0])
            qrx_os4_mos_call(m, "exec.library", -672, NULL, a);
        *r = 0;
        return 1;
    }
    if (!strcmp(lib, "intuition") && !strcmp(name, "GadgetBox")) {
        /* (gadget, domain, domaintype, flags, struct IBox *): a gadget's box (irssi's terminal
         * gadget asks it for its size). The ReAction layout here keeps the boxes of a window's
         * gadgets absolute in struct Gadget (LeftEdge 4, TopEdge 6, Width 8, Height 10); the size
         * limits (GBF_MINDIMS 2, GBF_MAXDIMS 4) are its box too. */
        uint32_t g = qrx_os4_arg(m, 1), fl = qrx_os4_arg(m, 4), box = qrx_os4_arg(m, 5);
        *r = 0;
        if (g && box && qrx_mos_valid(m, g, 12) && qrx_mos_valid(m, box, 8)) {
            qrx_mos_wr16(m, box + 0, (fl & 6u) ? 0 : qrx_mos_rd16(m, g + 4));
            qrx_mos_wr16(m, box + 2, (fl & 6u) ? 0 : qrx_mos_rd16(m, g + 6));
            qrx_mos_wr16(m, box + 4, (fl & 4u) ? 0x7FFFu : qrx_mos_rd16(m, g + 8));
            qrx_mos_wr16(m, box + 6, (fl & 4u) ? 0x7FFFu : qrx_mos_rd16(m, g + 10));
            *r = 1;
        }
        return 1;
    }
    if (!strcmp(lib, "intuition") && !strcmp(name, "GetDefaultPubScreen")) {
        /* (name buffer): the default public screen is Workbench, its name into the buffer */
        uint32_t buf = qrx_os4_arg(m, 1), a[6] = { 0, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
        if (buf && qrx_mos_valid(m, buf, 10))
            qrx_mos_put(m, buf, "Workbench", 10);
        *r = qrx_os4_mos_call(m, "intuition.library", -510, NULL, a);     /* LockPubScreen(NULL) */
        if (*r) {
            uint32_t u[6] = { 0, *r, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
            qrx_os4_mos_call(m, "intuition.library", -516, NULL, u);     /* UnlockPubScreen */
        }
        return 1;
    }
    if (!strcmp(lib, "exec") && !strcmp(name, "SetMethod")) {
        /* (interface, offset, function): the old entry back */
        uint32_t ifc = qrx_os4_arg(m, 1), off = qrx_os4_arg(m, 2);
        *r = 0;
        if (ifc && off < 4096u) {
            *r = qrx_mos_rd32(m, ifc + off);
            qrx_mos_wr32(m, ifc + off, qrx_os4_arg(m, 3));
        }
        return 1;
    }
    if (!strcmp(lib, "exec") && !strncmp(name, "ItemPool", 8)) {
        uint32_t pool = qrx_os4_arg(m, 1);
        *r = 0;
        if (!pool || qrx_mos_rd32(m, pool) != 0x49504F4Cu)
            return 1;
        if (!strcmp(name, "ItemPoolAlloc"))
            *r = qrx_mos_alloc(m, qrx_mos_rd32(m, pool + 4), qrx_mos_rd32(m, pool + 8));
        else if (!strcmp(name, "ItemPoolFree") && qrx_os4_arg(m, 2) && qrx_mos_alloc_size(m, qrx_os4_arg(m, 2)))
            qrx_mos_dealloc(m, qrx_os4_arg(m, 2));
        return 1;                              /* GC, Flush, Control: nothing to do */
    }
    if (!strcmp(lib, "exec") && (!strcmp(name, "MutexObtain") || !strcmp(name, "MutexRelease") ||
                                 !strcmp(name, "MutexAttempt"))) {
        /* a mutex is a SignalSemaphore here (AllocSysObject ASOT_MUTEX) */
        uint32_t a[6] = { qrx_os4_arg(m, 1), 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
        *r = qrx_os4_mos_call(m, "exec.library", !strcmp(name, "MutexObtain") ? -564 :
                              !strcmp(name, "MutexRelease") ? -570 : -576, NULL, a);
        if (strcmp(name, "MutexAttempt"))
            *r = 0;
        return 1;
    }
    if (!strcmp(lib, "exec") && (!strcmp(name, "LockMem") || !strcmp(name, "UnlockMem"))) {
        *r = 1;                         /* no paging here: memory is always locked */
        return 1;
    }
    if (!strcmp(lib, "exec") && !strcmp(name, "GetDebugLevel")) {
        *r = 0;
        return 1;
    }
    if (!strcmp(lib, "commodities")) {
        /* a broker and its objects exist, but no input events or hotkeys reach them */
        if (!strcmp(name, "CxBroker") || !strcmp(name, "CreateCxObj")) {
            *r = qrx_mos_alloc(m, 64, MEMF_CLEAR);
            return 1;
        }
        if (!strcmp(name, "DeleteCxObj") || !strcmp(name, "DeleteCxObjAll")) {
            if (qrx_os4_arg(m, 1) && qrx_mos_alloc_size(m, qrx_os4_arg(m, 1)))
                qrx_mos_dealloc(m, qrx_os4_arg(m, 1));
            *r = 0;
            return 1;
        }
        *r = 0;              /* AttachCxObj, ActivateCxObj, CxObjError (none), CxMsg... */
        return 1;
    }
    if (!strcmp(lib, "amisslmaster")) {
        /* no AmiSSL here: OpenAmiSSL fails (0 is success there), InitAmiSSLMaster says FALSE */
        *r = !strcmp(name, "OpenAmiSSLTagList") || !strcmp(name, "OpenAmiSSLTags") ||
             !strcmp(name, "OpenAmiSSL") ? (uint32_t)-1 : 0u;
        return 1;
    }
    if (!strcmp(lib, "application")) {
        /* application.library: registering works (an id), no other applications, no prefs */
        static uint32_t next_app = 1, port;
        if (!strcmp(name, "RegisterApplicationA") || !strcmp(name, "RegisterApplication"))
            *r = next_app++;
        else if (!strcmp(name, "UnregisterApplicationA") || !strcmp(name, "SetApplicationAttrsA") ||
                 !strcmp(name, "SetAppLibAttrsA") || !strcmp(name, "UnregisterApplication") ||
                 !strcmp(name, "SetApplicationAttrs") || !strcmp(name, "SetAppLibAttrs"))
            *r = 1;
        else if (!strcmp(name, "GetApplicationAttrsA") || !strcmp(name, "GetApplicationAttrs")) {
            /* (appID, tags): APPATTR_Port a port of its own (nothing comes), the rest 0 */
            uint32_t tags = !strcmp(name, "GetApplicationAttrs") ? qrx_os4_varargs(m) : qrx_os4_arg(m, 2), g = 0;
            if (!port) {
                uint32_t d[8], a[6];
                memset(d, 0xFF, sizeof(d));
                memset(a, 0xFF, sizeof(a));
                port = qrx_os4_mos_call(m, "exec.library", -666, d, a);       /* CreateMsgPort */
            }
            while (tags && g++ < 64) {
                uint32_t t = qrx_mos_rd32(m, tags), v = qrx_mos_rd32(m, tags + 4);
                if (t == 0)
                    break;
                if (t == 2) { tags = v; continue; }
                if (v && t != 1)
                    qrx_mos_wr32(m, v, t == 0x80000001u ? port : 0);
                tags += 8;
            }
            *r = 1;
        } else
            *r = 0;
        return 1;
    }
    if (strcmp(lib, "exec"))
        return 0;
    if (!strcmp(name, "OpenLibrary")) {
        char nm[128];
        qrx_mos_str(m, qrx_os4_arg(m, 1), nm, sizeof(nm));
        *r = lib_by_name(m, o, nm, qrx_os4_arg(m, 2));
        if (m->trace)
            qrx_mos_log(m, "OpenLibrary(\"%s\", %u) -> %08x", nm, qrx_os4_arg(m, 2), *r);
        return 1;
    }
    if (!strcmp(name, "CloseLibrary") || !strcmp(name, "DropInterface")) {
        *r = 0;
        return 1;
    }
    if (!strcmp(name, "GetInterface")) {
        char nm[64];
        qrx_mos_str(m, qrx_os4_arg(m, 2), nm, sizeof(nm));
        *r = get_interface(m, o, qrx_os4_arg(m, 1), nm);
        if (m->trace)
            qrx_mos_log(m, "GetInterface(%08x, \"%s\") -> %08x", qrx_os4_arg(m, 1), nm, *r);
        return 1;
    }
    if (!strcmp(name, "AllocVecTags") || !strcmp(name, "AllocVecTagList")) {
        uint32_t size0 = qrx_os4_arg(m, 1);
        if (size0 >= 0x8000u && size0 == near_last_size && near_last_freed) {
            /* the same size again right after its block was freed: a JIT probing for code memory
             * near its own (below) */
            uint32_t q = near_alloc(size0);
            if (q) {
                if (!strcmp(name, "AllocVecTags") && qrx_os4_tags(m, 2))
                    qrx_mos_dealloc(m, qrx_os4_tags(m, 2));
                memset(m->mem + q, 0, size0);
                near_last_freed = 0;
                *r = q;
                return 1;
            }
        }
    }
    if (!strcmp(name, "AllocVecTags") || !strcmp(name, "AllocVecTagList")) {
        uint32_t tags = !strcmp(name, "AllocVecTags") ? qrx_os4_tags(m, 2) : qrx_os4_arg(m, 2);
        uint32_t size = qrx_os4_arg(m, 1), fill = qrx_os4_tag_value(m, tags, AVT_ClearWithValue, 0x100u);
        uint32_t align = qrx_os4_tag_value(m, tags, AVT_Alignment, 0);
        uint32_t p;
        if (!strcmp(name, "AllocVecTags") && tags)
            qrx_mos_dealloc(m, tags);
        /* 0 bytes: NULL, as exec's AllocVec (programs grow arrays from 0 and take NULL as "none
         * yet"; a small block there was cleared past its end: LumiGram) */
        p = size ? qrx_mos_alloc(m, size + (align > 8 ? align : 0), fill == 0 ? MEMF_CLEAR : 0) : 0;
        if (p && fill < 0x100u && fill)
            memset(m->mem + p, (int)fill, size);
        if (p && align > 8) {
            /* aligned blocks are not freed again (FreeVec of an inner pointer would fail) */
            p = (p + align - 1u) & ~(align - 1u);
        }
        if (size >= 0x8000u) {
            near_last_size = size;
            near_last_addr = p;
            near_last_freed = 0;
        }
        *r = p;
        return 1;
    }
    if (!strcmp(name, "FreeVec")) {
        uint32_t f = qrx_os4_arg(m, 1);
        if (f && f == near_last_addr)
            near_last_freed = 1;
        if (near_free(f)) {
            *r = 0;
            return 1;
        }
        if (qrx_os4_arg(m, 1) && qrx_mos_alloc_size(m, qrx_os4_arg(m, 1)))
            qrx_mos_dealloc(m, qrx_os4_arg(m, 1));
        *r = 0;
        return 1;
    }
    if (!strcmp(name, "AllocVecPooled")) {
        /* (pool, size): AllocPooled with the size kept in front, as FreeVecPooled needs it */
        uint32_t d[8] = { qrx_os4_arg(m, 2) + 8u }, a[6] = { qrx_os4_arg(m, 1) }, p;
        p = d[0] > 8u ? qrx_os4_mos_call(m, "exec.library", -708, d, a) : 0;
        if (p) {
            qrx_mos_wr32(m, p, d[0]);
            p += 8u;
        }
        *r = p;
        return 1;
    }
    if (!strcmp(name, "FreeVecPooled")) {
        uint32_t mem = qrx_os4_arg(m, 2);
        if (mem && qrx_mos_valid(m, mem - 8u, 8)) {
            uint32_t d[8] = { qrx_mos_rd32(m, mem - 8u) }, a[6] = { qrx_os4_arg(m, 1), mem - 8u };
            qrx_os4_mos_call(m, "exec.library", -714, d, a);
        }
        *r = 0;
        return 1;
    }
    if (!strcmp(name, "AddResource") || !strcmp(name, "OpenResource") || !strcmp(name, "RemResource")) {
        /* resources a program or library adds (clib4.resource), found again by name */
        static struct { char name[48]; uint32_t res; } res[16];
        static unsigned nres;
        unsigned i;
        char nm[48] = "";
        if (!strcmp(name, "AddResource")) {
            uint32_t r0 = qrx_os4_arg(m, 1);
            if (r0 && qrx_mos_rd32(m, r0 + 10) && nres < 16) {
                qrx_mos_str(m, qrx_mos_rd32(m, r0 + 10), res[nres].name, sizeof(res[0].name));
                res[nres++].res = r0;
            }
            *r = 0;
            return 1;
        }
        if (!strcmp(name, "RemResource")) {
            for (i = 0; i < nres; i++)
                if (res[i].res == qrx_os4_arg(m, 1))
                    res[i] = res[--nres];
            *r = 0;
            return 1;
        }
        if (qrx_os4_arg(m, 1))
            qrx_mos_str(m, qrx_os4_arg(m, 1), nm, sizeof(nm));
        for (i = 0; i < nres; i++)
            if (!strcmp(res[i].name, nm)) {
                *r = res[i].res;
                return 1;
            }
        return 0;                       /* QRXMorphOS' own resources */
    }
    if (!strcmp(name, "AllocSysObject")) {
        *r = alloc_sysobject(m, qrx_os4_arg(m, 1), qrx_os4_arg(m, 2));
        return 1;
    }
    if (!strcmp(name, "FreeSysObject")) {
        free_sysobject(m, qrx_os4_arg(m, 1), qrx_os4_arg(m, 2));
        *r = 0;
        return 1;
    }
    if (!strcmp(name, "GetCPUInfo")) {
        /* a single-core 7447 (G4) without AltiVec: QRXPPC has no vector unit */
        uint32_t tags = qrx_os4_arg(m, 1), i, TU = 0x80000000u;
        for (i = 0; tags && i < 64; i++) {
            uint32_t t = qrx_mos_rd32(m, tags + 8u * i), p = qrx_mos_rd32(m, tags + 8u * i + 4u);
            if (t == 0)
                break;
            if (!p)
                continue;
            if (t == TU + 1 || t == TU + 5)
                qrx_mos_wr32(m, p, 1);                       /* CPUs, version */
            else if (t == TU + 2)
                qrx_mos_wr32(m, p, 3);                       /* CPUFAMILY_74XX */
            else if (t == TU + 3)
                qrx_mos_wr32(m, p, 10);                      /* CPUTYPE_PPC7447 */
            else if (t == TU + 4 || t == TU + 6)
                qrx_mos_wr32(m, p, qrx_mos_perm_str(m, t == TU + 4 ? "PPC7447 (QRXPPC)" : "1.0"));
            else if (t == TU + 7 || t == TU + 8 || t == TU + 17) {
                uint64_t hz = t == TU + 8 ? 1000000000ull : t == TU + 7 ? 133000000ull : 33250000ull;
                qrx_mos_wr32(m, p, (uint32_t)(hz >> 32));
                qrx_mos_wr32(m, p + 4, (uint32_t)hz);
            } else if (t == TU + 9)
                qrx_mos_wr32(m, p, 32768);
            else if (t == TU + 10)
                qrx_mos_wr32(m, p, 524288);
            else if (t == TU + 14)
                qrx_mos_wr32(m, p, 32);
            else if (t == TU + 15 || t == TU + 16)
                qrx_mos_wr32(m, p, 4096);
            else
                qrx_mos_wr32(m, p, 0);                       /* no L3, no vector unit... */
        }
        *r = 0;
        return 1;
    }
    if (!strcmp(name, "NewMinList")) {
        uint32_t l = qrx_os4_arg(m, 1);
        qrx_mos_wr32(m, l, l + 4u);
        qrx_mos_wr32(m, l + 4u, 0);
        qrx_mos_wr32(m, l + 8u, l);
        *r = 0;
        return 1;
    }
    if (!strcmp(name, "NewList")) {
        /* lh_Head = &lh_Tail, lh_Tail = 0, lh_TailPred = &lh_Head */
        uint32_t l = qrx_os4_arg(m, 1);
        qrx_mos_wr32(m, l, l + 4u);
        qrx_mos_wr32(m, l + 4u, 0);
        qrx_mos_wr32(m, l + 8u, l);
        *r = 0;
        return 1;
    }
    if (!strcmp(name, "IsNative")) {
        /* PowerPC code is the program's image and the interfaces; elsewhere (a 68k trampoline
         * built on the stack) it is not */
        uint32_t a = qrx_os4_arg(m, 1);
        *r = (a >= o->image && a < o->image + o->image_size) || a >= QRX_MOS_MAGIC_BASE || in_image(a);
        return 1;
    }
    if (!strcmp(name, "DebugPrintF")) {
        char fmt[256];
        qrx_mos_str(m, qrx_os4_arg(m, 1), fmt, sizeof(fmt));
        fprintf(stderr, "[os4 debug] %s", fmt);
        *r = 0;
        return 1;
    }
    return 0;
}

/* Exec's private interface: slot 17 (+128) is the start of 2007's newlib programs, r4 a hook,
 * r5 the start tags { 1 ?, 2 version, 3 &DOSBase, 4 &IDOS, 5 main, 6 stdio window, 7 ?,
 * 8 image }. Every other slot returns 0. */
static uint32_t exec_private(qrx_mos_t *m, qrx_os4_t *o, uint32_t slot)
{
    uint32_t tags = qrx_os4_arg(m, 2), t, dosdst = 0, idosdst = 0, mainfn = 0, n;
    if (slot != 17) {
        if (m->trace)
            qrx_mos_log(m, "exec.private slot %u (r4=%08x) -> 0", slot, qrx_os4_arg(m, 1));
        return 0;
    }
    for (n = 0; n < 64 && (t = qrx_mos_rd32(m, tags + 8u * n)) != 0; n++) {
        uint32_t v = qrx_mos_rd32(m, tags + 8u * n + 4u);
        if (t == 3)
            dosdst = v;
        else if (t == 4)
            idosdst = v;
        else if (t == 5)
            mainfn = v;
    }
    if (!mainfn) {
        qrx_mos_stop(m, "exec.private start without a main function (tags at 0x%08x)", tags);
        return 0;
    }
    return qrx_os4_newlib_start(m, o, m->argstr, m->argstr ? (uint32_t)strlen((const char *)m->mem + m->argstr) : 0,
                                dosdst, idosdst, mainfn, o->ctors, o->dtors);
}

/* QRX_OS4_CALLSTAT: the most frequent interface calls, every 2 million calls (to the log) */
/* QRX_OS4_CALLRING: the last library calls (Delay left out); once a task has called Delay 200
 * times in a row (a program polling at its end: its threads did not end), they go to the log */
static void callring(qrx_mos_t *m, qrx_os4_t *o, uint32_t idx, uint32_t slot)
{
    enum { N = 1500 };
    static struct { uint32_t idx, slot, lr, a1, a2, task; } ring[N];
    static unsigned pos, delays, dumped;
    const char *iname = idx < o->nifaces ? o->ifaces[idx].name : "?", *mname = "?";
    int def = idx < o->nifaces ? o->ifaces[idx].def : -1;
    unsigned k;
    if (def >= 0 && slot < qrx_os4_ifacedefs[def].nmethods)
        mname = qrx_os4_ifacedefs[def].m[slot].name;
    if (!strcmp(iname, "dos.main") && !strcmp(mname, "Delay")) {
        if (++delays == 200 && dumped++ < 2) {
            qrx_mos_log(m, "callring: task %d polls with Delay; its last %u calls before:", m->cur, N);
            for (k = 0; k < N; k++) {
                unsigned i = (pos + k) % N, d;
                const char *in, *mn = "?";
                if (!ring[i].lr)
                    continue;
                in = ring[i].idx < o->nifaces ? o->ifaces[ring[i].idx].name : "?";
                d = ring[i].idx < o->nifaces && o->ifaces[ring[i].idx].def >= 0 ? (unsigned)o->ifaces[ring[i].idx].def : ~0u;
                if (d != ~0u && ring[i].slot < qrx_os4_ifacedefs[d].nmethods)
                    mn = qrx_os4_ifacedefs[d].m[ring[i].slot].name;
                qrx_mos_log(m, "callring: [%u] %s->%s (slot %u)(%08x, %08x) lr %08x", ring[i].task, in, mn,
                            ring[i].slot, ring[i].a1, ring[i].a2, ring[i].lr);
            }
        }
        return;
    }
    delays = 0;
    if (!strcmp(iname, "dos.main") && !strcmp(mname, "Write") && qrx_mos_valid(m, qrx_os4_arg(m, 2), 9) &&
        !memcmp(m->mem + qrx_os4_arg(m, 2), "Abnormal ", 9)) {
        qrx_mos_log(m, "callring: abort() (lr %08x), the tasks:", m->ppc.cpu.lr);
        qrx_mos_dump_tasks(m);          /* who called abort: the current task's return chain */
    }
    if (!strncmp(mname, "Mutex", 5) || !strcmp(mname, "SetMem") || !strcmp(mname, "CopyMem") ||
        !strcmp(mname, "AllocVec") || !strcmp(mname, "FreeVec") || !strcmp(mname, "GetSysTime") ||
        !strcmp(mname, "GetTimezoneAttrs") || !strcmp(mname, "IDoSuperMethodA") || !strcmp(mname, "MoveMem"))
        return;                     /* (the C library's malloc: hides the rest) */
    ring[pos].idx = idx;
    ring[pos].slot = slot;
    ring[pos].lr = m->ppc.cpu.lr;
    ring[pos].a1 = qrx_os4_arg(m, 1);
    ring[pos].a2 = qrx_os4_arg(m, 2);
    ring[pos].task = (uint32_t)m->cur;
    pos = (pos + 1) % N;
}

/* QRX_OS4_CALLSTAT: calls and host time per interface method; every 2 million calls or 20 s the
 * most frequent and the slowest (the time of a method includes what it calls) */
enum { CS_N = 4096 };
static struct { uint32_t key, n; uint64_t us; } cs_t[CS_N];

static uint64_t cs_now(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000000u + (uint64_t)tv.tv_usec;
}

static const char *cs_name(qrx_os4_t *o, uint32_t key, char *buf, size_t n)
{
    uint32_t bi = key >> 16, bs = key & 0xFFFFu, off = QRX_OS4_IFACE_DATA + bs * 4u, i;
    const char *name = NULL;
    if (bi < o->nifaces && o->ifaces[bi].def < 0)
        for (i = 0; i < QRX_OS4_NNEWLIB; i++)
            if (qrx_os4_newlib_names[i].offset == off)
                name = qrx_os4_newlib_names[i].name;
    if (!name && bi < o->nifaces && o->ifaces[bi].def >= 0 && bs < qrx_os4_ifacedefs[o->ifaces[bi].def].nmethods)
        name = qrx_os4_ifacedefs[o->ifaces[bi].def].m[bs].name;
    snprintf(buf, n, "%s slot %u %s", bi < o->nifaces ? o->ifaces[bi].name : "?", bs, name ? name : "");
    return buf;
}

static void callstat_report(qrx_mos_t *m, qrx_os4_t *o, unsigned long total)
{
    static uint8_t done[CS_N];
    char nb[160];
    unsigned k, i;
    qrx_mos_log(m, "callstat: %lu calls", total);
    for (int pass = 0; pass < 2; pass++) {
        memset(done, 0, sizeof(done));
        for (k = 0; k < 15; k++) {
            unsigned b = CS_N;
            for (i = 0; i < CS_N; i++)
                if (cs_t[i].n && !done[i] &&
                    (b == CS_N || (pass ? cs_t[i].us > cs_t[b].us : cs_t[i].n > cs_t[b].n)))
                    b = i;
            if (b == CS_N)
                break;
            done[b] = 1;
            qrx_mos_log(m, "callstat %s %9u calls %10llu us %s", pass ? "time" : "count", cs_t[b].n,
                        (unsigned long long)cs_t[b].us, cs_name(o, cs_t[b].key, nb, sizeof(nb)));
        }
    }
}

static qrx_mos_t *cs_m;
static qrx_os4_t *cs_o;
static unsigned long cs_total;

static void callstat_atexit(void)
{
    if (cs_m && cs_o)
        callstat_report(cs_m, cs_o, cs_total);
}

static int callstat(qrx_mos_t *m, qrx_os4_t *o, uint32_t idx, uint32_t slot)
{
    static uint64_t next;
    uint32_t key = idx << 16 | slot, h = (key * 2654435761u) % CS_N, k;
    int at = -1;
    for (k = 0; k < CS_N; k++, h = (h + 1) % CS_N)
        if (cs_t[h].key == key || !cs_t[h].n) {
            cs_t[h].key = key;
            cs_t[h].n++;
            at = (int)h;
            break;
        }
    if (!cs_m) {
        cs_m = m;
        cs_o = o;
        atexit(callstat_atexit);       /* (the last report: at the program's end) */
    }
    ++cs_total;
    if (!(cs_total % 2000000u) || cs_now() > next) {
        if (next)
            callstat_report(m, o, cs_total);
        next = cs_now() + 20000000u;
    }
    return at;
}

static uint32_t os4_magic_do(qrx_mos_t *m, uint32_t pc);

static uint32_t os4_magic(qrx_mos_t *m, uint32_t pc)
{
    static int stat_on = -1;
    qrx_os4_t *o = (qrx_os4_t *)m->ext;
    uint32_t idx = ((pc >> 16) & 0xFFFu) - QRX_OS4_MAGIC_FIRST, slot = (pc & 0xFFFFu) / 4u, r;
    uint64_t t0;
    int at;
    if (stat_on < 0)
        stat_on = qrx_mos_env_on("QRX_OS4_CALLSTAT");
    if (!stat_on)
        return os4_magic_do(m, pc);
    at = callstat(m, o, idx, slot);
    t0 = cs_now();
    r = os4_magic_do(m, pc);
    if (at >= 0)
        cs_t[at].us += cs_now() - t0;
    return r;
}

static uint32_t os4_magic_do(qrx_mos_t *m, uint32_t pc)
{
    qrx_os4_t *o = (qrx_os4_t *)m->ext;
    uint32_t idx = ((pc >> 16) & 0xFFFu) - QRX_OS4_MAGIC_FIRST, slot = (pc & 0xFFFFu) / 4u, r = 0;
    qrx_os4_iface_t *f;

    o->calls++;
    {
        static int ring_on = -1;
        if (ring_on < 0)
            ring_on = qrx_mos_env_on("QRX_OS4_CALLRING");
        if (ring_on)
            callring(m, o, idx, slot);
    }
    if (idx >= o->nifaces) {
        qrx_mos_stop(m, "jump into the interface window 0x%08x (lr 0x%08x)", pc, m->ppc.cpu.lr);
        return 0;
    }
    f = &o->ifaces[idx];
    if (f->def == QRX_OS4_DEF_EXECPRIVATE)
        return exec_private(m, o, slot);
    if (f->def == QRX_OS4_DEF_BOOPSI)
        return qrx_os4_boopsi_entry(m, o, slot);
    if (f->def == QRX_OS4_DEF_AFTERMAIN)
        return qrx_os4_newlib_after_main(m, o);
    if (f->def == QRX_OS4_DEF_MATH)
        return math_call(m, slot);
    if (f->def == QRX_OS4_DEF_MINIGL) {
        static uint8_t said[600];
        uint32_t r = 0;
        if (slot < 4 && own_method(m, o, f, slot == 0 ? "Obtain" : slot == 1 ? "Release" : "Expunge", &r))
            return r;
        if (slot < sizeof(said) && !said[slot]++)
            qrx_mos_log(m, "minigl.main slot %u called (lr 0x%08x): answers 0", slot, m->ppc.cpu.lr);
        return 0;
    }
    if (f->def == QRX_OS4_DEF_DYNSTART) {
        /* the libraries' init functions, then the program's _start(args, len, SysBase) with
         * the return to the exit service: a stub "lr = exit; ctr = entry; bctr" */
        uint32_t a3 = m->ppc.cpu.gpr[3], a4 = m->ppc.cpu.gpr[4], a5 = m->ppc.cpu.gpr[5], lr = m->ppc.cpu.lr;
        uint32_t stub = qrx_mos_perm(m, 32, 4), e = o->dyn_entry;
        qrx_os4_dyn_init(m, o);
        qrx_mos_wr32(m, stub, 0x3C000000u | (lr >> 16));              /* lis r0,lr@h */
        qrx_mos_wr32(m, stub + 4, 0x60000000u | (lr & 0xFFFFu));      /* ori r0,r0,lr@l */
        qrx_mos_wr32(m, stub + 8, 0x7C0803A6u);                        /* mtlr r0 */
        qrx_mos_wr32(m, stub + 12, 0x3D800000u | (e >> 16));           /* lis r12,e@h */
        qrx_mos_wr32(m, stub + 16, 0x618C0000u | (e & 0xFFFFu));       /* ori r12,r12,e@l */
        qrx_mos_wr32(m, stub + 20, 0x7D8903A6u);                       /* mtctr r12 */
        qrx_mos_wr32(m, stub + 24, 0x4E800420u);                       /* bctr */
        m->ppc.cpu.gpr[4] = a4;
        m->ppc.cpu.gpr[5] = a5;
        m->ppc.cpu.lr = stub;
        return a3;
    }
    if (f->def == QRX_OS4_DEF_PTHREADS || f->def == QRX_OS4_DEF_PTSCHED) {
        if (slot < 4 && own_method(m, o, f, slot == 0 ? "Obtain" : slot == 1 ? "Release" : "Expunge", &r))
            return r;
        return qrx_os4_pthreads_method(m, o, f->def == QRX_OS4_DEF_PTSCHED, slot,
                                       f->def == QRX_OS4_DEF_PTHREADS && 100u < f->nslots ?
                                       qrx_mos_rd32(m, f->guest + QRX_OS4_IFACE_DATA + 4u * 100u) : 0);
    }
    if (f->def == QRX_OS4_DEF_AHI) {
        if (slot < 4 && own_method(m, o, f, slot == 0 ? "Obtain" : slot == 1 ? "Release" : "Expunge", &r))
            return r;
        return ahi_method(m, slot);
    }
    if (f->def == QRX_OS4_DEF_MESA) {
        if (slot < 4 && own_method(m, o, f, slot == 0 ? "Obtain" : slot == 1 ? "Release" : "Expunge", &r))
            return r;
        return qrx_os4_mesa_method(m, f->guest, slot);
    }
    if (f->def == QRX_OS4_DEF_MUI) {
        if (slot < 4 && own_method(m, o, f, slot == 0 ? "Obtain" : slot == 1 ? "Release" : "Expunge", &r))
            return r;
#ifdef __AROS__
        if (qrx_mos_find_lib(m, "muimaster.library", 0))
            return qrx_os4_mui_bridge(m, o, slot);
#endif
        return qrx_os4_mui_method(m, o, slot);
    }
    if (f->def < 0) {                           /* newlib.library: the C library */
        uint32_t off = QRX_OS4_IFACE_DATA + slot * 4u;
        const char *name = newlib_name(off);
        int handled = 0;
        if (slot < 4 && own_method(m, o, f, slot == 0 ? "Obtain" : slot == 1 ? "Release" : "Expunge", &r))
            return r;
        r = qrx_os4_newlib_call(m, o, off, name ? name : "?", &handled);
        if (!handled) {
            o->unknown++;
            qrx_mos_log(m, "newlib %s (offset %u) not implemented (r3=%08x r4=%08x r5=%08x) from 0x%08x",
                        name ? name : "?", off, qrx_os4_arg(m, 0), qrx_os4_arg(m, 1), qrx_os4_arg(m, 2), m->ppc.cpu.lr);
        }
        return r;
    }
    if (slot >= f->nslots) {
        qrx_mos_stop(m, "%s: method slot %u beyond the interface (lr 0x%08x)", f->name, slot, m->ppc.cpu.lr);
        return 0;
    }
    return dispatch(m, o, f, slot);
}

/* IAHI without sound output (ahi.device is silent in QRXMorphOS, see is_ahi_write): audio
 * control structures are handed out and the calls succeed, no player or sound hooks run. */
static uint32_t ahi_method(qrx_mos_t *m, uint32_t slot)
{
    static const char *const names[] = {
        "Obtain", "Release", "Expunge", "Clone", "AHI_AllocAudioA", "AHI_AllocAudio", "AHI_FreeAudio",
        "AHI_KillAudio", "AHI_ControlAudioA", "AHI_ControlAudio", "AHI_SetVol", "AHI_SetFreq", "AHI_SetSound",
        "AHI_SetEffect", "AHI_LoadSound", "AHI_UnloadSound", "AHI_NextAudioID", "AHI_GetAudioAttrsA",
        "AHI_GetAudioAttrs", "AHI_BestAudioIDA", "AHI_BestAudioID", "AHI_AllocAudioRequestA",
        "AHI_AllocAudioRequest", "AHI_AudioRequestA", "AHI_AudioRequest", "AHI_FreeAudioRequest", "AHI_PlayA",
        "AHI_Play", "AHI_SampleFrameSize", "AHI_AddAudioMode", "AHI_RemoveAudioMode", "AHI_LoadModeFile" };
    const char *n = slot < sizeof(names) / sizeof(names[0]) ? names[slot] : "?";
    if (m->trace)
        qrx_mos_log(m, "ahi.main->%s(%08x, %08x, %08x)", n, qrx_os4_arg(m, 1), qrx_os4_arg(m, 2), qrx_os4_arg(m, 3));
    switch (slot) {
    case 4: case 5: {                            /* AHI_AllocAudio: struct AHIAudioCtrl, ahiac_UserData at 0 */
        uint32_t tags = slot == 5 ? qrx_os4_varargs(m) : qrx_os4_arg(m, 1);
        uint32_t c = qrx_mos_alloc(m, 64, MEMF_CLEAR);
        if (c && tags)
            qrx_mos_wr32(m, c, qrx_os4_tag_value(m, tags, 0x8008000Au, 0));   /* AHIA_UserData */
        return c;
    }
    case 6: case 7:                              /* AHI_FreeAudio, AHI_KillAudio */
        if (slot == 6 && qrx_os4_arg(m, 1) && qrx_mos_alloc_size(m, qrx_os4_arg(m, 1)))
            qrx_mos_dealloc(m, qrx_os4_arg(m, 1));
        return 0;
    case 16:                                     /* AHI_NextAudioID: one mode */
        return qrx_os4_arg(m, 1) == 0xFFFFFFFFu ? 0x00020004u : 0xFFFFFFFFu;
    case 17: case 18: {                          /* AHI_GetAudioAttrs(id, ctrl, tags) */
        uint32_t tags = slot == 18 ? qrx_os4_varargs(m) : qrx_os4_arg(m, 3), g = 0;
        while (tags && g++ < 64) {
            uint32_t t = qrx_mos_rd32(m, tags), p = qrx_mos_rd32(m, tags + 4);
            if (t == 0)
                break;
            if (t == 2) { tags = p; continue; }
            if (p && t != 1 && t != 3 && t != 4 && t != 0x8008002Bu)   /* (not AHIDB_Name: a buffer) */
                qrx_mos_wr32(m, p, 0);
            tags += 8;
        }
        return 1;
    }
    case 19: case 20:                            /* AHI_BestAudioID */
        return 0x00020004u;
    case 28: {                                   /* AHI_SampleFrameSize(type) */
        static const uint8_t frame[16] = { 1, 2, 2, 4, 0, 0, 0, 0, 4, 0, 8 };
        uint32_t t = qrx_os4_arg(m, 1);
        return t < 16 ? frame[t] : 0;
    }
    case 21: case 22: case 23: case 24:          /* audio mode requesters: none */
        return 0;
    default:                                     /* AHIE_OK */
        return 0;
    }
}

/* The method of the same interface named name, -1 none. */
static int find_method(const qrx_os4_iface_t *f, const char *name)
{
    const qrx_os4_ifacedef_t *d = &qrx_os4_ifacedefs[f->def];
    unsigned i;
    for (i = 0; i < d->nmethods; i++)
        if (!strcmp(d->m[i].name, name))
            return (int)i;
    return -1;
}

/* A variable-argument method (OpenWindowTags, NewObject, EasyRequest, Printf) through its
 * fixed-argument sibling (OpenWindowTagList, NewObjectA, EasyRequestArgs, VPrintf): the
 * arguments after the fixed ones become a tag list or an argument array. 1 if done. */
static int varargs_method(qrx_mos_t *m, qrx_os4_t *o, qrx_os4_iface_t *f, const qrx_os4_method_t *me,
                          uint32_t *r)
{
    static const char *const tagsuffix[][2] = { { "Tags", "TagList" }, { "Tags", "A" }, { "", "A" },
                                                { "", "TagList" }, { "Tags", "" } };
    static const char *const argsuffix[][2] = { { "", "Args" }, { "", "A" } };
    char nm[96];
    size_t len = strlen(me->name);
    unsigned fixed = me->nargs, k;
    int sib = -1, tags = 1;
    uint32_t list, save;

    if (fixed > 6)
        return 0;
    for (k = 0; sib < 0 && k < sizeof(tagsuffix) / sizeof(tagsuffix[0]); k++) {
        size_t sl = strlen(tagsuffix[k][0]);
        if (len < sl || strcmp(me->name + len - sl, tagsuffix[k][0]))
            continue;
        snprintf(nm, sizeof(nm), "%.*s%s", (int)(len - sl), me->name, tagsuffix[k][1]);
        if (strcmp(nm, me->name))
            sib = find_method(f, nm);
    }
    /* format functions: Printf -> VPrintf, EasyRequest -> EasyRequestArgs */
    if (sib < 0 || qrx_os4_ifacedefs[f->def].m[sib].nargs != fixed + 1u) {
        sib = -1;
        snprintf(nm, sizeof(nm), "V%s", me->name);
        sib = find_method(f, nm);
        for (k = 0; sib < 0 && k < sizeof(argsuffix) / sizeof(argsuffix[0]); k++) {
            snprintf(nm, sizeof(nm), "%s%s", me->name, argsuffix[k][1]);
            sib = find_method(f, nm);
        }
        tags = 0;
    }
    if (sib < 0 || qrx_os4_ifacedefs[f->def].m[sib].nargs != fixed + 1u ||
        qrx_os4_ifacedefs[f->def].m[sib].varargs)
        return 0;
    if (strstr(me->name, "Method"))
        tags = 0;                       /* DoMethod and friends: the arguments are the message */
    /* linearvarargs: the variable arguments (tags, format arguments, a method's message) are
     * one array in the caller's parameter area already */
    (void)tags;   /* kept: which sibling was found */
    list = qrx_os4_varargs(m);
    save = m->ppc.cpu.gpr[4 + fixed];
    m->ppc.cpu.gpr[4 + fixed] = list;
    *r = dispatch(m, o, f, (uint32_t)sib);
    m->ppc.cpu.gpr[4 + fixed] = save;
    return 1;
}


/* bsdsocket.library's classic vectors and registers (AmiTCP/Roadshow bsdsocket.fd): the SDK's
 * socket.xml names no 68k slots and AROS has no complete .conf, so ISocket methods find
 * QRXMorphOS' bsdsocket functions through this table. Registers: 0-7 D0-D7, 8-14 A0-A6. */
static const struct { const char *name; int16_t lvo; uint8_t n; uint8_t regs[6]; } bsd_vecs[] = {
    { "socket", -30, 3, { 0, 1, 2 } }, { "bind", -36, 3, { 0, 8, 1 } }, { "listen", -42, 2, { 0, 1 } },
    { "accept", -48, 3, { 0, 8, 9 } }, { "connect", -54, 3, { 0, 8, 1 } },
    { "sendto", -60, 6, { 0, 8, 1, 2, 9, 3 } }, { "send", -66, 4, { 0, 8, 1, 2 } },
    { "recvfrom", -72, 6, { 0, 8, 1, 2, 9, 10 } }, { "recv", -78, 4, { 0, 8, 1, 2 } },
    { "shutdown", -84, 2, { 0, 1 } }, { "setsockopt", -90, 5, { 0, 1, 2, 8, 3 } },
    { "getsockopt", -96, 5, { 0, 1, 2, 8, 9 } }, { "getsockname", -102, 3, { 0, 8, 9 } },
    { "getpeername", -108, 3, { 0, 8, 9 } }, { "IoctlSocket", -114, 3, { 0, 1, 8 } },
    { "CloseSocket", -120, 1, { 0 } }, { "WaitSelect", -126, 6, { 0, 8, 9, 10, 11, 1 } },
    { "SetSocketSignals", -132, 3, { 0, 1, 2 } }, { "getdtablesize", -138, 0, { 0 } },
    { "ObtainSocket", -144, 4, { 0, 1, 2, 3 } }, { "ReleaseSocket", -150, 2, { 0, 1 } },
    { "ReleaseCopyOfSocket", -156, 2, { 0, 1 } }, { "Errno", -162, 0, { 0 } },
    { "SetErrnoPtr", -168, 2, { 8, 0 } }, { "Inet_NtoA", -174, 1, { 0 } }, { "inet_addr", -180, 1, { 8 } },
    { "Inet_LnaOf", -186, 1, { 0 } }, { "Inet_NetOf", -192, 1, { 0 } }, { "Inet_MakeAddr", -198, 2, { 0, 1 } },
    { "inet_network", -204, 1, { 8 } }, { "gethostbyname", -210, 1, { 8 } },
    { "gethostbyaddr", -216, 3, { 8, 0, 1 } }, { "getnetbyname", -222, 1, { 8 } },
    { "getnetbyaddr", -228, 2, { 0, 1 } }, { "getservbyname", -234, 2, { 8, 9 } },
    { "getservbyport", -240, 2, { 0, 8 } }, { "getprotobyname", -246, 1, { 8 } },
    { "getprotobynumber", -252, 1, { 0 } }, { "vsyslog", -258, 3, { 0, 8, 9 } },
    { "Dup2Socket", -264, 2, { 0, 1 } }, { "sendmsg", -270, 3, { 0, 8, 1 } }, { "recvmsg", -276, 3, { 0, 8, 1 } },
    { "gethostname", -282, 2, { 8, 0 } }, { "gethostid", -288, 0, { 0 } },
    { "SocketBaseTagList", -294, 1, { 8 } }, { "GetSocketEvents", -300, 1, { 8 } },
};

/* the classic vector of method name in library openname, from tables the generator lacks */
static int classic_vector(const char *openname, const char *name, int32_t *lvo, const uint8_t **regs, unsigned *n)
{
    unsigned i;
    if (!openname || strcmp(openname, "bsdsocket.library"))
        return 0;
    for (i = 0; i < sizeof(bsd_vecs) / sizeof(bsd_vecs[0]); i++)
        if (!strcmp(bsd_vecs[i].name, name)) {
            *lvo = bsd_vecs[i].lvo;
            *regs = bsd_vecs[i].regs;
            *n = bsd_vecs[i].n;
            return 1;
        }
    return 0;
}

/* a bsdsocket function by name with its arguments in the order of the C call (newlib's socket
 * functions); *found 0 when the name is not one */
uint32_t qrx_os4_bsd_call(qrx_mos_t *m, const char *name, const uint32_t *args, int *found)
{
    uint32_t d[8], a[6];
    unsigned i, k;
    *found = 0;
    for (i = 0; i < sizeof(bsd_vecs) / sizeof(bsd_vecs[0]); i++)
        if (!strcmp(bsd_vecs[i].name, name))
            break;
    if (i == sizeof(bsd_vecs) / sizeof(bsd_vecs[0]) || mos_lib_index(m, "bsdsocket.library") < 0)
        return 0xFFFFFFFFu;
    *found = 1;
    for (k = 0; k < 8; k++) d[k] = 0xFFFFFFFFu;
    for (k = 0; k < 6; k++) a[k] = 0xFFFFFFFFu;
    for (k = 0; k < bsd_vecs[i].n; k++) {
        uint8_t r = bsd_vecs[i].regs[k];
        if (r < 8)
            d[r] = args[k];
        else
            a[r - 8] = args[k];
    }
    return qrx_os4_mos_call(m, "bsdsocket.library", bsd_vecs[i].lvo, d, a);
}

static uint32_t dispatch(qrx_mos_t *m, qrx_os4_t *o, qrx_os4_iface_t *f, uint32_t slot)
{
    const qrx_os4_method_t *me = &qrx_os4_ifacedefs[f->def].m[slot];
    uint32_t r = 0;
    if (m->trace)
        qrx_mos_log(m, "%s->%s(%08x, %08x, %08x, %08x)", f->name, me->name, qrx_os4_arg(m, 1), qrx_os4_arg(m, 2),
                    qrx_os4_arg(m, 3), qrx_os4_arg(m, 4));
    if (own_method(m, o, f, me->name, &r))
        return r;
    if (me->lvo && f->mos_lib >= 0 && !me->varargs) {
        unsigned i;
        int32_t lvo = me->lvo;
        for (i = 0; i < me->nargs && i < 12; i++) {
            uint8_t reg = me->regs[i];
            if (reg < 8)
                qrx_mos_setreg(m, QRX_MOS_EH_D(reg), qrx_os4_arg(m, 1 + i));
            else if (reg < 15)
                qrx_mos_setreg(m, QRX_MOS_EH_A(reg - 8), qrx_os4_arg(m, 1 + i));
        }
        qrx_mos_setreg(m, QRX_MOS_EH_A(6), m->libs[f->mos_lib].base);
        return qrx_mos_lib_call(m, (uint32_t)f->mos_lib, lvo);
    }
    if (!me->lvo && f->mos_lib >= 0 && !me->varargs) {
        int32_t lvo;
        const uint8_t *regs;
        unsigned n, i;
        if (classic_vector(qrx_os4_ifacedefs[f->def].openname, me->name, &lvo, &regs, &n)) {
            for (i = 0; i < n; i++) {
                if (regs[i] < 8)
                    qrx_mos_setreg(m, QRX_MOS_EH_D(regs[i]), qrx_os4_arg(m, 1 + i));
                else
                    qrx_mos_setreg(m, QRX_MOS_EH_A(regs[i] - 8), qrx_os4_arg(m, 1 + i));
            }
            qrx_mos_setreg(m, QRX_MOS_EH_A(6), m->libs[f->mos_lib].base);
            if (m->trace && !strcmp(me->name, "connect") && qrx_mos_valid(m, qrx_os4_arg(m, 2), 8)) {
                uint32_t sa = qrx_os4_arg(m, 2);       /* sockaddr_in: len, family, port, address */
                qrx_mos_log(m, "connect to %u.%u.%u.%u port %u", qrx_mos_rd8(m, sa + 4), qrx_mos_rd8(m, sa + 5),
                            qrx_mos_rd8(m, sa + 6), qrx_mos_rd8(m, sa + 7), qrx_mos_rd16(m, sa + 2));
            }
            return qrx_mos_lib_call(m, (uint32_t)f->mos_lib, lvo);
        }
    }
    if (me->varargs && varargs_method(m, o, f, me, &r))
        return r;
    o->unknown++;
    qrx_mos_log(m, "%s->%s not implemented (r4=%08x r5=%08x r6=%08x) from 0x%08x", f->name, me->name,
                qrx_os4_arg(m, 1), qrx_os4_arg(m, 2), qrx_os4_arg(m, 3), m->ppc.cpu.lr);
    return 0;
}

