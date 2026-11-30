/*
 * QRXOS4: dynamically linked AmigaOS 4 programs (PT_INTERP /usr/lib/ld.so.1) and their shared
 * objects (.so), linked here as AmigaOS 4's elf.library does.
 *
 * The program goes to its link address (it has no relocations for its own absolute addresses),
 * every shared object anywhere. DT_NEEDED names are looked for in PROGDIR:, PROGDIR:SObjs/,
 * SObjs: and SYS:SObjs/ (with and without a ".1"-style version suffix). Symbols are looked up in
 * load order (the program, then its libraries breadth first) through the ELF hash tables;
 * R_PPC_COPY skips the program itself. A symbol nobody defines is logged once and bound to a
 * "return 0" stub; a library that is not there is logged and left out.
 *
 * PLT: with DT_PPC_GOT the PLT is a table of addresses (secure PLT) and a JMP_SLOT stores the
 * address; else (BSS PLT) the entry becomes a branch, through a trampoline next to the object
 * when the target is out of reach.
 */
#include "qrx_os4.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEMF_CLEAR (1u << 16)
#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }

typedef struct {
    char name[64];
    uint32_t bias;                  /* guest address - link address */
    uint32_t lo, hi;                /* guest range */
    uint32_t symtab, strtab, hash, nchain;
    uint32_t rela, relasz, jmprel, pltrelsz;
    uint32_t init, fini, init_array, init_arraysz;
    int secure_plt;
    uint32_t tramp, ntramp, maxtramp;   /* trampolines for far PLT branches */
    uint32_t needed[32];            /* string offsets */
    unsigned nneeded;
    int is_exe;
} dso_t;

#define MAX_DSO 32
static dso_t dsos[MAX_DSO];
static unsigned ndso;

