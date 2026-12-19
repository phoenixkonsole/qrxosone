/*
 * QRXOS3: ReAction, BOOPSI and datatypes pictures for AmigaOS 3 programs, on QRXOS4's classes.
 *
 * QRXOS4 has the ReAction classes (qrx_os4_reaction.c: window.class, layout.gadget, button.gadget,
 * listbrowser.gadget, chooser.gadget, label.image...), a guest BOOPSI (qrx_os4_boopsi.c: rootclass,
 * imageclass, gadgetclass, MakeClass...) and the datatypes pictures (qrx_os4_gfx.c). They draw
 * their gadgets themselves and open their windows through QRXMorphOS' intuition, so they need no
 * AmigaOS 4 file and none of the tables generated from its SDK (qrx_os4.c). This file is what they
 * need of qrx_os4.c, for 68k callers:
 *
 *   - their arguments: an AmigaOS 4 method takes (interface, arg1, arg2...); a 68k call has them in
 *     registers. Each call here lays the registers out in that order (qrx_os4_arg).
 *   - the class libraries (window.class, gadgets/layout.gadget, images/label.image...) as libraries
 *     with the classic vectors (X_GetClass at -30, the node functions of listbrowser, chooser and
 *     clicktab, layout's RethinkLayout...) and the class in cl_Class (offset 36, struct ClassLibrary);
 *   - intuition's BOOPSI vectors (NewObjectA, DisposeObject, SetAttrsA, GetAttr, SetGadgetAttrsA,
 *     DoGadgetMethodA, MakeClass, AddClass, FreeClass, DrawImage, DrawImageState, RefreshGList) for
 *     these objects; everything else goes on to QRXMorphOS' intuition (Zune's MUI objects, windows);
 *   - DoMethod() of a 68k program calls the class' h_Entry with A0 class, A2 object, A1 message:
 *     the system classes' h_Entry lie in the extension window (ext68), a program's own class is 68k
 *     code that QRXMorphOS runs (qrx_mos_call_ppc in 68k mode);
 *   - datatypes.library for pictures (PNG, JPEG where built with it).
 */
#include "qrx_os3.h"
#include "qrx_os4.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))

int qrx_os4_reaction_method(qrx_mos_t *m, qrx_os4_t *o, const char *lib, const char *name, uint32_t *r);
int qrx_os4_reaction_known(const char *name);

static qrx_os4_t os4;
static uint32_t args[12];            /* the current call's arguments, AmigaOS 4 order (0: interface) */
#define ENTRY_LIB 0x900u             /* the system classes' h_Entry: QRX_MOS_MAGIC_LIB(0x900, 4 * n) */

/* ------------------------------------------------------- what qrx_os4.c gives the classes */

uint32_t qrx_os4_arg(qrx_mos_t *m, unsigned n)
{
    (void)m;
    return n < 12 ? args[n] : 0;
}

uint32_t qrx_os4_varargs(qrx_mos_t *m)
{
    (void)m;
    return 0;   /* 68k programs pass tag lists by pointer: only the ...A forms are called here */
}

uint32_t qrx_os4_tag_value(qrx_mos_t *m, uint32_t list, uint32_t tag, uint32_t def)
{
    uint32_t i;
    for (i = 0; list && i < 256; i++) {
        uint32_t t = RD32(list + i * 8u);
        if (t == 0)
            break;
        if (t == 2) {                           /* TAG_MORE */
            list = RD32(list + i * 8u + 4u);
            i = (uint32_t)-1;
            continue;
        }
        if (t == tag)
            return RD32(list + i * 8u + 4u);
    }
    return def;
}

static int lib_index(qrx_mos_t *m, const char *name)
{
    uint32_t i;
    const char *b = strrchr(name, '/');
    b = b ? b + 1 : name;
    for (i = 0; i < m->nlibs; i++)
        if (!strcmp(m->libs[i].def->name, b))
            return (int)i;
    return -1;
}

uint32_t qrx_os4_mos_call(qrx_mos_t *m, const char *lib, int32_t lvo, const uint32_t d[8], const uint32_t a[6])
{
    int li = lib_index(m, lib), i;
    uint32_t r, save[16], saved_args[12];
    if (li < 0)
        return 0;
    /* (the caller's own registers stay as they were: a nested call must not change them) */
    for (i = 0; i < 16; i++)
        save[i] = qrx_mos_reg(m, (unsigned)i * 4u);
    memcpy(saved_args, args, sizeof(args));
    for (i = 0; i < 8; i++)
        if (d && d[i] != 0xFFFFFFFFu)
            qrx_mos_setreg(m, QRX_MOS_EH_D(i), d[i]);
    for (i = 0; i < 6; i++)
        if (a && a[i] != 0xFFFFFFFFu)
            qrx_mos_setreg(m, QRX_MOS_EH_A(i), a[i]);
    qrx_mos_setreg(m, QRX_MOS_EH_A(6), m->libs[li].base);
    r = qrx_mos_lib_call(m, (uint32_t)li, lvo);
    for (i = 0; i < 16; i++)
        qrx_mos_setreg(m, (unsigned)i * 4u, save[i]);
    memcpy(args, saved_args, sizeof(args));
    return r;
}

/* OpenLibrary of a class (window.class, gadgets/layout.gadget): the library base */
uint32_t qrx_os4_open(qrx_mos_t *m, qrx_os4_t *o, const char *lib, const char *iface, uint32_t *base)
{
    int li = lib_index(m, lib);
    (void)o;
    (void)iface;
    if (base)
        *base = li >= 0 ? m->libs[li].base : 0;
    return li >= 0 ? m->libs[li].base : 0;
}

int qrx_os4_in_image(uint32_t a)
{
    (void)a;
    return 0;
}

/* ------------------------------------------------------------- the class libraries */

/* a vector: the AmigaOS 4 method name and the registers of its arguments in order
 * (0-7 D0-D7, 8-15 A0-A7) */
