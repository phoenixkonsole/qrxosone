/*
 * QRXMorphOS: native MorphOS PPC libraries.
 *
 * A library QRXMorphOS does not implement itself can come from the user's
 * own MorphOS installation (or a program's own Libs drawer): an ELF object
 * like a program, holding a struct Resident (RTC_MATCHWORD, RTF_PPC,
 * RTF_AUTOINIT) with an init table.  QRXMorphOS loads it into the guest
 * space, builds the library base and jump table from the function array
 * (FUNCARRAY_BEGIN blocks of 32-bit native, SystemV, 68k or 16-bit relative
 * entries, the MorphOS SDK's exec/libraries.h layout), runs InitStruct and
 * the init routine and calls the library's Open vector.  Calls go through
 * the jump table: EmulCallDirectOS on such a base runs the gate the vector
 * points to.
 *
 * Search path for "name.library": PROGDIR:Libs/, PROGDIR:, MOSLIBS: (an
 * assign the user points at a MorphOS Libs drawer, e.g. --assign
 * MOSLIBS=/path), MOSSYS:Libs/, SYS:LibsMOS/ (the free MorphOS libraries of QRX OS One 64,
 * tools/armithlon/fetch-libs68.sh), then LIBS:.  Nothing is decrypted or
 * patched: a library runs exactly as its own code says.
 */
#include "qrx_mos.h"

#include <stdlib.h>
#include <string.h>

#define RD32(a) qrx_mos_rd32(m, (a))
#define RD16(a) qrx_mos_rd16(m, (a))
#define RD8(a) qrx_mos_rd8(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define WR8(a, v) qrx_mos_wr8(m, (a), (uint8_t)(v))
#define MEMF_CLEAR (1u << 16)

#define FUNCARRAY_16BIT_OLD            0xFFFFFFFFu
#define FUNCARRAY_32BIT_NATIVE         0xFFFEFFFEu
#define FUNCARRAY_BEGIN                0xFFFDFFFDu
#define FUNCARRAY_END                  0xFFFCFFFCu
#define FUNCARRAY_32BIT_QUICK_NATIVE   0xFFFBFFFBu
#define FUNCARRAY_32BIT_QUICKNR_NATIVE 0xFFFAFFFAu
#define FUNCARRAY_32BIT_NR_NATIVE      0xFFF9FFF9u
#define FUNCARRAY_32BIT_SR_NATIVE      0xFFF8FFF8u
#define FUNCARRAY_32BIT_SRNR_NATIVE    0xFFF7FFF7u
#define FUNCARRAY_32BIT_D0D1_NATIVE    0xFFF6FFF6u
#define FUNCARRAY_32BIT_RESTORE_NATIVE 0xFFF5FFF5u
#define FUNCARRAY_32BIT_SYSTEMV        0xFFF4FFF4u
#define FUNCARRAY_32BIT_D0D1SR_NATIVE  0xFFF3FFF3u
#define FUNCARRAY_32BIT_D0D1A0A1SR_NATIVE 0xFFF2FFF2u

#define RTF_AUTOINIT 0x80u
#define RTF_EXTENDED 0x40u
#define RTF_PPC 0x08u

#define MAX_NATIVE 16
#define MAX_FUNCS 2048

enum { E_68K, E_NATIVE, E_NATIVE_NR, E_SYSV };

typedef struct {
    char name[64];
    uint32_t base;
} native_lib_t;

typedef struct {
    native_lib_t lib[MAX_NATIVE];
    int n;
    uint32_t initing[8];   /* bases whose init routine runs now (it may call its own vectors) */
    int ninit;
} native_t;

static native_t *nat(qrx_mos_t *m)
{
    if (!m->native)
        m->native = calloc(1, sizeof(native_t));
    return (native_t *)m->native;
}

void qrx_mos_native_free(qrx_mos_t *m)
{
    free(m->native);
    m->native = NULL;
}

