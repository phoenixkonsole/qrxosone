/*
 * QRXOS3: real 68k libraries from disk (a program's own Libs drawer, LIBS:), as AmigaOS' exec loads
 * them: LoadSeg of the HUNK file, the RomTag (0x4AFC pointing to itself) in it, then either its
 * auto-init table (MakeLibrary: the jump table of JMPs to its functions, InitStruct of the base, the
 * init function) or its own init function, and the library's Open vector (-6). Its code runs on the
 * 68k CPU like the program's; calls between them never leave the 68k code, calls into the system go
 * through the HLE as from the program. Libraries the HLE has (QRXMorphOS' list) are found first.
 */
#include "qrx_os3.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define RD16(a) qrx_mos_rd16(m, (a))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define RD8(a) qrx_mos_rd8(m, (a))
#define WR8(a, v) qrx_mos_wr8(m, (a), (uint8_t)(v))
#define MEMF_CLEAR (1u << 16)
#define RTF_AUTOINIT 0x80u

#define MAX68 32
static struct { char name[64]; uint32_t base, seg; } libs68[MAX68];

static uint8_t *read_host(const char *path, uint32_t *len)
{
    FILE *f = fopen(path, "rb");
    long n;
    uint8_t *d;
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) || (n = ftell(f)) <= 0 || n > 64L * 1024 * 1024 || fseek(f, 0, SEEK_SET)) {
        fclose(f);
        return NULL;
    }
    d = (uint8_t *)malloc((size_t)n);
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) {
        free(d);
        d = NULL;
    }
    fclose(f);
    *len = (uint32_t)n;
    return d;
}

/* exec's InitStruct(initTable, memory, size 0) */
static void init_struct(qrx_mos_t *m, uint32_t src, uint32_t base)
{
    uint32_t dst = base, guard = 0;
    for (;;) {
        uint8_t cmd = RD8(src++);
        unsigned type, size, count, i, step;
        if (!cmd || guard++ > 4096)
            break;
        type = cmd >> 6 & 3u;
        size = cmd >> 4 & 3u;
        count = (cmd & 15u) + 1u;
        if (type == 2) {
            dst = base + RD8(src);
            src += 1;
        } else if (type == 3) {
            dst = base + ((uint32_t)RD8(src) << 16 | (uint32_t)RD8(src + 1) << 8 | RD8(src + 2));
            src += 3;
        }
        step = size == 0 ? 4u : size == 1 ? 2u : 1u;
        if (step > 1)
            src = (src + 1u) & ~1u;
        for (i = 0; i < count; i++) {
            uint32_t s = type == 1 ? src : src + i * step;
            if (step == 4)
                WR32(dst, RD32(s));
            else if (step == 2)
                WR16(dst, RD16(s));
            else
                WR8(dst, RD8(s));
            dst += step;
        }
        src += (type == 1 ? 1u : count) * step;
        src = (src + 1u) & ~1u;
    }
}

/* MakeLibrary(vectors, structure, init, dataSize, segList) of an auto-init RomTag */
static uint32_t make_library(qrx_mos_t *m, uint32_t vec, uint32_t st, uint32_t init, uint32_t size, uint32_t seg)
{
    uint32_t n = 0, neg, blk, base, i, relative = RD16(vec) == 0xFFFFu;
    /* up to what lib_NegSize (a UWORD) holds: AmiSSL's amissl_v362.library has over 4000
     * functions, and a table cut at 2048 sent its calls below the jump table */
    if (relative) {
        while (n < 10922u && RD16(vec + 2u + 2u * n) != 0xFFFFu)
            n++;
    } else {
        while (n < 10922u && RD32(vec + 4u * n) != 0xFFFFFFFFu)
            n++;
    }
    neg = (n * 6u + 3u) & ~3u;
    if (size < 34u)
        size = 34u;
    blk = qrx_mos_alloc(m, neg + size, MEMF_CLEAR);
    if (!blk)
        return 0;
    base = blk + neg;
    for (i = 0; i < n; i++) {
        uint32_t f = relative ? vec + (uint32_t)(int32_t)(int16_t)RD16(vec + 2u + 2u * i) : RD32(vec + 4u * i);
        WR16(base - 6u * (i + 1u), 0x4EF9);
        WR32(base - 6u * (i + 1u) + 2u, f);
    }
    WR16(base + 16, neg);
    WR16(base + 18, size);
    if (st)
        init_struct(m, st, base);
    if (init) {
        uint32_t regs[15] = { 0 };
        regs[0] = base;              /* D0 */
        regs[8] = seg;               /* A0: the seglist (BPTR) */
        regs[14] = m->sysbase;       /* A6 */
        base = qrx_mos_call_68k(m, init, regs);
    }
    return base;
}