typedef struct {
    int16_t lvo;
    const char *name;
    uint8_t regs[8];
    uint8_t n;
} vec_t;

#define R0(x) { 0 }, 0
#define D(n) (n)
#define A(n) (8 + (n))

static const vec_t v_getclass[] = { { -30, "_GetClass", { 0 }, 0 } };
/* speedbar.gadget (AmigaOS 3.2): the node functions; AllocSpeedButtonNodeA(number D0, tags A0)
 * passes its tags first, as qrx_os4_reaction.c's Alloc...NodeA take them */
static const vec_t v_speedbar[] = {
    { -30, "_GetClass", { 0 }, 0 },
    { -36, "AllocSpeedButtonNodeA", { A(0), D(0) }, 2 },
    { -42, "FreeSpeedButtonNode", { A(0) }, 1 },
    { -48, "SetSpeedButtonNodeAttrsA", { A(0), A(1) }, 2 },
    { -54, "GetSpeedButtonNodeAttrsA", { A(0), A(1) }, 2 },
};
static const vec_t v_colorwheel[] = { { -42, "_GetClass", { 0 }, 0 } };   /* (V47) */
static const vec_t v_layout[] = {
    { -30, "_GetClass", { 0 }, 0 },
    { -36, "ActivateLayoutGadget", { A(0), A(1), A(2), D(0) }, 4 },
    { -42, "FlushLayoutDomainCache", { A(0) }, 1 },
    { -48, "RethinkLayout", { A(0), A(1), A(2), D(0) }, 4 },
    { -54, "LayoutLimits", { A(0), A(1), A(2), A(3) }, 4 },
    { -60, "PAGE_GetClass", { 0 }, 0 },
    { -66, "SetPageGadgetAttrsA", { A(0), A(1), A(2), A(3), A(4) }, 5 },
    { -72, "RefreshPageGadget", { A(0), A(1), A(2), A(3) }, 4 },
};
static const vec_t v_listbrowser[] = {
    { -30, "_GetClass", { 0 }, 0 },
    { -36, "AllocListBrowserNodeA", { D(0), A(0) }, 2 },
    { -42, "FreeListBrowserNode", { A(0) }, 1 },
    { -48, "SetListBrowserNodeAttrsA", { A(0), A(1) }, 2 },
    { -54, "GetListBrowserNodeAttrsA", { A(0), A(1) }, 2 },
    { -60, "ListBrowserSelectAll", { A(0) }, 1 },
    { -66, "ShowListBrowserNodeChildren", { A(0), D(0) }, 2 },
    { -72, "HideListBrowserNodeChildren", { A(0) }, 1 },
    { -78, "ShowAllListBrowserChildren", { A(0) }, 1 },
    { -84, "HideAllListBrowserChildren", { A(0) }, 1 },
    { -90, "FreeListBrowserList", { A(0) }, 1 },
    { -96, "AllocLBColumnInfoA", { D(0), A(0) }, 2 },
    { -102, "SetLBColumnInfoAttrsA", { A(1), A(0) }, 2 },
    { -108, "GetLBColumnInfoAttrsA", { A(1), A(0) }, 2 },
    { -114, "FreeLBColumnInfo", { A(0) }, 1 },
    { -120, "ListBrowserClearAll", { A(0) }, 1 },
};
static const vec_t v_chooser[] = {
    { -30, "_GetClass", { 0 }, 0 },
    { -36, "AllocChooserNodeA", { A(0) }, 1 },
    { -42, "FreeChooserNode", { A(0) }, 1 },
    { -48, "SetChooserNodeAttrsA", { A(0), A(1) }, 2 },
    { -54, "GetChooserNodeAttrsA", { A(0), A(1) }, 2 },
};
static const vec_t v_clicktab[] = {
    { -30, "_GetClass", { 0 }, 0 },
    { -36, "AllocClickTabNodeA", { A(0) }, 1 },
    { -42, "FreeClickTabNode", { A(0) }, 1 },
    { -48, "SetClickTabNodeAttrsA", { A(0), A(1) }, 2 },
    { -54, "GetClickTabNodeAttrsA", { A(0), A(1) }, 2 },
};
static const vec_t v_radiobutton[] = {
    { -30, "_GetClass", { 0 }, 0 },
    { -36, "AllocRadioButtonNodeA", { A(0) }, 1 },
    { -42, "FreeRadioButtonNode", { A(0) }, 1 },
    { -48, "SetRadioButtonNodeAttrsA", { A(0), A(1) }, 2 },
    { -54, "GetRadioButtonNodeAttrsA", { A(0), A(1) }, 2 },
};
/* datatypes.library (its fd): the picture functions qrx_os4_gfx.c has */
extern uint32_t qrx_os4_dt_class;
int qrx_os4_dt_dispatch(qrx_mos_t *m, uint32_t obj, uint32_t msg, uint32_t *r);

static const vec_t v_datatypes[] = {
    { -36, "ObtainDataTypeA", { D(0), A(0), A(1) }, 3 },
    { -42, "ReleaseDataType", { A(0) }, 1 },
    { -48, "NewDTObjectA", { D(0), A(0) }, 2 },
    { -54, "DisposeDTObject", { A(0) }, 1 },
    { -60, "SetDTAttrsA", { A(0), A(1), A(2), A(3) }, 4 },
    { -66, "GetDTAttrsA", { A(0), A(2) }, 2 },
    { -72, "AddDTObject", { A(0), A(1), A(2), D(0) }, 4 },
    { -78, "RefreshDTObjectA", { A(0), A(1), A(2), A(3) }, 4 },
    { -90, "DoDTMethodA", { A(0), A(1), A(2), A(3) }, 4 },
    { -126, "DrawDTObjectA", { A(0), A(1), D(0), D(1), D(2), D(3), D(4), D(5) }, 8 },
    { -96, "#Dispatch", { 0 }, 0 },     /* (no function: the h_Entry of the picture objects' class) */
};