/* one function array: kind and address of every vector, in LVO order */
static int parse_funcs(qrx_mos_t *m, uint32_t ft, uint32_t *addr, uint8_t *kind)
{
    int n = 0, guard = 0;
    uint32_t p = ft, id;

    if (RD32(p) == FUNCARRAY_BEGIN) {
        p += 4;
        while ((id = RD32(p)) != FUNCARRAY_END && guard++ < 64 && n < MAX_FUNCS) {
            uint8_t k;
            if (id == FUNCARRAY_16BIT_OLD) {          /* WORD offsets from ft, $ffff */
                p += 4;
                while (RD16(p) != 0xFFFFu && n < MAX_FUNCS) {
                    addr[n] = ft + (uint32_t)(int32_t)(int16_t)RD16(p);
                    kind[n++] = E_68K;
                    p += 2;
                }
                p = (p + 2 + 3) & ~3u;
                continue;
            }
            switch (id) {
            case FUNCARRAY_32BIT_NATIVE: case FUNCARRAY_32BIT_QUICK_NATIVE:
            case FUNCARRAY_32BIT_SR_NATIVE: case FUNCARRAY_32BIT_D0D1_NATIVE:
            case FUNCARRAY_32BIT_RESTORE_NATIVE: case FUNCARRAY_32BIT_D0D1SR_NATIVE:
            case FUNCARRAY_32BIT_D0D1A0A1SR_NATIVE:
                k = E_NATIVE; p += 4; break;
            case FUNCARRAY_32BIT_NR_NATIVE: case FUNCARRAY_32BIT_QUICKNR_NATIVE:
            case FUNCARRAY_32BIT_SRNR_NATIVE:
                k = E_NATIVE_NR; p += 4; break;
            case FUNCARRAY_32BIT_SYSTEMV:
                k = E_SYSV; p += 4; break;
            default:
                k = E_68K; break;                     /* no ID: 32-bit 68k pointers */
            }
            while (RD32(p) != 0xFFFFFFFFu && n < MAX_FUNCS) {
                addr[n] = RD32(p);
                kind[n++] = k;
                p += 4;
            }
            p += 4;
        }
        return n;
    }
    if (RD32(p) == FUNCARRAY_32BIT_NATIVE) {
        p += 4;
        while (RD32(p) != 0xFFFFFFFFu && n < MAX_FUNCS) {
            addr[n] = RD32(p);
            kind[n++] = E_NATIVE;
            p += 4;
        }
        return n;
    }
    if (RD16(p) == 0xFFFFu) {                         /* classic 16-bit relative */
        p += 2;
        while (RD16(p) != 0xFFFFu && n < MAX_FUNCS) {
            addr[n] = ft + (uint32_t)(int32_t)(int16_t)RD16(p);
            kind[n++] = E_68K;
            p += 2;
        }
        return n;
    }
    while (RD32(p) != 0xFFFFFFFFu && n < MAX_FUNCS) {
        addr[n] = RD32(p);
        kind[n++] = E_68K;
        p += 4;
    }
    return n;
}

/* exec's InitStruct: the classic command bytes */
static void init_struct(qrx_mos_t *m, uint32_t table, uint32_t mem)
{
    uint32_t p = table, off = 0;
    int guard = 0;
    while (guard++ < 4096) {
        uint8_t cmd = RD8(p++), type, size, count, i;
        uint32_t esize;
        if (!cmd)
            break;
        type = cmd >> 6;
        size = (cmd >> 4) & 3;
        count = (cmd & 15) + 1;
        esize = size == 0 ? 4 : size == 1 ? 2 : 1;
        if (type == 2) {
            off = RD8(p++);
        } else if (type == 3) {
            off = ((uint32_t)RD8(p) << 16) | ((uint32_t)RD8(p + 1) << 8) | RD8(p + 2);
            p += 3;
        }
        if (esize > 1)
            p = (p + 1) & ~1u;
        for (i = 0; i < count; i++) {
            uint32_t src = (type == 1) ? p : p + i * esize;
            if (esize == 4)
                WR32(mem + off, RD32(src));
            else if (esize == 2)
                WR16(mem + off, RD16(src));
            else
                WR8(mem + off, RD8(src));
            off += esize;
        }
        p += (type == 1) ? esize : count * esize;
        if (esize > 1)
            p = (p + 1) & ~1u;
    }
}

