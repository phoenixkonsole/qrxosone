/*
 * QRXMorphOS: libraries a program may open that QRXMorphOS does not
 * implement yet.  They open, so that a program's start-up does not stop at
 * them; every call is reported with its MorphOS name (qrx_mos_names.h) and
 * returns 0, which these libraries' functions mostly read as "failed" or
 * "nothing".  Functions that are implemented go into their own tables.
 */
#include "qrx_mos.h"

/* one placeholder at the end of the vector table: it sizes the table */
#define STUB(var, name, version, last)                                         \
    static const qrx_mos_func_t var##_funcs[] = { { -(last), "", 0, 0 } };      \
    const qrx_mos_libdef_t var = { name, version, 0, 256, var##_funcs, 1 }

/* icon.library: qrx_mos_icon.c (real .info files) */
/* workbench.library: AppIcons, AppWindows and AppMenuItems are accepted (a handle the program can
 * remove again) but not shown: their messages never come. Programs that only add them on the way
 * (ApolloExplorer's server, commodities) go on instead of stopping at a failed AddAppIconA. */
static uint32_t wb_add(qrx_mos_t *m)
{
    return qrx_mos_alloc(m, 16, 1u << 16);
}
static uint32_t wb_remove(qrx_mos_t *m)
{
    uint32_t h = QRX_A(0);
    if (h && qrx_mos_alloc_size(m, h) == 16)
        qrx_mos_dealloc(m, h);
    return 1;
}
/* WorkbenchControlA(name A0, tags A1): its tags are taken without effect (a Get tag
 * leaves the program's variable as it is); TRUE as for a Workbench that knows them */
static uint32_t wb_control(qrx_mos_t *m)
{
    uint32_t t = QRX_A(1), n = 0;
    while (t && n++ < 64) {
        uint32_t tag = qrx_mos_rd32(m, t), data = qrx_mos_rd32(m, t + 4);
        if (tag == 0)
            break;
        if (tag == 2) { t = data; continue; }       /* TAG_MORE */
        if (tag == 1) { t += 8; continue; }         /* TAG_IGNORE */
        if (m->trace)
            qrx_mos_log(m, "WorkbenchControlA tag %08x data %08x", tag, data);
        t += 8;
    }
    return 1;
}
static const qrx_mos_func_t wb_funcs[] = {
    { -48, "AddAppWindowA", wb_add, 0 },
    { -54, "RemoveAppWindow", wb_remove, 0 },
    { -60, "AddAppIconA", wb_add, 0 },
    { -66, "RemoveAppIcon", wb_remove, 0 },
    { -72, "AddAppMenuItemA", wb_add, 0 },
    { -78, "RemoveAppMenuItem", wb_remove, 0 },
    { -108, "WorkbenchControlA", wb_control, 0 },
    { -168, "", 0, 0 },
};
const qrx_mos_libdef_t qrx_mos_workbench_lib = {
    "workbench.library", 51, 10, 256, wb_funcs, sizeof(wb_funcs) / sizeof(wb_funcs[0])
};
/* keymap.library: qrx_mos_gui.c (MapRawKey, MapRawKeyUCS4 on the host's keymap) */
STUB(qrx_mos_clipboard_lib, "clipboard.library", 51, 120);
STUB(qrx_mos_usergroup_lib, "usergroup.library", 4, 600);
/* screennotify.library: clients are accepted (a handle each) and never notified */
static const qrx_mos_func_t sn_funcs[] = {
    { -30, "AddCloseScreenClient", wb_add, 0 },
    { -36, "RemCloseScreenClient", wb_remove, 0 },
    { -42, "AddPubScreenClient", wb_add, 0 },
    { -48, "RemPubScreenClient", wb_remove, 0 },
    { -54, "AddWorkbenchClient", wb_add, 0 },
    { -60, "RemWorkbenchClient", wb_remove, 0 },
    { -120, "", 0, 0 },
};
const qrx_mos_libdef_t qrx_mos_screennotify_lib = {
    "screennotify.library", 1, 0, 256, sn_funcs, sizeof(sn_funcs) / sizeof(sn_funcs[0])
};
/* random.library: LVO -48 (SysV) fills a buffer, fn(base r3, buf r4, len r5);
 * NSS seeds itself from it.  The bytes come from the system's random source
 * (/dev/urandom; RANDOM: on AROS), else from a time-seeded generator. */
static uint32_t r_fill(qrx_mos_t *m)
{
    static uint64_t x;
    uint32_t buf = m->ppc.cpu.gpr[4], len = m->ppc.cpu.gpr[5], i = 0;
    FILE *f;
    if (!qrx_mos_valid(m, buf, len))
        return 0;
#ifdef __AROS__
    f = fopen("RANDOM:", "rb");
#else
    f = fopen("/dev/urandom", "rb");
#endif
    if (f) {
        i = (uint32_t)fread(m->mem + buf, 1, len, f);
        fclose(f);
    }
    if (!x)
        x = qrx_mos_now_ms() * 0x9E3779B97F4A7C15ull ^ (uint64_t)(uintptr_t)&x;
    for (; i < len; i++) {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        m->mem[buf + i] = (uint8_t)(x >> 24);
    }
    return len;
}

static const qrx_mos_func_t random_funcs[] = {
    { -48, "RandomBytes", r_fill, 1 },
    { -120, "", 0, 0 },
};
const qrx_mos_libdef_t qrx_mos_random_lib = { "random.library", 51, 10, 256, random_funcs, 2 };
STUB(qrx_mos_openurl_lib, "openurl.library", 7, 120);
STUB(qrx_mos_openssl4_lib, "openssl4.library", 4, 12000);
/* openssl3.library (Folios, Pixelios: version 4), a placeholder like openssl4.library: no TLS */
STUB(qrx_mos_openssl3_lib, "openssl3.library", 4, 12000);
/* multimedia.class (Reggae): qrx_mos_reggae.c.  jfif.library (MorphOS' JPEG codec; Momento):
 * a placeholder, every call answers 0 (no picture) */
STUB(qrx_mos_jfif_lib, "jfif.library", 51, 600);
/* lzma.library, bz2.library, zstd.library (MorphOS' compression libraries): placeholders so that
 * programs with an embedded Python (Medusa: its _lzma, _bz2 and _zstd modules) start; a call
 * answers 0 */
STUB(qrx_mos_lzma_lib, "lzma.library", 50, 600);
STUB(qrx_mos_bz2_lib, "bz2.library", 50, 600);
STUB(qrx_mos_zstd_lib, "zstd.library", 50, 600);
STUB(qrx_mos_png_lib, "png.library", 51, 600);
/* ttengine.library: qrx_mos_ttengine.c (TrueType with qrx_ttf.c) */
/* charsets.library: conversion between the system charset and UTF-8, which
 * MUI programs (MorphOS-CDPlayer) do for every text they show. Known MIBs:
 * 106 UTF-8, 3 US-ASCII, 4 ISO-8859-1, 2252 windows-1252; 0 and -1 are the
 * system charset (ISO-8859-1 in QRX OS One).  Called SysV:
 *   LVO -78 (r3 src, r4 srclen or -1, r5 srcMIB, r6 dstMIB): bytes needed,
 *           the terminating NUL included (no library base in r3)
 *   LVO -84 (r3 base, r4 src, r5 srclen, r6 dst, r7 dstlen, r8 srcMIB,
 *           r9 dstMIB, r10 tags): bytes written, NUL-terminated */
static int cs_utf8(uint32_t mib)
{
    return mib == 106;
}
/* next code point of the source, 0 at its end */
static uint32_t cs_next(qrx_mos_t *m, uint32_t *p, uint32_t end, uint32_t mib)
{
    uint32_t c, n, i;
    if (*p >= end || !qrx_mos_valid(m, *p, 1))
        return 0;
    c = qrx_mos_rd8(m, (*p)++);
    if (!cs_utf8(mib) || c < 0x80)
        return c;
    n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    c &= n == 3 ? 0x07 : n == 2 ? 0x0F : 0x1F;
    if (!n)
        return '?';
    for (i = 0; i < n && *p < end; i++) {
        uint8_t b = qrx_mos_rd8(m, *p);
        if ((b & 0xC0) != 0x80)
            return '?';
        c = (c << 6) | (b & 0x3F);
        (*p)++;
    }
    return c ? c : '?';
}
/* encodes c into out[], returns its length */
static uint32_t cs_put(uint32_t c, uint32_t mib, uint8_t *out)
{
    if (cs_utf8(mib)) {
        if (c < 0x80) { out[0] = (uint8_t)c; return 1; }
        if (c < 0x800) { out[0] = 0xC0 | (c >> 6); out[1] = 0x80 | (c & 0x3F); return 2; }
        if (c < 0x10000) {
            out[0] = 0xE0 | (c >> 12); out[1] = 0x80 | ((c >> 6) & 0x3F); out[2] = 0x80 | (c & 0x3F);
            return 3;
        }
        out[0] = 0xF0 | (c >> 18); out[1] = 0x80 | ((c >> 12) & 0x3F);
        out[2] = 0x80 | ((c >> 6) & 0x3F); out[3] = 0x80 | (c & 0x3F);
        return 4;
    }
    if (c == 0x20AC && mib == 2252) { out[0] = 0x80; return 1; }
    out[0] = (uint8_t)(c < (mib == 3 ? 0x80u : 0x100u) ? c : '?');
    return 1;
}
static uint32_t cs_end(uint32_t src, uint32_t len)
{
    return len == 0xFFFFFFFFu ? 0xFFFFFFFFu : src + len;
}
static uint32_t cs_size(qrx_mos_t *m)
{
    uint32_t p = QRX_R(3), end = cs_end(p, QRX_R(4)), c, n = 1;
    uint8_t tmp[4];
    if (!p)
        return 0;
    while ((c = cs_next(m, &p, end, QRX_R(5))) != 0)
        n += cs_put(c, QRX_R(6), tmp);
    return n;
}
static uint32_t cs_convert(qrx_mos_t *m)
{
    uint32_t p = QRX_R(4), end = cs_end(p, QRX_R(5)), dst = QRX_R(6), dlen = QRX_R(7), c, k, n = 0;
    uint8_t tmp[4];
    if (!p || !dst || !dlen || !qrx_mos_valid(m, dst, dlen))
        return 0;
    while ((c = cs_next(m, &p, end, QRX_R(8))) != 0) {
        uint32_t l = cs_put(c, QRX_R(9), tmp);
        if (n + l + 1 > dlen)
            break;
        for (k = 0; k < l; k++)
            qrx_mos_wr8(m, dst + n++, tmp[k]);
    }
    qrx_mos_wr8(m, dst + n, 0);
    return n;
}
static const qrx_mos_func_t charsets_funcs[] = {
    { -78, "GetByteSize", cs_size, 1 },
    { -84, "ConvertTagList", cs_convert, 1 },
    { -400, "", 0, 0 },
};
const qrx_mos_libdef_t qrx_mos_charsets_lib = {
    "charsets.library", 51, 0, 256, charsets_funcs, sizeof(charsets_funcs) / sizeof(charsets_funcs[0])
};
/* layers.library: the windows' layers are AROS' own; programs that open it (LumiGram) start */
/* (QRXOS3 implements it now: qrx_mos_gui.c, regions and off-screen layers) */
/* amigaguide.library: no AmigaGuide viewer; help windows do not open (AmiArcadia needs it to start) */
STUB(qrx_mos_amigaguide_lib, "amigaguide.library", 40, 330);