/* Picasso96API.library (its fd; qrx_os4_gfx.c's p96 functions: bitmaps in guest memory, screens
 * and windows through QRXMorphOS' intuition) */
static const vec_t v_p96[] = {
    { -30, "p96AllocBitMap", { D(0), D(1), D(2), D(3), A(0), D(7) }, 6 },
    { -36, "p96FreeBitMap", { A(0) }, 1 },
    { -42, "p96GetBitMapAttr", { A(0), D(0) }, 2 },
    { -48, "p96LockBitMap", { A(0), A(1), D(0) }, 3 },
    { -54, "p96UnlockBitMap", { A(0), D(0) }, 2 },
    { -60, "p96BestModeIDTagList", { A(0) }, 1 },
    { -66, "p96RequestModeIDTagList", { A(0) }, 1 },
    { -72, "p96AllocModeListTagList", { A(0) }, 1 },
    { -78, "p96FreeModeList", { A(0) }, 1 },
    { -84, "p96GetModeIDAttr", { D(0), D(1) }, 2 },
    { -90, "p96OpenScreenTagList", { A(0) }, 1 },
    { -96, "p96CloseScreen", { A(0) }, 1 },
    { -102, "p96WritePixelArray", { A(0), D(0), D(1), A(1), D(2), D(3), D(4), D(5) }, 8 },
    { -108, "p96ReadPixelArray", { A(0), D(0), D(1), A(1), D(2), D(3), D(4), D(5) }, 8 },
    { -114, "p96WritePixel", { A(1), D(0), D(1), D(2) }, 4 },
    { -120, "p96ReadPixel", { A(1), D(0), D(1) }, 3 },
    { -126, "p96RectFill", { A(1), D(0), D(1), D(2), D(3), D(4) }, 6 },
    { -180, "p96GetRTGDataTagList", { A(0) }, 1 },
    { -186, "p96GetBoardDataTagList", { D(0), A(0) }, 2 },
    { -192, "p96EncodeColor", { D(0), D(1) }, 2 },
};

typedef struct {
    const char *libname;   /* as opened: "layout.gadget" */
    const char *short_;    /* qrx_os4_reaction.c's library name: "layout" */
    const vec_t *v;
    unsigned nv;
    int gfx;               /* qrx_os4_gfx_method instead of qrx_os4_reaction_method */
} blib_t;

#define V(x) x, sizeof(x) / sizeof(x[0])
static const blib_t blibs[] = {
    { "window.class", "window", V(v_getclass), 0 },
    { "layout.gadget", "layout", V(v_layout), 0 },
    { "button.gadget", "button", V(v_getclass), 0 },
    { "label.image", "label", V(v_getclass), 0 },
    { "string.gadget", "string", V(v_getclass), 0 },
    { "integer.gadget", "integer", V(v_getclass), 0 },
    { "checkbox.gadget", "checkbox", V(v_getclass), 0 },
    { "chooser.gadget", "chooser", V(v_chooser), 0 },
    { "listbrowser.gadget", "listbrowser", V(v_listbrowser), 0 },
    { "clicktab.gadget", "clicktab", V(v_clicktab), 0 },
    { "space.gadget", "space", V(v_getclass), 0 },
    { "scroller.gadget", "scroller", V(v_getclass), 0 },
    { "slider.gadget", "slider", V(v_getclass), 0 },
    { "fuelgauge.gadget", "fuelgauge", V(v_getclass), 0 },
    { "getfile.gadget", "getfile", V(v_getclass), 0 },
    { "getfont.gadget", "getfont", V(v_getclass), 0 },
    { "getscreenmode.gadget", "getscreenmode", V(v_getclass), 0 },
    { "radiobutton.gadget", "radiobutton", V(v_radiobutton), 0 },
    { "texteditor.gadget", "texteditor", V(v_getclass), 0 },
    { "palette.gadget", "palette", V(v_getclass), 0 },
    { "bitmap.image", "bitmap", V(v_getclass), 0 },
    { "glyph.image", "glyph", V(v_getclass), 0 },
    { "bevel.image", "bevel", V(v_getclass), 0 },
    { "penmap.image", "penmap", V(v_getclass), 0 },
    { "drawlist.image", "drawlist", V(v_getclass), 0 },
    { "requester.class", "requester", V(v_getclass), 0 },
    { "arexx.class", "arexx", V(v_getclass), 0 },
    { "getcolor.gadget", "getcolor", V(v_getclass), 0 },
    { "speedbar.gadget", "speedbar", V(v_speedbar), 0 },
    { "virtual.gadget", "virtual", V(v_getclass), 0 },
    { "datebrowser.gadget", "datebrowser", V(v_getclass), 0 },
    { "sketchboard.gadget", "sketchboard", V(v_getclass), 0 },
    { "filler.image", "filler", V(v_getclass), 0 },
    /* colorwheel's ConvertHSBToRGB/ConvertRGBToHSB (-30, -36) are answered in qrx_os3_bridge_call */
    { "colorwheel.gadget", "colorwheel", V(v_colorwheel), 0 },
    { "gradientslider.gadget", "gradientslider", V(v_getclass), 0 },
    { "datatypes.library", "datatypes", V(v_datatypes), 1 },
    /* "datatypes/picture.datatype": ObtainEngine (-30) and cl_Class give the built-in picture
     * class, the superclass of 68k picture datatypes (qrx_os3_dt68.c); QRXOS3 only */
    { "picture.datatype", "picture", V(v_getclass), 1 },
    { "Picasso96API.library", "Picasso96API", V(v_p96), 1 },
};
#define NBLIBS (sizeof(blibs) / sizeof(blibs[0]))
void qrx_os3_bridge_defs(void);

/* their library definitions: no functions of their own (lib_override answers every vector), the
 * vectors up to the last one known, 64 bytes of base (struct ClassLibrary: cl_Class at 36) */
static qrx_mos_func_t blib_funcs[NBLIBS][1];
qrx_mos_libdef_t qrx_os3_blib_defs[NBLIBS];
const unsigned qrx_os3_nblibs = NBLIBS;