static uint32_t find_resident(qrx_mos_t *m, const qrx_mos_section_t *sec, uint32_t nsec)
{
    uint32_t i, a;
    for (i = 0; i < nsec; i++) {
        if (!sec[i].base || sec[i].type == 8 /* NOBITS */)
            continue;
        for (a = sec[i].base; a + 26 <= sec[i].base + sec[i].size; a += 2)
            if (RD16(a) == 0x4AFC && RD32(a + 2) == a)
                return a;
    }
    return 0;
}

static uint32_t call_vector(qrx_mos_t *m, uint32_t base, int32_t lvo, uint32_t d0)
{
    uint32_t regs[15] = { 0 }, e = base + (uint32_t)lvo;
    if (RD16(e) != 0x4EF9)
        return 0;
    regs[0] = d0;
    regs[8 + 6] = base;
    return qrx_mos_call_68k(m, RD32(e + 2), regs);
}

/* load and initialise one library file; 0 if it is none */
static uint32_t load_library(qrx_mos_t *m, const char *host, const char *name)
{
    FILE *f = fopen(host, "rb");
    uint8_t *data;
    long size;
    qrx_mos_section_t *saved, *mine;
    uint32_t snsec, sentry, ssda, sabox, nsec, rt, flags, it, base = 0;
    uint32_t datasize, ft, sinit, ifunc, neg, i, *addr = NULL;
    uint8_t *kind = NULL;
    qrx_mos_status_t st;
    int n;

    if (!f)
        return 0;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 52 || size > 64L * 1024 * 1024 || !(data = (uint8_t *)malloc((size_t)size))) {
        fclose(f);
        return 0;
    }
    if (fread(data, 1, (size_t)size, f) != (size_t)size) {
        fclose(f);
        free(data);
        return 0;
    }
    fclose(f);
    if (memcmp(data, "\177ELF", 4) != 0 || data[5] != 2 || data[19] != 20) {
        free(data);   /* not a PPC library (an AROS one in LIBS:) */
        return 0;
    }
    /* the program loader, with the program's own image put aside */
    saved = (qrx_mos_section_t *)malloc(sizeof(m->sec));
    mine = (qrx_mos_section_t *)malloc(sizeof(m->sec));
    if (!saved || !mine) {
        free(saved);
        free(mine);
        free(data);
        return 0;
    }
    memcpy(saved, m->sec, sizeof(m->sec));
    snsec = m->nsec; sentry = m->entry; ssda = m->sda_base; sabox = (uint32_t)m->has_abox;
    memset(m->sec, 0, sizeof(m->sec));
    st = qrx_mos_load(m, data, (uint32_t)size);
    memcpy(mine, m->sec, sizeof(m->sec));
    nsec = m->nsec;
    if (m->trace && st == QRX_MOS_OK) {
        uint32_t k;
        for (k = 0; k < nsec; k++)
            if (mine[k].base)
                qrx_mos_log(m, "%s: %s at 0x%08x, %u bytes", name, mine[k].name, mine[k].base,
                            mine[k].size);
    }
    if (m->sda_base && m->sda_base != ssda)
        qrx_mos_log(m, "%s: uses small data (r13); its functions get the program's r13", name);
    memcpy(m->sec, saved, sizeof(m->sec));
    m->nsec = snsec; m->entry = sentry; m->sda_base = ssda; m->has_abox = (int)sabox;
    free(saved);
    free(data);
    if (st != QRX_MOS_OK) {
        qrx_mos_log(m, "%s: %s (%s)", host, qrx_mos_status_string(st), m->error);
        free(mine);
        return 0;
    }
    rt = find_resident(m, mine, nsec);
    free(mine);
    if (!rt) {
        qrx_mos_log(m, "%s: no struct Resident", host);
        return 0;
    }
    qrx_mos_jit_flush(m);   /* new PPC code, maybe where translated code was */
    flags = RD8(rt + 10);
    if (!(flags & RTF_AUTOINIT)) {
        qrx_mos_log(m, "%s: not an auto-init library (flags 0x%02x)", host, flags);
        return 0;
    }
    it = RD32(rt + 22);
    datasize = RD32(it);
    ft = RD32(it + 4);
    sinit = RD32(it + 8);
    ifunc = RD32(it + 12);
    addr = (uint32_t *)calloc(MAX_FUNCS, sizeof(uint32_t));
    kind = (uint8_t *)calloc(MAX_FUNCS, 1);
    if (!addr || !kind)
        goto out;
    n = parse_funcs(m, ft, addr, kind);
    if (n < 4) {
        qrx_mos_log(m, "%s: function array with %d entries", host, n);
        goto out;
    }
    neg = ((uint32_t)n * 6u + 3u) & ~3u;
    base = qrx_mos_alloc(m, neg + (datasize < 34 ? 34 : datasize) + (uint32_t)n * 8u, MEMF_CLEAR);
    if (!base)
        goto out;
    {
        uint32_t gates = base + neg + (datasize < 34 ? 34 : datasize);
        base += neg;
        for (i = 0; i < (uint32_t)n; i++) {
            uint32_t e = base - (i + 1) * 6u, g = gates + i * 8u;
            switch (kind[i]) {
            case E_SYSV:   /* CODE_ILLEGAL, function: PPC callers call it directly */
                WR16(e, 0x4AFC);
                WR32(e + 2, addr[i]);
                break;
            case E_NATIVE:
            case E_NATIVE_NR:
                WR16(g, kind[i] == E_NATIVE ? 0xFF00 : 0xFF05);   /* TRAP_LIB(NR) */
                WR32(g + 4, addr[i]);
                WR16(e, 0x4EF9);
                WR32(e + 2, g);
                break;
            default:       /* 68k vector: in practice an EmulLibEntry gate */
                WR16(e, 0x4EF9);
                WR32(e + 2, addr[i]);
                break;
            }
        }
    }
    if (sinit)
        init_struct(m, sinit, base);
    WR8(base + 8, 9);                       /* NT_LIBRARY */
    WR32(base + 10, RD32(rt + 14));         /* rt_Name */
    WR8(base + 14, 0x06);
    WR16(base + 16, neg);
    WR16(base + 18, datasize);
    WR16(base + 20, RD8(rt + 11));          /* rt_Version */
    if (flags & RTF_EXTENDED)
        WR16(base + 22, RD16(rt + 26));     /* rt_Revision */
    WR32(base + 24, RD32(rt + 18));         /* rt_IdString */
    if (ifunc) {
        uint32_t seg = qrx_mos_alloc(m, 16, MEMF_CLEAR), r;
        native_t *ns = (native_t *)m->native;
        int pushed = 0;
        /* codesets.library calls its own functions through CodesetsBase while it initialises */
        if (ns && ns->ninit < 8) {
            ns->initing[ns->ninit++] = base;
            pushed = 1;
        }
        if (flags & RTF_PPC) {              /* LibInit(base, seglist, SysBase), SystemV */
            uint32_t args[3];
            args[0] = base;
            args[1] = seg >> 2;
            args[2] = m->sysbase;
            r = qrx_mos_call_ppc(m, ifunc, args, 3);
        } else {                            /* 68k: D0 base, A0 seglist, A6 SysBase */
            uint32_t regs[15] = { 0 };
            regs[0] = base;
            regs[8] = seg >> 2;
            regs[14] = m->sysbase;
            r = qrx_mos_call_68k(m, ifunc, regs);
        }
        if (pushed)
            ns->ninit--;
        if (!r) {
            qrx_mos_log(m, "%s: its init routine failed", host);
            base = 0;
            goto out;
        }
        base = r;
    }
    if (m->trace)
        qrx_mos_log(m, "native library %s: base 0x%08x, %d vectors", host, base, n);