/* exec MakeLibrary(A0 vectors, A1 structure, A2 init, D0 dataSize, D1 segList) for 68k code: the
 * libraries that build themselves in their own init (amisslmaster.library) */
uint32_t qrx_os3_makelibrary(qrx_mos_t *m, uint32_t vec, uint32_t st, uint32_t init, uint32_t size, uint32_t seg)
{
    return make_library(m, vec, st, init, size, seg);
}

/* exec InitStruct(A1 initTable, A2 memory, D0 size): size bytes cleared, then the table */
void qrx_os3_initstruct(qrx_mos_t *m, uint32_t table, uint32_t mem, uint32_t size)
{
    uint32_t i;
    if (!mem)
        return;
    for (i = 0; i < size && i < 0x100000u; i++)
        WR8(mem + i, 0);
    if (table)
        init_struct(m, table, mem);
}

/* exec MakeFunctions(A0 target, A1 functionArray, A2 funcDispBase): the jump table below target
 * (absolute pointers, or words relative to funcDispBase); its size in bytes */
uint32_t qrx_os3_makefunctions(qrx_mos_t *m, uint32_t target, uint32_t vec, uint32_t disp)
{
    uint32_t n = 0;
    for (; n < 10922u; n++) {
        uint32_t f;
        if (disp) {
            uint16_t w = RD16(vec + 2u * n);
            if (w == 0xFFFFu)
                break;
            f = disp + (uint32_t)(int32_t)(int16_t)w;
        } else {
            f = RD32(vec + 4u * n);
            if (f == 0xFFFFFFFFu)
                break;
        }
        WR16(target - 6u * (n + 1u), 0x4EF9);
        WR32(target - 6u * (n + 1u) + 2u, f);
    }
    return n * 6u;
}

/* a 68k library in exec's LibList (SysBase+378), where programs look for it with FindName:
 * DOpus 5's OpenWindowTagList patch finds "dopus5.library" there and opens no window without it */
static void liblist_add(qrx_mos_t *m, uint32_t base)
{
    uint32_t list = m->sysbase + 378u, n, pred;
    for (n = RD32(list); n && RD32(n); n = RD32(n))
        if (n == base)
            return;
    pred = RD32(list + 8u);
    WR32(base, list + 4u);
    WR32(base + 4u, pred);
    WR32(pred, base);
    WR32(list + 8u, base);
}

/* exec AddLibrary(A1 library) of 68k code: OpenLibrary then finds it by its ln_Name (+10) */
void qrx_os3_addlibrary(qrx_mos_t *m, uint32_t base)
{
    char name[64];
    const char *b;
    uint32_t i;
    if (!base || !RD32(base + 10u))
        return;
    qrx_mos_str(m, RD32(base + 10u), name, sizeof(name));
    b = strrchr(name, '/');
    for (i = 0; i < MAX68; i++)
        if (libs68[i].base == base)
            return;
    for (i = 0; i < MAX68; i++)
        if (!libs68[i].base) {
            snprintf(libs68[i].name, sizeof(libs68[i].name), "%s", b ? b + 1 : name);
            libs68[i].base = base;
            liblist_add(m, base);
            return;
        }
}

/* dos LoadSeg(D1 name) for 68k code: the HUNK file as a seglist (BPTR), 0 when it is not one.
 * The program's own image description stays the program's. */
uint32_t qrx_os3_loadseg(qrx_mos_t *m, const char *name)
{
    char host[QRX_MOS_PATH * 2];
    uint32_t len = 0, seg = 0, entry = m->entry, nsec = m->nsec;
    qrx_mos_section_t sec[QRX_MOS_MAX_SECTIONS];
    qrx_mos_status_t st;
    uint8_t *d;
    if (!qrx_mos_dos_host_path(m, name, host, sizeof(host)) || !(d = read_host(host, &len)))
        return 0;
    if (len < 4 || d[0] || d[1] || d[2] != 3 || d[3] != 0xF3) {
        free(d);
        return 0;
    }
    memcpy(sec, m->sec, sizeof(sec));
    st = qrx_os3_load(m, d, len, &seg);
    free(d);
    m->entry = entry;
    m->nsec = nsec;
    memcpy(m->sec, sec, sizeof(sec));
    if (st != QRX_MOS_OK) {
        qrx_mos_log(m, "LoadSeg(\"%s\"): %s", name, m->error);
        return 0;
    }
    return seg;
}