static const blib_t *blib_of(qrx_mos_t *m, uint32_t libi)
{
    uintptr_t d, b0 = (uintptr_t)&qrx_os3_blib_defs[0];
    if (libi >= m->nlibs)
        return NULL;
    /* (an index from the address: this runs before every library call of a 68k program) */
    d = (uintptr_t)m->libs[libi].def;
    if (d < b0 || d >= (uintptr_t)&qrx_os3_blib_defs[NBLIBS] || (d - b0) % sizeof(qrx_os3_blib_defs[0]))
        return NULL;
    return &blibs[(d - b0) / sizeof(qrx_os3_blib_defs[0])];
}

/* called before qrx_mos_init (qrx_mos_libs.c appends these definitions to the library list) */
/* QRXMorphOS (MorphOS programs with ReAction, AmiArcadiaMOS): the class libraries only; its own
 * datatypes.library and Picasso96API.library stay */
unsigned qrx_os3_bridge_reaction_defs(const qrx_mos_libdef_t **out, unsigned max)
{
    unsigned k, n = 0;
    qrx_os3_bridge_defs();
    for (k = 0; k < NBLIBS && n < max; k++)
        if (!blibs[k].gfx)
            out[n++] = &qrx_os3_blib_defs[k];
    return n;
}

void qrx_os3_bridge_defs(void)
{
    unsigned k, i;
    for (k = 0; k < NBLIBS; k++) {
        int16_t last = -30;
        for (i = 0; i < blibs[k].nv; i++)
            if (blibs[k].v[i].lvo < last)
                last = blibs[k].v[i].lvo;
        blib_funcs[k][0].lvo = last;
        blib_funcs[k][0].name = "";
        blib_funcs[k][0].fn = NULL;
        qrx_os3_blib_defs[k].name = blibs[k].libname;
        qrx_os3_blib_defs[k].version = blibs[k].gfx ? 45 : 47;
        qrx_os3_blib_defs[k].revision = 1;
        qrx_os3_blib_defs[k].pos_size = 64;
        qrx_os3_blib_defs[k].funcs = blib_funcs[k];
        qrx_os3_blib_defs[k].nfuncs = 1;
    }
}

static uint32_t reg(qrx_mos_t *m, uint8_t r)
{
    return qrx_mos_reg(m, r < 8 ? QRX_MOS_EH_D(r) : QRX_MOS_EH_A(r - 8));
}

/* Picasso96 screens for 68k programs (FireFront): p96BestModeIDTagList asks cybergraphics for its
 * best RTG mode (so the screen on it is chunky, see c_bestcmodeidtaglist), p96OpenScreenTagList
 * opens an intuition screen with the P96SA_ tags as SA_ tags, p96GetModeIDAttr describes that
 * mode in the depth the program asked for (8 bits: CLUT). QRXOS4 keeps its windows on the
 * Workbench (qrx_os4_gfx.c). */
static uint32_t p96_id, p96_w, p96_h, p96_d;
static uint32_t p96_scr[4], p96_scrbm[4][2];     /* screens p96OpenScreenTagList opened at 8 bits, their BitMaps */
#define P96_MAXBM 1024     /* (FireFront: well over 64, its sprites turned in every direction) */
static uint32_t p96_bm[P96_MAXBM], p96_bmw[P96_MAXBM], p96_bmh[P96_MAXBM];   /* 8-bit BitMaps p96AllocBitMap got from graphics */

static uint32_t p96_tag(uint32_t t)
{
    uint32_t n = t - 0x80020060u;                  /* P96SA_Dummy */
    if (n >= 1 && n <= 0x13) return 0x80000020u + n;   /* Left .. DClip: SA_ in the same order */
    switch (n) {
    case 0x14: return 0x80000036u;                 /* ShowTitle */
    case 0x15: return 0x80000037u;                 /* Behind */
    case 0x16: return 0x80000038u;                 /* Quiet */
    case 0x17: return 0x80000039u;                 /* AutoScroll */
    case 0x18: return 0x8000003Au;                 /* Pens */
    case 0x19: return 0x80000040u;                 /* SharePens */
    case 0x1a: return 0x80000041u;                 /* BackFill */
    case 0x1b: return 0x80000043u;                 /* Colors32 */
    case 0x1c: return 0x80000044u;                 /* VideoControl */
    case 0x25: return 0x8000003Fu;                 /* Exclusive */
    }
    return 0;                                      /* RGBFormat, NoSprite, ...: none */
}