out:
    free(addr);
    free(kind);
    return base;
}

uint32_t qrx_mos_native_open(qrx_mos_t *m, const char *name, uint32_t version)
{
    static const char *const dirs[] = { "PROGDIR:Libs/", "PROGDIR:", "MOSLIBS:", "MOSSYS:Libs/", "SYS:LibsMOS/", "LIBS:" };
    native_t *s = nat(m);
    const char *file = strrchr(name, '/') ? strrchr(name, '/') + 1 :
                       strrchr(name, ':') ? strrchr(name, ':') + 1 : name;
    char guest[256], host[QRX_MOS_PATH];
    uint32_t base = 0, r;
    int i;

    if (!s)
        return 0;
    for (i = 0; i < s->n; i++)
        if (strcmp(s->lib[i].name, file) == 0) {
            base = s->lib[i].base;
            break;
        }
    if (!base) {
        if (s->n >= MAX_NATIVE)
            return 0;
        for (i = -1; i < (int)(sizeof(dirs) / sizeof(dirs[0])) && !base; i++) {
            if (i < 0) {
                if (!strchr(name, ':') && !strchr(name, '/'))
                    continue;
                snprintf(guest, sizeof(guest), "%s", name);
            } else {
                snprintf(guest, sizeof(guest), "%s%s", dirs[i], file);
            }
            if (qrx_mos_host_path(m, guest, host, sizeof(host)))
                base = load_library(m, host, file);
        }
        if (!base)
            return 0;
        snprintf(s->lib[s->n].name, sizeof(s->lib[s->n].name), "%s", file);
        s->lib[s->n].base = base;
        s->n++;
    }
    if (RD16(base + 20) < version)
        return 0;
    r = call_vector(m, base, -6, version);   /* LIB_Open */
    return r;
}