/* dos InternalLoadSeg(D0 fh, A0 table, A1 funcarray, A2 stack size): the program's own read
 * function (funcarray[0]: D1 fh, D2 buffer, D3 length, A6 DOSBase) gives the HUNK file, which
 * becomes a seglist as LoadSeg's. Hollywood applets (Image2PDF) load their embedded plugins
 * (graphics.hwl...) from memory so. */
uint32_t qrx_os3_internalloadseg(qrx_mos_t *m, uint32_t fh, uint32_t funcs, uint32_t dosbase)
{
    uint32_t rd = funcs && qrx_mos_valid(m, funcs, 12) ? RD32(funcs) : 0, buf, len = 0, cap = 0, seg = 0;
    uint32_t entry = m->entry, nsec = m->nsec;
    qrx_mos_section_t sec[QRX_MOS_MAX_SECTIONS];
    qrx_mos_status_t st;
    uint8_t *d = NULL;
    if (!rd || !(buf = qrx_mos_alloc(m, 65536, 0)))
        return 0;
    for (;;) {
        uint32_t regs[15] = { 0 };
        int32_t n;
        regs[1] = fh;
        regs[2] = buf;
        regs[3] = 65536;
        regs[8 + 6] = dosbase;
        n = (int32_t)qrx_mos_call_68k(m, rd, regs);
        if (n <= 0 || m->exited)
            break;
        if (n > 65536)
            n = 65536;
        if (len + (uint32_t)n > cap) {
            uint8_t *nd;
            cap = (len + (uint32_t)n) * 2u;
            if (cap > 64u << 20 || !(nd = realloc(d, cap)))
                break;
            d = nd;
        }
        memcpy(d + len, m->mem + buf, (size_t)n);
        len += (uint32_t)n;
    }
    qrx_mos_dealloc(m, buf);
    if (!d || len < 4 || d[0] || d[1] || d[2] != 3 || d[3] != 0xF3) {
        free(d);
        return 0;
    }
    memcpy(sec, m->sec, sizeof(sec));
    st = qrx_os3_load(m, d, len, &seg);
    free(d);
    m->entry = entry;
    m->nsec = nsec;
    memcpy(m->sec, sec, sizeof(sec));
    if (st != QRX_MOS_OK) {
        qrx_mos_log(m, "InternalLoadSeg: %s", m->error);
        return 0;
    }
    return seg;
}

static uint32_t load_lib(qrx_mos_t *m, const char *host, const char *name)
{
    uint32_t len = 0, seg = 0, a, end, base = 0, h;
    uint8_t *d = read_host(host, &len);
    qrx_mos_status_t st;
    uint32_t entry = m->entry, nsec = m->nsec;
    qrx_mos_section_t sec[QRX_MOS_MAX_SECTIONS];
    if (!d)
        return 0;
    if (len < 4 || d[0] || d[1] || d[2] != 3 || d[3] != 0xF3) {
        free(d);
        return 0;
    }
    memcpy(sec, m->sec, sizeof(sec));
    st = qrx_os3_load(m, d, len, &seg);
    free(d);
    /* (the program's image description stays the program's) */
    m->entry = entry;
    m->nsec = nsec;
    memcpy(m->sec, sec, sizeof(sec));
    if (st != QRX_MOS_OK) {
        qrx_mos_log(m, "OpenLibrary(\"%s\"): %s", name, m->error);
        return 0;
    }
    /* the RomTag in any segment */
    for (h = seg; h && !base; h = RD32(h << 2)) {
        uint32_t s = (h << 2) + 4u;
        end = s + RD32((h << 2) - 4u) - 8u;
        for (a = s; a + 26u <= end; a += 2) {
            uint32_t init, flags;
            if (RD16(a) != 0x4AFCu || RD32(a + 2u) != a)
                continue;
            flags = RD8(a + 10u);
            init = RD32(a + 22u);
            if (flags & RTF_AUTOINIT)
                base = make_library(m, RD32(init + 4u), RD32(init + 8u), RD32(init + 12u), RD32(init), seg);
            else if (init) {
                uint32_t regs[15] = { 0 };
                regs[8] = seg;
                regs[14] = m->sysbase;
                base = qrx_mos_call_68k(m, init, regs);
            }
            if (base) {
                WR8(base + 8u, 9);                            /* NT_LIBRARY */
                if (!RD32(base + 10u))
                    WR32(base + 10u, RD32(a + 14u));          /* ln_Name */
                if (!RD32(base + 24u))
                    WR32(base + 24u, RD32(a + 18u));          /* lib_IdString */
                if (!RD16(base + 20u))
                    WR16(base + 20u, RD8(a + 11u));           /* lib_Version */
            }
            break;
        }
    }
    if (!base)
        qrx_mos_log(m, "OpenLibrary(\"%s\"): no RomTag, or its init failed", name);
    else
        liblist_add(m, base);
    return base;
}