static uint32_t elf_hash(const char *s)
{
    uint32_t h = 0, g;
    while (*s) {
        h = (h << 4) + (uint8_t)*s++;
        g = h & 0xF0000000u;
        if (g)
            h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

/* The defined symbol name in d (its value relocated), 0 if d has none. */
static int dso_lookup(qrx_mos_t *m, dso_t *d, const char *name, uint32_t *value, uint32_t *size)
{
    uint32_t nbucket, idx;
    char nm[256];
    if (!d->hash || !d->symtab || !d->strtab)
        return 0;
    nbucket = RD32(d->hash);
    if (!nbucket)
        return 0;
    idx = RD32(d->hash + 8u + 4u * (elf_hash(name) % nbucket));
    while (idx && idx < d->nchain) {
        uint32_t sym = d->symtab + 16u * idx;
        uint16_t shndx = qrx_mos_rd16(m, sym + 14);
        qrx_mos_str(m, d->strtab + RD32(sym), nm, sizeof(nm));
        if (shndx != 0 && !strcmp(nm, name)) {
            *value = RD32(sym + 4) + (shndx == 0xFFF1u ? 0u : d->bias);
            if (size)
                *size = RD32(sym + 8);
            return 1;
        }
        idx = RD32(d->hash + 8u + 4u * nbucket + 4u * idx);
    }
    return 0;
}

static int global_lookup(qrx_mos_t *m, const char *name, int skip_exe, uint32_t *value, uint32_t *size)
{
    unsigned i;
    for (i = 0; i < ndso; i++) {
        if (skip_exe && dsos[i].is_exe)
            continue;
        if (dso_lookup(m, &dsos[i], name, value, size))
            return 1;
    }
    return 0;
}

/* Loads one ELF (the program at its link address, a shared object anywhere) and reads its
 * dynamic section. */
static int load_one(qrx_mos_t *m, const uint8_t *d, uint32_t size, const char *name, int is_exe)
{
    uint32_t phoff = be32(d + 28), i, lo = 0xFFFFFFFFu, hi = 0, dyn = 0, mem, ntramp = 0;
    uint16_t phnum = be16(d + 44), phent = be16(d + 42);
    dso_t *x;
    if (ndso >= MAX_DSO || (uint64_t)phoff + (uint64_t)phnum * phent > size)
        return -1;
    for (i = 0; i < phnum; i++) {
        const uint8_t *ph = d + phoff + i * phent;
        if (be32(ph) == 1) {
            if (be32(ph + 8) < lo)
                lo = be32(ph + 8);
            if (be32(ph + 8) + be32(ph + 20) > hi)
                hi = be32(ph + 8) + be32(ph + 20);
        } else if (be32(ph) == 2) {
            dyn = be32(ph + 8);
        }
    }
    if (hi <= lo)
        return -1;
    x = &dsos[ndso];
    memset(x, 0, sizeof(*x));
    snprintf(x->name, sizeof(x->name), "%s", name);
    x->is_exe = is_exe;
    if (is_exe) {
        uint32_t a = lo & ~15u;
        mem = qrx_mos_alloc_abs(m, a, hi - a);
        if (!mem) {
            qrx_mos_log(m, "%s: its link address 0x%08x-0x%08x is not free here", name, lo, hi);
            return -1;
        }
        x->bias = 0;
    } else {
        /* room for far-branch trampolines after the image (16 bytes each) */
        ntramp = 4096;
        mem = qrx_mos_alloc(m, hi - lo + 64u + 16u * ntramp, MEMF_CLEAR);
        if (!mem)
            return -1;
        mem = (mem + 63u) & ~63u;
        x->bias = mem - lo;
        x->tramp = (mem + (hi - lo) + 15u) & ~15u;
        x->maxtramp = ntramp;
    }
    x->lo = lo + x->bias;
    x->hi = hi + x->bias;
    for (i = 0; i < phnum; i++) {
        const uint8_t *ph = d + phoff + i * phent;
        if (be32(ph) != 1)
            continue;
        if ((uint64_t)be32(ph + 4) + be32(ph + 16) > size)
            return -1;
        qrx_mos_put(m, be32(ph + 8) + x->bias, d + be32(ph + 4), be32(ph + 16));
    }
    if (dyn) {
        uint32_t a = dyn + x->bias;
        for (i = 0; i < 512; i++, a += 8u) {
            uint32_t tag = RD32(a), val = RD32(a + 4);
            if (tag == 0)
                break;
            switch (tag) {
            case 1:  if (x->nneeded < 32) x->needed[x->nneeded++] = val; break;   /* DT_NEEDED */
            case 2:  x->pltrelsz = val; break;
            case 4:  x->hash = val + x->bias; break;
            case 5:  x->strtab = val + x->bias; break;
            case 6:  x->symtab = val + x->bias; break;
            case 7:  x->rela = val + x->bias; break;
            case 8:  x->relasz = val; break;
            case 12: x->init = val + x->bias; break;
            case 13: x->fini = val + x->bias; break;
            case 23: x->jmprel = val + x->bias; break;
            case 25: x->init_array = val + x->bias; break;
            case 27: x->init_arraysz = val; break;
            case 0x70000000u: x->secure_plt = 1; break;                         /* DT_PPC_GOT */
            default: break;
            }
        }
        if (x->hash)
            x->nchain = RD32(x->hash + 4);
    }
    ndso++;
    qrx_mos_log(m, "linked %s at 0x%08x-0x%08x", name, x->lo, x->hi);
    return (int)(ndso - 1u);
}

/* The file of a DT_NEEDED name: PROGDIR:, PROGDIR:SObjs/, SObjs:, SYS:SObjs/; also without a
 * version suffix (libz.so for libz.so.1 and the other way round). */
static uint8_t *find_needed(qrx_mos_t *m, const char *name, uint32_t *len)
{
    static const char *const where[] = { "PROGDIR:%s", "PROGDIR:SObjs/%s", "SObjs:%s", "SYS:SObjs/%s",
                                         "LIBS:%s" };
    char path[256], alt[128];
    unsigned i, k;
    uint8_t *data;
    snprintf(alt, sizeof(alt), "%s", name);
    {
        char *so = strstr(alt, ".so");
        if (so && so[3] == '.')
            so[3] = 0;                       /* libz.so.1 -> libz.so */
        else if (so && !so[3])
            strcat(alt, ".1");               /* libz.so -> libz.so.1 */
    }
    for (k = 0; k < 2; k++)
        for (i = 0; i < sizeof(where) / sizeof(where[0]); i++) {
            snprintf(path, sizeof(path), where[i], k ? alt : name);
            data = qrx_os4_read_all(m, path, len);
            if (data)
                return data;
        }
    return NULL;
}

static void put_branch(qrx_mos_t *m, dso_t *x, uint32_t at, uint32_t target)
{
    int32_t off = (int32_t)(target - at);
    if (off >= -0x2000000 && off < 0x2000000) {
        WR32(at, 0x48000000u | ((uint32_t)off & 0x03FFFFFCu));          /* b target */
        return;
    }
    if (x->tramp && x->ntramp < x->maxtramp) {
        uint32_t t = x->tramp + 16u * x->ntramp++;
        WR32(t, 0x3D800000u | (target >> 16));                         /* lis r12,hi */
        WR32(t + 4, 0x618C0000u | (target & 0xFFFFu));                 /* ori r12,r12,lo */
        WR32(t + 8, 0x7D8903A6u);                                       /* mtctr r12 */
        WR32(t + 12, 0x4E800420u);                                      /* bctr */
        off = (int32_t)(t - at);
        if (off >= -0x2000000 && off < 0x2000000) {
            WR32(at, 0x48000000u | ((uint32_t)off & 0x03FFFFFCu));
            return;
        }
    }
    qrx_mos_log(m, "%s: PLT branch from 0x%08x to 0x%08x is out of reach", x->name, at, target);
}

static int relocate(qrx_mos_t *m, dso_t *x, uint32_t rela, uint32_t n)
{
    uint32_t k;
    char nm[256];
    for (k = 0; k < n; k++) {
        uint32_t r = rela + 12u * k, where = RD32(r) + x->bias, info = RD32(r + 4), add = RD32(r + 8);
        uint32_t type = info & 0xFFu, symi = info >> 8, s = 0, ssize = 0, v;
        if (type == 0)
            continue;
        if (symi) {
            uint32_t sym = x->symtab + 16u * symi;
            uint16_t shndx = qrx_mos_rd16(m, sym + 14);
            uint8_t bind = qrx_mos_rd8(m, sym + 12) >> 4;
            qrx_mos_str(m, x->strtab + RD32(sym), nm, sizeof(nm));
            if (type != 19 && shndx != 0 && !x->is_exe && bind == 0) {
                s = RD32(sym + 4) + (shndx == 0xFFF1u ? 0u : x->bias);        /* local */
            } else if (!global_lookup(m, nm, type == 19, &s, &ssize)) {
                if (shndx != 0) {
                    s = RD32(sym + 4) + (shndx == 0xFFF1u ? 0u : x->bias);
                } else if (bind == 2) {
                    s = 0;                                                      /* weak */
                } else {
                    qrx_mos_log(m, "%s: '%s' is defined nowhere (bound to a stub)", x->name, nm);
                    s = qrx_os4_ret0_stub(m);
                }
            }
        }
        v = s + add;
        switch (type) {
        case 1:  /* ADDR32 */
        case 20: /* GLOB_DAT */
        case 24: /* UADDR32 */
            WR32(where, v);
            break;
        case 22: /* RELATIVE */
            WR32(where, x->bias + add);
            break;
        case 26: /* REL32 */
            WR32(where, v - where);
            break;
        case 4:  qrx_mos_wr16(m, where, (uint16_t)v); break;
        case 5:  qrx_mos_wr16(m, where, (uint16_t)(v >> 16)); break;
        case 6:  qrx_mos_wr16(m, where, (uint16_t)((v + 0x8000u) >> 16)); break;
        case 10: { /* REL24: keep the branch's link bit */
            uint32_t lk = RD32(where) & 1u;
            put_branch(m, x, where, v);
            WR32(where, RD32(where) | lk);
            break;
        }
        case 19: /* COPY */
            if (s && ssize && qrx_mos_valid(m, s, ssize))
                memmove(m->mem + where, m->mem + s, ssize);
            break;
        case 21: /* JMP_SLOT */
            if (x->secure_plt)
                WR32(where, v);
            else
                put_branch(m, x, where, v);
            break;
        default:
            qrx_mos_log(m, "%s: relocation type %u at 0x%08x not supported", x->name, type, where);
            break;
        }
    }
    return 0;
}

int qrx_os4_dyn_is_dynamic(const uint8_t *d, uint32_t size)
{
    uint32_t phoff, i;
    uint16_t phnum, phent;
    if (size < 52)
        return 0;
    phoff = be32(d + 28);
    phnum = be16(d + 44);
    phent = be16(d + 42);
    if ((uint64_t)phoff + (uint64_t)phnum * phent > size)
        return 0;
    for (i = 0; i < phnum; i++)
        if (be32(d + phoff + i * phent) == 3)          /* PT_INTERP */
            return 1;
    return 0;
}

qrx_mos_status_t qrx_os4_dyn_load(qrx_mos_t *m, qrx_os4_t *o, const uint8_t *data, uint32_t size,
                                  uint32_t *entry, uint32_t *sda)
{
    unsigned i, k;
    (void)o;
    ndso = 0;
    if (load_one(m, data, size, "program", 1) < 0)
        return QRX_MOS_ERR_MEMORY;
    /* the libraries, breadth first */
    for (i = 0; i < ndso; i++) {
        for (k = 0; k < dsos[i].nneeded; k++) {
            char nm[128];
            unsigned j;
            int dup = 0;
            uint32_t len = 0;
            uint8_t *lib;
            qrx_mos_str(m, dsos[i].strtab + dsos[i].needed[k], nm, sizeof(nm));
            for (j = 0; j < ndso; j++)
                if (!strcmp(dsos[j].name, nm))
                    dup = 1;
            if (dup)
                continue;
            lib = find_needed(m, nm, &len);
            if (!lib) {
                qrx_mos_log(m, "shared object %s not found: its symbols stay unresolved", nm);
                continue;
            }
            if (load_one(m, lib, len, nm, 0) < 0)
                qrx_mos_log(m, "%s: not a shared object QRXOS4 can load", nm);
            free(lib);
        }
    }
    /* relocations: libraries first, then the program (its COPY relocations need them done) */
    for (i = ndso; i-- > 0;) {
        dso_t *x = &dsos[i];
        if (x->rela && x->relasz)
            relocate(m, x, x->rela, x->relasz / 12u);
        if (x->jmprel && x->pltrelsz)
            relocate(m, x, x->jmprel, x->pltrelsz / 12u);
    }
    *entry = be32(data + 24);
    *sda = 0;
    {
        uint32_t v;
        if (dso_lookup(m, &dsos[0], "_SDA_BASE_", &v, NULL))
            *sda = v;
    }
    qrx_mos_jit_flush(m);               /* the objects are new code for the guest JIT */
    return QRX_MOS_OK;
}

/* DT_INIT and DT_INIT_ARRAY of the libraries, dependencies first (the program's own run from
 * its startup code). */
void qrx_os4_dyn_init(qrx_mos_t *m, qrx_os4_t *o)
{
    unsigned i;
    (void)o;
    for (i = ndso; i-- > 1;) {
        dso_t *x = &dsos[i];
        uint32_t k;
        if (x->init)
            qrx_mos_call_ppc(m, x->init, NULL, 0);
        for (k = 0; x->init_array && k < x->init_arraysz / 4u; k++) {
            uint32_t f = RD32(x->init_array + 4u * k);
            if (f && f != 0xFFFFFFFFu)
                qrx_mos_call_ppc(m, f, NULL, 0);
        }
    }
}
