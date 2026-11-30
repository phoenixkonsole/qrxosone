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

STUB(qrx_mos_icon_lib, "icon.library", 51, 204);
STUB(qrx_mos_workbench_lib, "workbench.library", 51, 168);
STUB(qrx_mos_asl_lib, "asl.library", 51, 96);
STUB(qrx_mos_keymap_lib, "keymap.library", 51, 84);
STUB(qrx_mos_clipboard_lib, "clipboard.library", 51, 120);
STUB(qrx_mos_usergroup_lib, "usergroup.library", 4, 600);
STUB(qrx_mos_tinygl_lib, "tinygl.library", 51, 3000);
STUB(qrx_mos_screennotify_lib, "screennotify.library", 1, 120);
STUB(qrx_mos_random_lib, "random.library", 51, 120);
STUB(qrx_mos_openurl_lib, "openurl.library", 7, 120);
STUB(qrx_mos_charsets_lib, "charsets.library", 51, 400);
