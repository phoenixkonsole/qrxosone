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
static const qrx_mos_func_t wb_funcs[] = {
    { -48, "AddAppWindowA", wb_add, 0 },
    { -54, "RemoveAppWindow", wb_remove, 0 },
    { -60, "AddAppIconA", wb_add, 0 },
    { -66, "RemoveAppIcon", wb_remove, 0 },
    { -72, "AddAppMenuItemA", wb_add, 0 },
    { -78, "RemoveAppMenuItem", wb_remove, 0 },
    { -168, "", 0, 0 },
};
const qrx_mos_libdef_t qrx_mos_workbench_lib = {
    "workbench.library", 51, 0, 256, wb_funcs, sizeof(wb_funcs) / sizeof(wb_funcs[0])
};
/* keymap.library: qrx_mos_gui.c (MapRawKey, MapRawKeyUCS4 on the host's keymap) */
STUB(qrx_mos_clipboard_lib, "clipboard.library", 51, 120);
STUB(qrx_mos_usergroup_lib, "usergroup.library", 4, 600);
STUB(qrx_mos_tinygl_lib, "tinygl.library", 51, 3000);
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
const qrx_mos_libdef_t qrx_mos_random_lib = { "random.library", 51, 0, 256, random_funcs, 2 };
STUB(qrx_mos_openurl_lib, "openurl.library", 7, 120);
STUB(qrx_mos_charsets_lib, "charsets.library", 51, 400);
/* layers.library: the windows' layers are AROS' own; programs that open it (LumiGram) start */
/* (QRXOS3 implements it now: qrx_mos_gui.c, regions and off-screen layers) */
/* amigaguide.library: no AmigaGuide viewer; help windows do not open (AmiArcadia needs it to start) */
STUB(qrx_mos_amigaguide_lib, "amigaguide.library", 40, 330);