static int os3_p96(qrx_mos_t *m, const char *name, const uint32_t *arg, uint32_t *r)
{
    uint32_t list, out, n = 0, guard = 0, d[8], a[6], i;
    for (i = 0; i < 8; i++) d[i] = 0xFFFFFFFFu;
    for (i = 0; i < 6; i++) a[i] = 0xFFFFFFFFu;
    if (!strcmp(name, "p96BestModeIDTagList")) {
        uint32_t w = 0, h = 0, dp = 8;
        for (list = arg[1]; list && guard++ < 64;) {
            uint32_t t = RD32(list), v = RD32(list + 4);
            if (t == 0) break;
            if (t == 2) { list = v; continue; }
            if (t == 0x80000063u) w = v;           /* P96BIDTAG_NominalWidth */
            else if (t == 0x80000064u) h = v;      /* NominalHeight */
            else if (t == 0x80000065u) dp = v;     /* Depth */
            list += 8;
        }
        out = qrx_mos_alloc(m, 32, 1);
        if (!out) return 0;
        WR32(out, 0x80050000u); WR32(out + 4, dp);           /* CYBRBIDTG_Depth */
        WR32(out + 8, 0x80050001u); WR32(out + 12, w ? w : 640);
        WR32(out + 16, 0x80050002u); WR32(out + 20, h ? h : 480);
        WR32(out + 24, 0);
        a[0] = out;
        *r = qrx_os4_mos_call(m, "cybergraphics.library", -60, d, a);
        if (*r == 0xFFFFFFFFu) *r = 0;             /* INVALID_ID */
        p96_id = *r; p96_w = w; p96_h = h; p96_d = dp;
        return 1;
    }
    if (!strcmp(name, "p96OpenScreenTagList")) {
        out = qrx_mos_alloc(m, 8 * 48, 1);
        if (!out) return 0;
        for (list = arg[1]; list && guard++ < 128 && n < 46;) {
            uint32_t t = RD32(list), v = RD32(list + 4), st;
            if (t == 0) break;
            if (t == 2) { list = v; continue; }
            if (t == 3) { list += 8 * (v + 1); continue; }
            list += 8;
            if (t == 1 || !(st = p96_tag(t))) continue;
            WR32(out + n * 8, st); WR32(out + n * 8 + 4, v); n++;
        }
        WR32(out + n * 8, 0);
        a[0] = 0; a[1] = out;
        *r = qrx_os4_mos_call(m, "intuition.library", -612, d, a);   /* OpenScreenTagList */
        for (i = 0; *r && i < n; i++)
            if (RD32(out + i * 8) == 0x80000025u && RD32(out + i * 8 + 4) <= 8) {   /* SA_Depth */
                unsigned k;
                for (k = 0; k < 4 && p96_scr[k]; k++) ;
                if (k < 4) { p96_scr[k] = *r; p96_scrbm[k][0] = RD32(*r + 88); p96_scrbm[k][1] = *r + 184; }
                if (m->trace) qrx_mos_log(m, "p96OpenScreenTagList: %08x at 8 bits, BitMap %08x", *r, RD32(*r + 88));
            }
        return 1;
    }
    if (!strcmp(name, "p96CloseScreen")) {
        for (i = 0; i < 4; i++)
            if (p96_scr[i] == arg[1]) p96_scr[i] = p96_scrbm[i][0] = p96_scrbm[i][1] = 0;
        a[0] = arg[1];
        *r = qrx_os4_mos_call(m, "intuition.library", -66, d, a);    /* CloseScreen */
        return 1;
    }
    if (!strcmp(name, "p96AllocBitMap") && arg[3] <= 8 && (arg[6] == 0 || arg[6] == 1)) {
        /* (SizeX, SizeY, Depth, Flags, Friend, RGBFormat NONE/CLUT): graphics' own BitMap, so that
         * WritePixel, BltBitMap and the RastPorts on it work as for any other one */
        for (i = 0; i < P96_MAXBM && p96_bm[i]; i++) ;
        if (i == P96_MAXBM) return 0;
        d[0] = arg[1]; d[1] = arg[2]; d[2] = arg[3]; a[0] = arg[5];
        d[3] = arg[4] | 0x80u;      /* BMF_SPECIALFMT (LUT8): a host bitmap, not QRXOS3's planar one */
        *r = qrx_os4_mos_call(m, "graphics.library", -918, d, a);   /* AllocBitMap */
        if (*r) { p96_bm[i] = *r; p96_bmw[i] = arg[1]; p96_bmh[i] = arg[2]; qrx_os4_gfx_forget(*r); }
        if (m->trace) qrx_mos_log(m, "p96AllocBitMap(%u, %u, %u) -> %08x (graphics)", arg[1], arg[2], arg[3], *r);
        return 1;
    }
    if (!strcmp(name, "p96FreeBitMap") && arg[1]) {
        for (i = 0; i < P96_MAXBM; i++)
            if (p96_bm[i] == arg[1]) {
                p96_bm[i] = 0;
                a[0] = arg[1];
                *r = qrx_os4_mos_call(m, "graphics.library", -924, d, a);   /* FreeBitMap */
                return 1;
            }
        return 0;
    }
    if (!strcmp(name, "p96LockBitMap") && arg[1]) {
        for (i = 0; i < 4; i++)
            if (p96_scr[i] && (arg[1] == p96_scrbm[i][0] || arg[1] == p96_scrbm[i][1])) { *r = 0; return 1; }
        for (i = 0; i < P96_MAXBM; i++)
            if (p96_bm[i] == arg[1]) { *r = 0; return 1; }   /* no memory to lock: the program draws through graphics */
        return 0;
    }
    if (!strcmp(name, "p96GetBitMapAttr") && arg[1]) {
        for (i = 0; i < P96_MAXBM; i++)
            if (p96_bm[i] && p96_bm[i] == arg[1]) {
                uint32_t v[9] = { p96_bmw[i], p96_bmh[i], 8, 0, p96_bmw[i], 1, 8, 1, 1 };
                *r = arg[2] < 9 ? v[arg[2]] : 0;
                return 1;
            }
        /* the BitMap of an 8-bit screen: CLUT (WIDTH, HEIGHT, DEPTH, MEMORY, BYTESPERROW,
         * BYTESPERPIXEL, BITSPERPIXEL, RGBFORMAT, ISP96) */
        for (i = 0; i < 4; i++)
            if (p96_scr[i] && (arg[1] == p96_scrbm[i][0] || arg[1] == p96_scrbm[i][1])) {
                uint32_t w = (uint16_t)qrx_mos_rd16(m, p96_scr[i] + 12), h = (uint16_t)qrx_mos_rd16(m, p96_scr[i] + 14);
                uint32_t v[9] = { w, h, 8, 0, w, 1, 8, 1, 1 };
                *r = arg[2] < 9 ? v[arg[2]] : 0;
                if (m->trace) qrx_mos_log(m, "p96GetBitMapAttr(%08x, %u) -> %u (8-bit screen)", arg[1], arg[2], *r);
                return 1;
            }
        return 0;
    }
    if (!strcmp(name, "p96AllocModeListTagList")) {
        /* a List of struct P96Mode (Node, Description[48], Width 0x3e, Height 0x40, Depth 0x42,
         * DisplayID 0x44): the chunky modes cybergraphics has, at 8, 16 and 24 bits. Built once;
         * p96FreeModeList leaves it alone (Atari800-RTG looks for an 8-bit mode in it). */
        static uint32_t modelist;
        static const uint16_t sz[][2] = { { 320, 240 }, { 320, 256 }, { 640, 480 }, { 800, 600 }, { 1024, 768 } };
        static const uint8_t dep[] = { 8, 16, 24 };
        if (!modelist && (modelist = qrx_mos_alloc(m, 16, 1)) != 0) {
            uint32_t prev = modelist, k, j, q = qrx_mos_alloc(m, 16, 1);
            WR32(modelist + 4, 0);                 /* lh_Tail */
            for (j = 0; q && j < sizeof dep; j++)
                for (k = 0; k < sizeof sz / sizeof sz[0]; k++) {
                    uint32_t node = qrx_mos_alloc(m, 0x48, 1), id, c;
                    char desc[48];
                    if (!node) break;
                    WR32(q, 0x80050000u); WR32(q + 4, dep[j]);
                    WR32(q + 8, 0x80050001u); WR32(q + 12, sz[k][0]);
                    WR32(q + 16, 0x80050002u); WR32(q + 20, sz[k][1]);
                    WR32(q + 24, 0);
                    a[0] = q;
                    id = qrx_os4_mos_call(m, "cybergraphics.library", -60, d, a);
                    if (id == 0xFFFFFFFFu || !id) continue;
                    snprintf(desc, sizeof desc, "QRX: %ux%u %ubit", sz[k][0], sz[k][1], dep[j]);
                    for (c = 0; c < 47 && desc[c]; c++) qrx_mos_wr8(m, node + 0x0e + c, (uint8_t)desc[c]);
                    WR32(node + 10, node + 0x0e);  /* ln_Name */
                    qrx_mos_wr16(m, node + 0x3e, sz[k][0]);
                    qrx_mos_wr16(m, node + 0x40, sz[k][1]);
                    qrx_mos_wr16(m, node + 0x42, dep[j]);
                    WR32(node + 0x44, id);
                    WR32(node + 4, prev);          /* ln_Pred */
                    WR32(prev, node);              /* the List's lh_Head, or the last node's ln_Succ */
                    prev = node;
                }
            WR32(prev, modelist + 4);              /* last ln_Succ: &lh_Tail */
            WR32(modelist + 8, prev);              /* lh_TailPred */
        }
        *r = modelist;
        if (m->trace) qrx_mos_log(m, "p96AllocModeListTagList -> %08x", *r);
        return 1;
    }
    if (!strcmp(name, "p96FreeModeList")) { *r = 0; return 1; }
    if (!strcmp(name, "p96GetModeIDAttr") && p96_id && arg[1] == p96_id && p96_d <= 8) {
        /* WIDTH, HEIGHT, DEPTH, BYTESPERPIXEL, BITSPERPIXEL, RGBFORMAT (CLUT), ISP96, BOARDNUMBER */
        uint32_t v[8] = { p96_w ? p96_w : 640, p96_h ? p96_h : 480, p96_d, 1, 8, 1, 1, 0 };
        *r = arg[2] < 8 ? v[arg[2]] : arg[2] == 8 ? v[0] : 0;     /* STDBYTESPERROW */
        return 1;
    }
    return 0;
}

