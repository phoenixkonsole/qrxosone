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

/* icon.library: no icons on disk here; GetDefDiskObject and GetDiskObjectNew give an empty
 * struct DiskObject of the type asked for (SDL reads do_Type for its AppIcon) */
static uint32_t i_defdiskobject(qrx_mos_t *m)
{
    uint32_t d = qrx_mos_alloc(m, 80, 1u << 16);
    if (d) {
        qrx_mos_wr16(m, d, 0xE310);                  /* WB_DISKMAGIC */
        qrx_mos_wr16(m, d + 2, 1);                   /* WB_DISKVERSION */
        qrx_mos_wr8(m, d + 48, (uint8_t)QRX_D(0));   /* do_Type (WBTOOL) */
        qrx_mos_wr32(m, d + 58, 0x80000000u);        /* NO_ICON_POSITION */
        qrx_mos_wr32(m, d + 62, 0x80000000u);
        qrx_mos_wr32(m, d + 74, 4096);
    }
    return d;
}

static uint32_t i_diskobjectnew(qrx_mos_t *m)
{
    uint32_t d = i_defdiskobject(m);
    if (d)
        qrx_mos_wr8(m, d + 48, 3);
    return d;
}

static uint32_t i_freediskobject(qrx_mos_t *m)
{
    if (QRX_A(0) && qrx_mos_alloc_size(m, QRX_A(0)))
        qrx_mos_dealloc(m, QRX_A(0));
    return 0;
}

static const qrx_mos_func_t qrx_mos_icon_lib_funcs[] = {
    { -90, "FreeDiskObject", i_freediskobject, 0 },
    { -120, "GetDefDiskObject", i_defdiskobject, 0 },
    { -132, "GetDiskObjectNew", i_diskobjectnew, 0 },
    { -204, "", 0, 0 },
};
const qrx_mos_libdef_t qrx_mos_icon_lib = { "icon.library", 51, 0, 256, qrx_mos_icon_lib_funcs, 4 };
STUB(qrx_mos_workbench_lib, "workbench.library", 51, 168);
STUB(qrx_mos_asl_lib, "asl.library", 51, 96);
/* keymap.library MapRawKey(event a0, buffer a1, length d1, keymap a2): the US keymap's
 * printable keys, Return, Tab, Backspace, Escape; key-up events give nothing */
static uint32_t k_maprawkey(qrx_mos_t *m)
{
    static const char lower[0x41] =
        "`1234567890-=\\\0" "0qwertyuiop[]\0" "123asdfghjkl;'\0\0" "456\0zxcvbnm,./\0" ".789 ";
    static const char upper[0x41] =
        "~!@#$%^&*()_+|\0" "0QWERTYUIOP{}\0" "123ASDFGHJKL:\"\0\0" "456\0ZXCVBNM<>?\0" ".789 ";
    uint32_t ev = QRX_A(0), buf = QRX_A(1), len = QRX_D(1);
    uint16_t code, qual;
    char c = 0;
    if (!ev || !buf || !len)
        return 0;
    code = qrx_mos_rd16(m, ev + 6);
    qual = qrx_mos_rd16(m, ev + 8);
    if (code & 0x80)
        return 0;
    if (code < 0x41)
        c = (qual & 3) ? upper[code] : lower[code];
    else if (code == 0x41) c = 8;
    else if (code == 0x42) c = 9;
    else if (code == 0x43 || code == 0x44) c = 13;
    else if (code == 0x45) c = 27;
    else if (code == 0x46) c = 127;
    if (!c)
        return 0;
    qrx_mos_wr8(m, buf, (uint8_t)c);
    return 1;
}

static const qrx_mos_func_t qrx_mos_keymap_lib_funcs[] = {
    { -42, "MapRawKey", k_maprawkey, 0 },
    { -84, "", 0, 0 },
};
const qrx_mos_libdef_t qrx_mos_keymap_lib = { "keymap.library", 51, 0, 256, qrx_mos_keymap_lib_funcs, 2 };
STUB(qrx_mos_clipboard_lib, "clipboard.library", 51, 120);
STUB(qrx_mos_usergroup_lib, "usergroup.library", 4, 600);
STUB(qrx_mos_tinygl_lib, "tinygl.library", 51, 3000);
STUB(qrx_mos_screennotify_lib, "screennotify.library", 1, 120);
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
const qrx_mos_libdef_t qrx_mos_random_lib = { "random.library", 51, 0, 256, random_funcs, 2 };
STUB(qrx_mos_openurl_lib, "openurl.library", 7, 120);
STUB(qrx_mos_charsets_lib, "charsets.library", 51, 400);