int qrx_mos_native_is(qrx_mos_t *m, uint32_t base)
{
    native_t *s = (native_t *)m->native;
    int i;
    for (i = 0; s && i < s->n; i++)
        if (s->lib[i].base == base)
            return 1;
    for (i = 0; s && i < s->ninit; i++)
        if (s->initing[i] == base)
            return 1;
    return 0;
}

void qrx_mos_native_close(qrx_mos_t *m, uint32_t base)
{
    if (qrx_mos_native_is(m, base))
        call_vector(m, base, -12, 0);   /* LIB_Close; never expunged while running */
}

/* EmulCallDirectOS on a base that is no HLE library: the jump table */
int qrx_mos_native_call(qrx_mos_t *m, uint32_t base, int32_t lvo, uint32_t *result)
{
    uint32_t e = base + (uint32_t)lvo, regs[15], i;
    if (!qrx_mos_native_is(m, base) || lvo >= 0 || RD16(e) != 0x4EF9)
        return 0;
    for (i = 0; i < 15; i++)
        regs[i] = qrx_mos_reg(m, i * 4u);
    *result = qrx_mos_call_68k(m, RD32(e + 2), regs);
    return 1;
}

/* ------------------------------------------------------------ objdata.library
 * MorphOS 3.20's objdata.library makes a seglist out of an ELF object held in
 * memory; Hollywood applets (MorphOS-CDPlayer) load the plugins linked into
 * their own file that way and search the segments for the plugin header.
 * Calls (SysV, r3 the base):
 *   LVO -66 (tags): an object; OBJDATA_Buffer 0x80023301, OBJDATA_Size 0x80023302
 *   LVO -72 (object): frees the handle (the seglist stays loaded)
 *   LVO -78 (object, r5, tags): OBJDATA_SegList 0x80023004 -> BPTR */
#define OD_BUFFER 0x80023301u
#define OD_SIZE 0x80023302u
#define OD_SEGLIST 0x80023004u
#ifndef SHF_ALLOC
#define SHF_ALLOC 2
#endif