/* call the AmigaOS 4 method `name` of library `lib` with the 68k registers regs[0..n-1] */
static int call4(qrx_mos_t *m, const char *lib, const char *name, const uint8_t *regs, unsigned n,
                 int gfx, uint32_t *r)
{
    uint32_t saved[12];
    unsigned i;
    int done;
    memcpy(saved, args, sizeof(args));
    memset(args, 0, sizeof(args));
    for (i = 0; i < n && i + 1 < 12; i++)
        args[i + 1] = reg(m, regs[i]);
    *r = 0;
    if ((m->trace_left > 0 && m->cur == m->trace_task) || qrx_mos_tracefn(name)) {
        /* QRX_REACTION_LOG=3: the bridged calls belong to the trace too */
        char t[160];
        int o = snprintf(t, sizeof(t), "bridge %s/%s(", lib, name);
        for (i = 0; i < n && o < (int)sizeof(t) - 12; i++)
            o += snprintf(t + o, sizeof(t) - o, "%s%08x", i ? "," : "", args[i + 1]);
        qrx_mos_log(m, "%s)", t);
        if (strstr(name, "SetGadgetAttrs") || strstr(name, "SetAttrs") || strstr(name, "NewObject")) {
            uint32_t tl = args[strstr(name, "SetGadgetAttrs") ? 4 : strstr(name, "NewObject") ? 3 : 2], g = 0;
            while (tl && g++ < 32) {
                uint32_t tt = qrx_mos_rd32(m, tl), tv = qrx_mos_rd32(m, tl + 4);
                if (!tt)
                    break;
                {
                    char sv[80] = "";
                    if (tv >= 0x1000u && tv < 0x80000000u)
                        qrx_mos_str(m, tv, sv, sizeof(sv));
                    qrx_mos_log(m, "bridge   tag %08x = %08x \"%.40s\"", tt, tv, sv);
                }
                tl = tt == 2 ? tv : tl + 8;
            }
        }
    }
    if (gfx && !strcmp(lib, "Picasso96API") && os3_p96(m, name, args, r))
        done = 1;
    else if (gfx)
        done = qrx_os4_gfx_method(m, &os4, lib, name, r);
    else if (!strcmp(lib, "intuition"))
        done = qrx_os4_boopsi_method(m, &os4, name, r) || qrx_os4_reaction_method(m, &os4, lib, name, r);
    else
        done = qrx_os4_reaction_method(m, &os4, lib, name, r);
    if ((m->trace_left > 0 && m->cur == m->trace_task) || qrx_mos_tracefn(name))
        qrx_mos_log(m, "bridge %s/%s -> %08x%s", lib, name, *r, done ? "" : " (not answered)");
    memcpy(args, saved, sizeof(args));
    return done;
}

