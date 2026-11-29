/*
 * QRXOS4: the AmigaOS 4 loader and interface dispatch (see qrx_os4.h).
 */
#include "qrx_os4.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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
#define QRX_OS4_DEF_EXECPRIVATE (-2)   /* read by the startup code of 2009's newlib */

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
static uint32_t os4_magic(qrx_mos_t *m, uint32_t pc);
static uint32_t dispatch(qrx_mos_t *m, qrx_os4_t *o, qrx_os4_iface_t *f, uint32_t slot);

qrx_mos_status_t qrx_os4_load(qrx_mos_t *m, qrx_os4_t *o, const uint8_t *d, uint32_t size)
{
    uint32_t phoff, phnum, phentsize, shoff, shnum, shentsize, i, lo = 0xFFFFFFFFu, hi = 0, raw;

    memset(o, 0, sizeof(*o));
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
    raw = qrx_mos_alloc(m, hi - lo + 64u, MEMF_CLEAR);
    if (!raw)
        return fail(m, QRX_MOS_ERR_MEMORY, "no memory for the %u-byte image", hi - lo);
    o->image = (raw + 31u) & ~31u;
    o->image_size = hi - lo;
    o->delta = o->image - lo;
    for (i = 0; i < phnum; i++) {
        const uint8_t *ph = d + phoff + i * phentsize;
        uint32_t off = be32(ph + 4), va = be32(ph + 8), fsz = be32(ph + 16);
        if (be32(ph) != 1)
            continue;
        if ((uint64_t)off + fsz > size)
            return fail(m, QRX_MOS_ERR_FORMAT, "segment outside the file");
        qrx_mos_put(m, va + o->delta, d + off, fsz);
    }

    /* Symbols: _SDA_BASE_ for r13. */
    m->sda_base = 0;
    for (i = 0; i < shnum; i++) {
        const uint8_t *sh = d + shoff + i * shentsize;
        if (be32(sh + 4) == 2 /* SHT_SYMTAB */) {
            const uint8_t *strsh = d + shoff + be32(sh + 24) * shentsize;
            uint32_t n = be32(sh + 20) / 16, k;
            for (k = 0; k < n; k++) {
                const uint8_t *s = d + be32(sh + 16) + k * 16;
                uint32_t nm = be32(strsh + 16) + be32(s);
                if (nm < size && !strcmp((const char *)d + nm, "_SDA_BASE_"))
                    m->sda_base = be32(s + 4) + o->delta;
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
                o->ctors = be32(sh + 12) + o->delta;
            else if (!strcmp((const char *)d + nm, ".dtors"))
                o->dtors = be32(sh + 12) + o->delta;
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
        for (k = 0; k < n; k++) {
            const uint8_t *r = d + be32(sh + 16) + k * 12;
            uint32_t where = be32(r) + o->delta, info = be32(r + 4), add = be32(r + 8);
            uint32_t type = info & 0xFF, symi = info >> 8;
            const uint8_t *sym = d + be32(symsh + 16) + symi * 16;
            uint16_t shndx = be16(sym + 14);
            uint32_t v;
            if (shndx == 0 && symi != 0)
                return fail(m, QRX_MOS_ERR_UNDEFINED, "undefined symbol in relocation %u of %s", k, "image");
            v = be32(sym + 4) + add + (shndx == 0xFFF1 ? 0u : o->delta);
            if (!qrx_mos_valid(m, where, 4))
                return fail(m, QRX_MOS_ERR_RELOC, "relocation outside the image at 0x%08x", where);
            switch (type) {
            case 0:  /* NONE */
            case 10: /* REL24 */
            case 11: /* REL14 */
            case 26: /* REL32 */
            case 32: /* SDAREL16 */
            case 109: /* EMB_SDA21 */
                break;  /* relative: the whole image moves */
            case 1:  qrx_mos_wr32(m, where, v); break;                               /* ADDR32 */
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
    m->entry = be32(d + 24) + o->delta;
    m->ext = o;
    m->ext_magic = os4_magic;
    setup_interfaces(m, o);
    return QRX_MOS_OK;
}

/* -------------------------------------------------------------- interfaces */

static int find_def(const char *openname, const char *iface)
{
    uint32_t i;
    for (i = 0; i < QRX_OS4_NIFACEDEFS; i++)
        if (!strcmp(qrx_os4_ifacedefs[i].openname, openname) && !strcmp(qrx_os4_ifacedefs[i].iface, iface))
            return (int)i;
    return -1;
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

/* A library base for libraries QRXMorphOS does not have (newlib.library, others with an SDK
 * interface): enough for GetInterface and the version checks of startup code. */
static uint32_t fake_library(qrx_mos_t *m, const char *name, uint16_t version)
{
    uint32_t b = qrx_mos_perm(m, 128, 16), n = qrx_mos_perm_str(m, name);
    qrx_mos_wr8(m, b + 8, 9);
    qrx_mos_wr32(m, b + 10, n);
    qrx_mos_wr16(m, b + 20, version);
    qrx_mos_wr16(m, b + 22, 0);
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

static uint32_t lib_by_name(qrx_mos_t *m, qrx_os4_t *o, const char *name, uint32_t version)
{
    uint32_t b;
    char want[96];
    const char *p = strrchr(name, '/'), *q = strrchr(name, ':');
    if (q && (!p || q > p))
        p = q;
    snprintf(want, sizeof(want), "%s", p ? p + 1 : name);
    if (!strcmp(want, "newlib.library")) {
        if (!o->newlib_base)
            o->newlib_base = fake_library(m, "newlib.library", 53);
        return o->newlib_base;
    }
    b = qrx_mos_find_lib(m, want, version);
    if (b)
        return b;
    if (find_def(want, "main") >= 0) {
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
    if (base == o->newlib_base && o->newlib_base) {
        if (strcmp(iname, "main"))
            return 0;
        return make_iface(m, o, -1, base, (uint16_t)newlib_nslots(), "newlib.main");
    }
    lib_name_of(m, base, lname, sizeof(lname));
    def = find_def(lname, iname);
    if (def < 0) {
        qrx_mos_log(m, "GetInterface(%s, \"%s\"): unknown interface", lname, iname);
        return 0;
    }
    {
        char *full = (char *)malloc(strlen(lname) + strlen(iname) + 2);
        uint32_t g;
        sprintf(full, "%s.%s", qrx_os4_ifacedefs[def].lib, iname);
        g = make_iface(m, o, def, base, qrx_os4_ifacedefs[def].nmethods, full);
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

#define AVT_Type 0x80000064u   /* tags of AllocVecTags (exec/exectags.h) */
#define AVT_Contiguous 0x80000065u
#define AVT_Lock 0x80000066u
#define AVT_Alignment 0x80000067u
#define AVT_PhysicalAlignment 0x80000068u
#define AVT_ClearWithValue 0x80000069u

/* Exec and other methods QRXOS4 handles itself, before the classic slots. */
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
    if (qrx_os4_gfx_method(m, o, lib, name, r))
        return 1;
    if (!strcmp(lib, "dos"))
        return qrx_os4_dos_method(m, o, name, r);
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
        uint32_t tags = !strcmp(name, "AllocVecTags") ? qrx_os4_tags(m, 2) : qrx_os4_arg(m, 2);
        uint32_t size = qrx_os4_arg(m, 1), fill = qrx_os4_tag_value(m, tags, AVT_ClearWithValue, 0x100u);
        uint32_t align = qrx_os4_tag_value(m, tags, AVT_Alignment, 0);
        uint32_t p;
        if (!strcmp(name, "AllocVecTags") && tags)
            qrx_mos_dealloc(m, tags);
        p = qrx_mos_alloc(m, size + (align > 8 ? align : 0), fill == 0 ? MEMF_CLEAR : 0);
        if (p && fill < 0x100u && fill)
            memset(m->mem + p, (int)fill, size);
        if (p && align > 8) {
            /* aligned blocks are not freed again (FreeVec of an inner pointer would fail) */
            p = (p + align - 1u) & ~(align - 1u);
        }
        *r = p;
        return 1;
    }
    if (!strcmp(name, "FreeVec")) {
        if (qrx_os4_arg(m, 1) && qrx_mos_alloc_size(m, qrx_os4_arg(m, 1)))
            qrx_mos_dealloc(m, qrx_os4_arg(m, 1));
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
        *r = (a >= o->image && a < o->image + o->image_size) || a >= QRX_MOS_MAGIC_BASE;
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

static uint32_t os4_magic(qrx_mos_t *m, uint32_t pc)
{
    qrx_os4_t *o = (qrx_os4_t *)m->ext;
    uint32_t idx = ((pc >> 16) & 0xFFFu) - QRX_OS4_MAGIC_FIRST, slot = (pc & 0xFFFFu) / 4u, r = 0;
    qrx_os4_iface_t *f;

    o->calls++;
    if (idx >= o->nifaces) {
        qrx_mos_stop(m, "jump into the interface window 0x%08x (lr 0x%08x)", pc, m->ppc.cpu.lr);
        return 0;
    }
    f = &o->ifaces[idx];
    if (f->def == QRX_OS4_DEF_EXECPRIVATE)
        return exec_private(m, o, slot);
    if (f->def < 0) {                           /* newlib.library: the C library */
        uint32_t off = QRX_OS4_IFACE_DATA + slot * 4u, i;
        const char *name = NULL;
        int handled = 0;
        for (i = 0; i < QRX_OS4_NNEWLIB; i++)
            if (qrx_os4_newlib_names[i].offset == off)
                name = qrx_os4_newlib_names[i].name;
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
    if (me->varargs && varargs_method(m, o, f, me, &r))
        return r;
    o->unknown++;
    qrx_mos_log(m, "%s->%s not implemented (r4=%08x r5=%08x r6=%08x) from 0x%08x", f->name, me->name,
                qrx_os4_arg(m, 1), qrx_os4_arg(m, 2), qrx_os4_arg(m, 3), m->ppc.cpu.lr);
    return 0;
}