static uint32_t od_tag(qrx_mos_t *m, uint32_t tags, uint32_t id, uint32_t *v)
{
    uint32_t n;
    for (n = 0; tags && n < 256 && qrx_mos_valid(m, tags, 8); n++, tags += 8) {
        uint32_t t = RD32(tags);
        if (t == 0)            /* TAG_DONE */
            return 0;
        if (t == 2) {          /* TAG_MORE */
            tags = RD32(tags + 4) - 8;
            continue;
        }
        if (t == 3)            /* TAG_SKIP */
            tags += 8 * RD32(tags + 4);
        else if (t == id) {
            *v = RD32(tags + 4);
            return 1;
        }
    }
    return 0;
}

static uint32_t od_new(qrx_mos_t *m)
{
    uint32_t tags = QRX_R(4), buf = 0, size = 0, h, i, first = 0;
    qrx_mos_section_t *saved;
    uint32_t snsec, sentry, ssda, sabox;
    qrx_mos_status_t st;
    if (!od_tag(m, tags, OD_BUFFER, &buf) || !od_tag(m, tags, OD_SIZE, &size) ||
        size < 52 || !qrx_mos_valid(m, buf, size))
        return 0;
    if (!(saved = (qrx_mos_section_t *)malloc(sizeof(m->sec))))
        return 0;
    memcpy(saved, m->sec, sizeof(m->sec));
    snsec = m->nsec; sentry = m->entry; ssda = m->sda_base; sabox = (uint32_t)m->has_abox;
    memset(m->sec, 0, sizeof(m->sec));
    {
        /* the loader reads the object from host memory: a copy, as guest
         * memory may move under a growing heap */
        uint8_t *copy = (uint8_t *)malloc(size);
        if (!copy) {
            st = QRX_MOS_ERR_MEMORY;
        } else {
            memcpy(copy, m->mem + buf, size);
            st = qrx_mos_load(m, copy, size);
            free(copy);
        }
    }
    for (i = 0; st == QRX_MOS_OK && i < m->nsec; i++)
        if (m->sec[i].base && (m->sec[i].flags & SHF_ALLOC) && m->sec[i].size) {
            first = m->sec[i].base;
            break;
        }
    if (st != QRX_MOS_OK)
        qrx_mos_log(m, "objdata: %s (%s)", qrx_mos_status_string(st), m->error);
    memcpy(m->sec, saved, sizeof(m->sec));
    m->nsec = snsec; m->entry = sentry; m->sda_base = ssda; m->has_abox = (int)sabox;
    free(saved);
    if (!first || !(h = qrx_mos_alloc(m, 16, MEMF_CLEAR)))
        return 0;
    qrx_mos_jit_flush(m);
    WR32(h + 0, 0x4F424A44);            /* 'OBJD' */
    WR32(h + 4, (first - 4u) >> 2);     /* the seglist: the loader chained the sections */
    return h;
}

static uint32_t od_dispose(qrx_mos_t *m)
{
    uint32_t h = QRX_R(4);
    if (h && qrx_mos_valid(m, h, 16) && RD32(h) == 0x4F424A44) {
        WR32(h, 0);
        qrx_mos_dealloc(m, h);
    }
    return 0;
}

static uint32_t od_get(qrx_mos_t *m)
{
    uint32_t h = QRX_R(4), tags = QRX_R(6) ? QRX_R(6) : QRX_R(5), dst;
    if (!h || !qrx_mos_valid(m, h, 16) || RD32(h) != 0x4F424A44)
        return 0;
    if (od_tag(m, tags, OD_SEGLIST, &dst) && dst && qrx_mos_valid(m, dst, 4)) {
        WR32(dst, RD32(h + 4));
        return 1;
    }
    return 0;
}

static const qrx_mos_func_t objdata_funcs[] = {
    { -66, "CreateObjDataTagList", od_new, 1 },
    { -72, "DeleteObjData", od_dispose, 1 },
    { -78, "GetObjDataAttrsTagList", od_get, 1 },
    { -120, "", 0, 0 },
};
const qrx_mos_libdef_t qrx_mos_objdata_lib = {
    "objdata.library", 51, 0, 256, objdata_funcs, sizeof(objdata_funcs) / sizeof(objdata_funcs[0])
};