/* --------------------------------------------------------------- intuition's BOOPSI */

static const vec_t v_intuition[] = {
    { -636, "NewObjectA", { A(0), A(1), A(2) }, 3 },
    { -642, "DisposeObject", { A(0) }, 1 },
    { -648, "SetAttrsA", { A(0), A(1) }, 2 },
    { -654, "GetAttr", { D(0), A(0), A(1) }, 3 },
    { -660, "SetGadgetAttrsA", { A(0), A(1), A(2), A(3) }, 4 },
    { -678, "MakeClass", { A(0), A(1), A(2), D(0), D(1) }, 5 },
    { -684, "AddClass", { A(0) }, 1 },
    { -708, "RemoveClass", { A(0) }, 1 },
    { -714, "FreeClass", { A(0) }, 1 },
    { -810, "DoGadgetMethodA", { A(0), A(1), A(2), A(3) }, 4 },
    { -114, "DrawImage", { A(0), A(1), D(0), D(1) }, 4 },
    { -618, "DrawImageState", { A(0), A(1), D(0), D(1), D(2), A(2) }, 6 },
    { -432, "RefreshGList", { A(0), A(1), A(2), D(0) }, 4 },
};

/* the objects of these classes (and classes a program made on them) */
static int ours(qrx_mos_t *m, int32_t lvo)
{
    switch (lvo) {
    case -636: {                                /* NewObjectA(class A0, classID A1, tags A2) */
        uint32_t cl = qrx_mos_reg(m, QRX_MOS_EH_A(0)), id = qrx_mos_reg(m, QRX_MOS_EH_A(1));
        char nm[64] = "";
        if (cl)
            return qrx_os4_boopsi_rkind(cl) >= 0 || qrx_os4_boopsi_known_class(cl);
        qrx_mos_str(m, id, nm, sizeof(nm));
        if (!strcmp(nm, "strgclass") || !strcmp(nm, "propgclass"))
            return 0;                           /* a real string or prop gadget: the AROS one */
        return qrx_os4_reaction_known(nm) || !strcmp(nm, "rootclass") || !strcmp(nm, "imageclass") ||
               !strcmp(nm, "gadgetclass") || !strcmp(nm, "buttongclass") || !strcmp(nm, "sysiclass") ||
               qrx_os4_boopsi_public(m, id);  /* a class library's own (TinyDev's dirtree.gadget) */
    }
    case -678: {                                /* MakeClass(id, superID A1, superPtr A2...) */
        uint32_t sp = qrx_mos_reg(m, QRX_MOS_EH_A(2)), sid = qrx_mos_reg(m, QRX_MOS_EH_A(1));
        char nm[64] = "";
        if (sp)
            return qrx_os4_boopsi_known_class(sp);
        qrx_mos_str(m, sid, nm, sizeof(nm));
        return qrx_os4_reaction_known(nm) || !strcmp(nm, "rootclass") || !strcmp(nm, "imageclass") ||
               !strcmp(nm, "gadgetclass") || !strcmp(nm, "buttongclass") || !strcmp(nm, "strgclass") ||
               !strcmp(nm, "propgclass") || qrx_os4_boopsi_public(m, sid);
    }
    case -654:                                  /* GetAttr(id D0, object A0, storage A1) */
        return qrx_os4_boopsi_is_obj(qrx_mos_reg(m, QRX_MOS_EH_A(0)));
    case -684: case -708: case -714:
        return qrx_os4_boopsi_known_class(qrx_mos_reg(m, QRX_MOS_EH_A(0)));
    case -114: case -618:                       /* DrawImage(rp A0, image A1...) */
        return qrx_os4_boopsi_is_obj(qrx_mos_reg(m, QRX_MOS_EH_A(1)));
    default:                                    /* the object in A0 */
        return qrx_os4_boopsi_is_obj(qrx_mos_reg(m, QRX_MOS_EH_A(0)));
    }
}

/* the class of a class library: qrx_os4_reaction.c's X_GetClass */
static uint32_t get_class(qrx_mos_t *m, const blib_t *b)
{
    char nm[48];
    unsigned k;
    uint32_t r;
    for (k = 0; b->short_[k] && k < 30; k++)
        nm[k] = (char)(b->short_[k] >= 'a' && b->short_[k] <= 'z' ? b->short_[k] - 32 : b->short_[k]);
    snprintf(nm + k, sizeof(nm) - k, "_GetClass");
    if (!call4(m, b->short_, nm, NULL, 0, 0, &r))
        r = 0;
    return r;
}

/* colorwheel.gadget's ConvertHSBToRGB(hsb A0, rgb A1) / ConvertRGBToHSB(rgb A0, hsb A1): three
 * ULONGs each (hue, saturation, brightness / red, green, blue), full scale 0xFFFFFFFF */
static void cw_convert(qrx_mos_t *m, int to_rgb, uint32_t in, uint32_t out)
{
    double a = RD32(in) / 4294967295.0, b = RD32(in + 4) / 4294967295.0, c = RD32(in + 8) / 4294967295.0;
    double x, y, z;
    if (!in || !out)
        return;
    if (to_rgb) {                        /* h a, s b, v c */
        double h = a * 6.0, f;
        int i = (int)h % 6;
        double p, q, t;
        f = h - (int)h;
        p = c * (1 - b);
        q = c * (1 - b * f);
        t = c * (1 - b * (1 - f));
        switch (i) {
        case 0: x = c; y = t; z = p; break;
        case 1: x = q; y = c; z = p; break;
        case 2: x = p; y = c; z = t; break;
        case 3: x = p; y = q; z = c; break;
        case 4: x = t; y = p; z = c; break;
        default: x = c; y = p; z = q; break;
        }
    } else {                             /* r a, g b, b c */
        double mx = a > b ? (a > c ? a : c) : (b > c ? b : c);
        double mn = a < b ? (a < c ? a : c) : (b < c ? b : c), d = mx - mn, h = 0;
        if (d > 0) {
            if (mx == a)
                h = (b - c) / d;
            else if (mx == b)
                h = 2 + (c - a) / d;
            else
                h = 4 + (a - b) / d;
            h /= 6;
            if (h < 0)
                h += 1;
        }
        x = h;
        y = mx > 0 ? d / mx : 0;
        z = mx;
    }
    WR32(out, (uint32_t)(x * 4294967295.0));
    WR32(out + 4, (uint32_t)(y * 4294967295.0));
    WR32(out + 8, (uint32_t)(z * 4294967295.0));
}