/* OpenLibrary(name, version) after the HLE's own list: a 68k library file */
uint32_t qrx_os3_open68(qrx_mos_t *m, const char *path, uint32_t version)
{
    /* SYS:Libs68k/ before LIBS:: 68k libraries whose names the PowerPC ones of QRXOS4 have in
     * LIBS: too (AmiSSL's amisslmaster.library); a file that is no HUNK file is skipped.
     * PROGDIR:Classes/ and SYS:Classes68k/: the BOOPSI classes a program brings along
     * ("gadgets/dirtree.gadget" in TinyDev's Classes/Gadgets/), as SYS:Classes is part of LIBS: */
    static const char *const dirs[] = { "PROGDIR:Libs/", "PROGDIR:", "PROGDIR:Classes/", "SYS:Libs68k/",
                                        "SYS:Classes68k/", "LIBS:" };
    const char *b = strrchr(path, '/'), *c = strrchr(path, ':');
    const char *name = b ? b + 1 : c ? c + 1 : path;
    uint32_t base = 0, i, regs[15] = { 0 };
    int k;
    for (i = 0; i < MAX68; i++)
        if (libs68[i].base && !strcmp(libs68[i].name, name)) {
            base = libs68[i].base;
            break;
        }
    if (!base) {
        char guest[600], host[1024];
        for (k = -1; k < (int)(sizeof(dirs) / sizeof(dirs[0])) && !base; k++) {
            if (k < 0) {
                if (!strchr(path, ':') && !strchr(path, '/'))
                    continue;
                snprintf(guest, sizeof(guest), "%s", path);
            } else if (!strncasecmp(path, "LIBS:", 5))
                /* "LIBS:AmiSSL/amissl_v362.library" (amisslmaster's): its drawers in each place */
                snprintf(guest, sizeof(guest), "%s%s", dirs[k], path + 5);
            else
                /* a name with a drawer ("AmiSSL/amissl_v362.library") is relative to LIBS: and
                 * the others as a whole */
                snprintf(guest, sizeof(guest), "%s%s", dirs[k], strchr(path, ':') ? name : path);
            if (qrx_mos_host_path(m, guest, host, sizeof(host)))
                base = load_lib(m, host, name);
        }
        if (!base)
            return 0;
        for (i = 0; i < MAX68; i++)
            if (!libs68[i].base) {
                snprintf(libs68[i].name, sizeof(libs68[i].name), "%s", name);
                libs68[i].base = base;
                break;
            }
    }
    if (RD16(base + 20u) < version) {
        qrx_mos_log(m, "OpenLibrary(\"%s\", %u): version %u only", name, version, RD16(base + 20u));
        return 0;
    }
    /* its Open vector: D0 version, A6 the base */
    regs[0] = version;
    regs[14] = base;
    return qrx_mos_call_68k(m, base - 6u, regs);
}

int qrx_os3_is68(qrx_mos_t *m, uint32_t base)
{
    uint32_t i;
    (void)m;
    for (i = 0; base && i < MAX68; i++)
        if (libs68[i].base == base)
            return 1;
    return 0;
}

/* CloseLibrary of a 68k library: its Close vector (-12); the code stays loaded */
void qrx_os3_close68(qrx_mos_t *m, uint32_t base)
{
    uint32_t regs[15] = { 0 };
    regs[14] = base;
    qrx_mos_call_68k(m, base - 12u, regs);
}