/* lib_override's part: 1 when the call was one of these libraries' or objects' */
int qrx_os3_bridge_call(qrx_mos_t *m, uint32_t libi, int32_t lvo, uint32_t *r)
{
    const blib_t *b = blib_of(m, libi);
    unsigned i;
    if (b) {
        if (!strcmp(b->short_, "colorwheel") && (lvo == -30 || lvo == -36)) {
            cw_convert(m, lvo == -30, qrx_mos_reg(m, QRX_MOS_EH_A(0)), qrx_mos_reg(m, QRX_MOS_EH_A(1)));
            *r = 0;
            return 1;
        }
        if (!strcmp(b->short_, "picture")) {
            *r = lvo == -30 ? qrx_os4_boopsi_picdt_class() : 0;
            return 1;
        }
        if (b->gfx && lvo == -96 && qrx_mos_reg(m, QRX_MOS_EH_A(0)) != qrx_os4_dt_class &&
            !strcmp(b->short_, "datatypes")) {
            /* RemoveDTObject(window A0, object A1): the same vector as the class' h_Entry,
             * which has the class in A0 */
            static const uint8_t rr[2] = { A(0), A(1) };
            if (!call4(m, b->short_, "RemoveDTObject", rr, 2, 1, r))
                *r = (uint32_t)-1;
            return 1;
        }
        if (b->gfx && lvo == -96) {
            /* DoMethod() on a datatype object: h_Entry(A0 class, A2 object, A1 message) */
            if (!qrx_os4_dt_dispatch(m, qrx_mos_reg(m, QRX_MOS_EH_A(2)), qrx_mos_reg(m, QRX_MOS_EH_A(1)), r))
                *r = 0;
            return 1;
        }
        for (i = 0; i < b->nv; i++) {
            if (b->v[i].lvo != lvo)
                continue;
            if (b->v[i].name[0] == '_') {        /* X_GetClass */
                *r = get_class(m, b);
                return 1;
            }
            if (!call4(m, b->short_, b->v[i].name, b->v[i].regs, b->v[i].n, b->gfx, r)) {
                qrx_mos_log(m, "%s/%s: not answered", b->libname, b->v[i].name);
                *r = 0;
            }
            return 1;
        }
        qrx_mos_log(m, "%s LVO %d not implemented", b->libname, (int)lvo);
        *r = 0;
        return 1;
    }
    /* (the definition of intuition.library remembered: this runs for every library call, and a
     * strcmp there cost a quarter of the time of programs that draw point by point, FireFront) */
    static const void *idef;
    if (!idef && !strcmp(m->libs[libi].def->name, "intuition.library"))
        idef = m->libs[libi].def;
    if (m->libs[libi].def == idef) {
        for (i = 0; i < sizeof(v_intuition) / sizeof(v_intuition[0]); i++)
            if (v_intuition[i].lvo == lvo) {
                if (!ours(m, lvo))
                    return 0;               /* QRXMorphOS' own (Zune, gadtools, windows) */
                return call4(m, "intuition", v_intuition[i].name, v_intuition[i].regs, v_intuition[i].n, 0, r);
            }
    }
    return 0;
}

/* DoMethod() of a 68k program on a system class: h_Entry(A0 class, A2 object, A1 message) */
static uint32_t entry68(qrx_mos_t *m, uint32_t pc)
{
    uint32_t saved[12], r;
    if (((pc >> 16) & 0x0FFFu) != ENTRY_LIB) {
        qrx_mos_stop(m, "68k: jump into reserved address 0x%08x", pc);
        return 0;
    }
    memcpy(saved, args, sizeof(args));
    memset(args, 0, sizeof(args));
    args[0] = qrx_mos_reg(m, QRX_MOS_EH_A(0));
    args[1] = qrx_mos_reg(m, QRX_MOS_EH_A(2));
    args[2] = qrx_mos_reg(m, QRX_MOS_EH_A(1));
    r = qrx_os4_boopsi_entry(m, &os4, (pc & 0xFFFFu) / 4u);
    memcpy(args, saved, sizeof(args));
    return r;
}

/* after qrx_mos_init: the classes, and each class library's cl_Class */
void qrx_os3_bridge_init(qrx_mos_t *m)
{
    uint32_t i;
    memset(&os4, 0, sizeof(os4));
    qrx_os4_boopsi_init(m, &os4, QRX_MOS_MAGIC_LIB(ENTRY_LIB, 0));
    m->ext68 = entry68;
    for (i = 0; i < m->nlibs; i++) {
        const blib_t *b = blib_of(m, i);
        uint32_t cl = 0;
        if (b && !strcmp(b->short_, "picture"))
            qrx_mos_wr32(m, m->libs[i].base + 36u, qrx_os4_boopsi_picdt_class());
        if (b && b->gfx && !strcmp(b->short_, "datatypes") && !qrx_os4_dt_class) {
            /* the picture objects' class: a struct Class whose dispatcher hook (h_Entry at 8) is
             * datatypes.library's vector -96, which comes back here */
            uint32_t c = qrx_mos_perm(m, 64, 4);
            if (c) {
                qrx_mos_wr32(m, c + 8u, m->libs[i].base - 96u);
                qrx_os4_dt_class = c;
            }
        }
        if (!b || b->gfx)
            continue;
        cl = get_class(m, b);
        qrx_mos_wr32(m, m->libs[i].base + 36u, cl);
    }
}
