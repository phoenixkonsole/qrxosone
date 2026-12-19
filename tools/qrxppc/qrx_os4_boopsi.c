/*
 * QRXOS4: BOOPSI for AmigaOS 4 programs, in guest memory.
 *
 * Classes are guest struct IClass, objects guest memory with the struct _Object header
 * (o_Node, o_Class) in front of the object pointer, as in intuition/classes.h. A program's own
 * class (MakeClass) has its PowerPC dispatcher in cl_Dispatcher.h_Entry, called as
 * h_Entry(class, object, msg). The system classes QRXOS4 has (rootclass, imageclass) dispatch
 * in C: their h_Entry points into the interface window, so a program that calls it directly
 * lands here too. Their instance data is the classic one (imageclass: struct Image).
 *
 * Picture datatype objects are qrx_os4_gfx.c's and are tried first.
 */
#include "qrx_os4.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEMF_CLEAR (1u << 16)
#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define RD16(a) qrx_mos_rd16(m, (a))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define ARG(n) qrx_os4_arg(m, (n))

#define OM_NEW 0x101u
#define OM_DISPOSE 0x102u
#define OM_SET 0x103u
#define OM_GET 0x104u
#define OM_ADDTAIL 0x105u
#define OM_REMOVE 0x106u
#define OM_NOTIFY 0x107u
#define OM_UPDATE 0x108u
#define IM_DRAW 0x202u
#define IM_HITTEST 0x203u
#define IA_Dummy (0x80000000u + 0x20000u)

/* struct IClass */
#define CL_ENTRY 8u
#define CL_SUPER 24u
#define CL_ID 28u
#define CL_INSTOFFSET 32u
#define CL_INSTSIZE 34u
#define CL_SUBCLASSCOUNT 40u
#define CL_OBJECTCOUNT 44u
#define CL_FLAGS 48u
#define CL_SIZE 52u
#define OBJ_HDR 12u          /* struct _Object: MinNode, o_Class */

enum { B_ROOT, B_IMAGE, B_POINTER, B_MUI, B_SYSI, B_GADGET, B_BUTTON, B_REACTION, B_PICDT, B_COUNT };
#define GA_Dummy (0x80000000u + 0x30000u)
#define MUIM_Application_Input 0x8042d0f5u
#define MUIM_Application_NewInput 0x80423ba6u
#define SIGBREAKF_CTRL_F 0x8000u

typedef struct {
    uint32_t cl;
    char id[48];
    int builtin;          /* B_..., -1 a program's */
    int pub;              /* AddClass'ed */
    int rkind;            /* B_REACTION: which class (qrx_os4_reaction.c) */
} cls_t;

#define MAX_CLS 128
static cls_t classes[MAX_CLS];
static unsigned ncls;
#define MAX_OBJS 4096
static uint32_t objs[MAX_OBJS];

static cls_t *cls_of(uint32_t cl)
{
    unsigned i;
    for (i = 0; cl && i < ncls; i++)
        if (classes[i].cl == cl)
            return &classes[i];
    return NULL;
}

static cls_t *cls_by_id(qrx_mos_t *m, uint32_t id)
{
    char nm[48];
    unsigned i;
    if (!id)
        return NULL;
    qrx_mos_str(m, id, nm, sizeof(nm));
    for (i = 0; i < ncls; i++)
        if ((classes[i].pub || classes[i].builtin >= 0) && !strcmp(classes[i].id, nm))
            return &classes[i];
    return NULL;
}

static int is_obj(uint32_t o)
{
    unsigned i;
    for (i = 0; o && i < MAX_OBJS; i++)
        if (objs[i] == o)
            return 1;
    return 0;
}

static void track(uint32_t o, int add)
{
    unsigned i;
    for (i = 0; i < MAX_OBJS; i++)
        if (objs[i] == (add ? 0u : o)) {
            objs[i] = add ? o : 0u;
            return;
        }
}

static uint32_t new_class(qrx_mos_t *m, const char *id, uint32_t super, uint32_t instsize, uint32_t entry,
                          int builtin)
{
    cls_t *c;
    uint32_t cl;
    if (ncls >= MAX_CLS)
        return 0;
    cl = qrx_mos_alloc(m, CL_SIZE, MEMF_CLEAR);
    if (!cl)
        return 0;
    c = &classes[ncls++];
    memset(c, 0, sizeof(*c));
    c->cl = cl;
    snprintf(c->id, sizeof(c->id), "%s", id ? id : "");
    c->builtin = builtin;
    WR32(cl + CL_ENTRY, entry);
    WR32(cl + CL_SUPER, super);
    if (id && *id)
        WR32(cl + CL_ID, qrx_mos_perm_str(m, id));
    WR16(cl + CL_INSTOFFSET, super ? RD16(super + CL_INSTOFFSET) + RD16(super + CL_INSTSIZE) : 0);
    WR16(cl + CL_INSTSIZE, instsize);
    if (super)
        WR32(super + CL_SUBCLASSCOUNT, RD32(super + CL_SUBCLASSCOUNT) + 1u);
    return cl;
}

static uint32_t entry_base;
static uint32_t dispatch(qrx_mos_t *m, qrx_os4_t *o, uint32_t cl, uint32_t obj, uint32_t msg);
static uint32_t picdt_cl;
uint32_t (*qrx_os4_picdt_hook)(qrx_mos_t *m, qrx_os4_t *o, uint32_t cl, uint32_t obj, uint32_t msg);

uint32_t qrx_os4_boopsi_picdt_class(void)
{
    return picdt_cl;
}

/* NewObjectA(cl, NULL, tags) and DisposeObject for C code (QRXOS3's 68k datatypes) */
static uint32_t msg2(qrx_mos_t *m, uint32_t id, uint32_t a, uint32_t b, uint32_t c);
uint32_t qrx_os4_boopsi_new(qrx_mos_t *m, qrx_os4_t *o, uint32_t cl, uint32_t tags)
{
    uint32_t msg = msg2(m, 0x101u, tags, 0, 0), r = 0;     /* OM_NEW */
    if (msg && cl) {
        r = dispatch(m, o, cl, cl, msg);
        qrx_mos_dealloc(m, msg);
    }
    return r;
}

void qrx_os4_boopsi_dispose(qrx_mos_t *m, qrx_os4_t *o, uint32_t obj)
{
    uint32_t msg = msg2(m, 0x102u, 0, 0, 0);                /* OM_DISPOSE */
    if (msg && is_obj(obj))
        dispatch(m, o, RD32(obj - 4u), obj, msg);
    if (msg)
        qrx_mos_dealloc(m, msg);
}

static uint32_t dispatch(qrx_mos_t *m, qrx_os4_t *o, uint32_t cl, uint32_t obj, uint32_t msg);

void qrx_os4_boopsi_init(qrx_mos_t *m, qrx_os4_t *o, uint32_t entry0)
{
    uint32_t root;
    entry_base = entry0;
    (void)o;
    memset(classes, 0, sizeof(classes));
    memset(objs, 0, sizeof(objs));
    ncls = 0;
    root = new_class(m, "rootclass", 0, 0, entry0 + 4u * B_ROOT, B_ROOT);
    new_class(m, "imageclass", root, 20, entry0 + 4u * B_IMAGE, B_IMAGE);
    /* pointerclass: the object stands for the pointer; windows keep the system pointer */
    new_class(m, "pointerclass", root, 0, entry0 + 4u * B_POINTER, B_POINTER);
    /* the objects of the muimaster stand-in */
    new_class(m, "qrxos4.mui", root, 0, entry0 + 4u * B_MUI, B_MUI);
    /* sysiclass: the window gadgets' images; an image of the Workbench's gadget size that
     * draws nothing of its own (the AROS window has the real gadgets) */
    new_class(m, "sysiclass", classes[B_IMAGE].cl, 0, entry0 + 4u * B_SYSI, B_SYSI);
    /* gadgetclass and buttongclass: struct ExtGadget (56 bytes) as instance data; the
     * gadgets themselves stay out of the AROS window (AddGadget is a no-op) */
    new_class(m, "gadgetclass", root, 56, entry0 + 4u * B_GADGET, B_GADGET);
    new_class(m, "buttongclass", classes[B_GADGET].cl, 0, entry0 + 4u * B_BUTTON, B_BUTTON);
    /* strgclass and propgclass: as buttongclass, so that programs can make their own classes on
     * them (Directory Opus' dopusstrgclass); the AROS window has the real gadgets */
    new_class(m, "strgclass", classes[B_GADGET].cl, 0, entry0 + 4u * B_BUTTON, B_BUTTON);
    new_class(m, "propgclass", classes[B_GADGET].cl, 0, entry0 + 4u * B_BUTTON, B_BUTTON);
    /* picture.datatype (QRXOS3): the superclass of 68k picture datatypes (LumiPNG...); its
     * methods go to qrx_os4_picdt_hook (qrx_os3_dt68.c), which collects the picture */
    picdt_cl = new_class(m, "picture.datatype", classes[B_GADGET].cl, 16, entry0 + 4u * B_PICDT, B_PICDT);
    if (cls_of(picdt_cl))
        cls_of(picdt_cl)->pub = 1;
    qrx_os4_reaction_init(m);
}

/* A ReAction class (qrx_os4_reaction.c): public, under gadgetclass (super 1), imageclass (2) or
 * rootclass (0); its methods go to qrx_os4_reaction_dispatch with its kind. */
uint32_t qrx_os4_boopsi_rclass(qrx_mos_t *m, const char *id, int super, int rkind)
{
    cls_t *c;
    uint32_t sup = super == 1 ? classes[B_GADGET].cl : super == 2 ? classes[B_IMAGE].cl : classes[B_ROOT].cl, cl;
    unsigned i;
    for (i = 0; i < ncls; i++)
        if (classes[i].builtin == B_REACTION && !strcmp(classes[i].id, id))
            return classes[i].cl;
    cl = new_class(m, id, sup, 0, entry_base + 4u * B_REACTION, B_REACTION);
    if ((c = cls_of(cl)) != NULL) {
        c->pub = 1;
        c->rkind = rkind;
    }
    return cl;
}

int qrx_os4_boopsi_rkind(uint32_t cl)
{
    cls_t *c = cls_of(cl);
    return c && c->builtin == B_REACTION ? c->rkind : -1;
}

uint32_t qrx_os4_boopsi_super(qrx_mos_t *m, qrx_os4_t *o, uint32_t cl, uint32_t obj, uint32_t msg)
{
    return dispatch(m, o, RD32(cl + CL_SUPER), obj, msg);
}

uint32_t qrx_os4_boopsi_do(qrx_mos_t *m, qrx_os4_t *o, uint32_t obj, uint32_t msg)
{
    return obj ? dispatch(m, o, RD32(obj - 4u), obj, msg) : 0;
}

int qrx_os4_boopsi_known_class(uint32_t cl)
{
    return cls_of(cl) != NULL;
}

/* a public class of that name (AddClass'ed by a program or a class library, or built in) */
int qrx_os4_boopsi_public(qrx_mos_t *m, uint32_t id)
{
    return cls_by_id(m, id) != NULL;
}

int qrx_os4_boopsi_is_obj(uint32_t obj)
{
    return is_obj(obj);
}

/* What a program's object is at bottom: 1 a gadget (gadgetclass), 2 an image (imageclass),
 * 3 one of ReAction's, 0 something else or no object */
int qrx_os4_boopsi_base(qrx_mos_t *m, uint32_t obj)
{
    uint32_t cl;
    int k;
    if (!is_obj(obj))
        return 0;
    for (cl = RD32(obj - 4u), k = 0; cl && k < 32; cl = RD32(cl + CL_SUPER), k++) {
        cls_t *c = cls_of(cl);
        if (!c || c->builtin < 0)
            continue;
        return c->builtin == B_GADGET || c->builtin == B_BUTTON ? 1 : c->builtin == B_IMAGE || c->builtin == B_SYSI ? 2 :
               c->builtin == B_REACTION ? 3 : 0;
    }
    return 0;
}

/* Calls cl's dispatcher with (cl, obj, msg). */
static uint32_t dispatch(qrx_mos_t *m, qrx_os4_t *o, uint32_t cl, uint32_t obj, uint32_t msg);

static void image_set(qrx_mos_t *m, uint32_t obj, uint32_t tags)
{
    uint32_t i;
    for (i = 0; tags && i < 128; i++) {
        uint32_t t = RD32(tags + 8u * i), v = RD32(tags + 8u * i + 4u);
        if (t == 0)
            break;
        if (t == 2) { tags = v; i = (uint32_t)-1; continue; }
        if (t == 1 || t == 3)
            continue;
        if (t == IA_Dummy + 1) WR16(obj, v);
        else if (t == IA_Dummy + 2) WR16(obj + 2, v);
        else if (t == IA_Dummy + 3) WR16(obj + 4, v);
        else if (t == IA_Dummy + 4) WR16(obj + 6, v);
        else if (t == IA_Dummy + 5) qrx_mos_wr8(m, obj + 14, (uint8_t)v);   /* PlanePick: FGPen */
        else if (t == IA_Dummy + 6) qrx_mos_wr8(m, obj + 15, (uint8_t)v);   /* PlaneOnOff: BGPen */
        else if (t == IA_Dummy + 7) WR32(obj + 10, v);                      /* ImageData */
    }
}

/* What the muimaster stand-in knows of its objects: enough to put a dialog of buttons
 * (Text objects in button mode whose MUIA_Pressed notifies MUIM_Application_ReturnID) in front of
 * the user as a requester once its window is open and its first button is enabled. */
#define MUIA_Text_Contents 0x8042f8dcu
#define MUIA_Window_Title 0x8042ad3du
#define MUIA_Window_Open 0x80428aa0u
#define MUIA_Disabled 0x80423661u
#define MUIA_Pressed 0x80423535u
#define MUIA_InputMode 0x8042fb04u
#define MUIM_Notify 0x8042c9cbu
#define MUIM_Application_ReturnID 0x804276efu
typedef struct {
    uint32_t obj;
    int window, button, disabled, open, has_id;
    int32_t retid;
    char text[64];
} muiobj_t;
#define MAX_MUI 256
static muiobj_t muis[MAX_MUI];
static int mui_asked;
int qrx_os4_trace_after_dialog;     /* qrx-os4 --trace-after-dialog */

static muiobj_t *mui_of(uint32_t obj)
{
    unsigned i;
    for (i = 0; obj && i < MAX_MUI; i++)
        if (muis[i].obj == obj)
            return &muis[i];
    return NULL;
}

static void mui_tags(qrx_mos_t *m, muiobj_t *u, uint32_t tags)
{
    uint32_t i;
    for (i = 0; u && tags && i < 128; i++) {
        uint32_t t = RD32(tags + 8u * i), v = RD32(tags + 8u * i + 4u);
        if (t == 0)
            break;
        if (t == 2) { tags = v; i = (uint32_t)-1; continue; }
        if (t == MUIA_Text_Contents && v)
            qrx_mos_str(m, v, u->text, sizeof(u->text));
        else if (t == MUIA_Window_Title) {
            u->window = 1;
            if (v)
                qrx_mos_str(m, v, u->text, sizeof(u->text));
        } else if (t == MUIA_InputMode)
            u->button = v != 0;
        else if (t == MUIA_Disabled)
            u->disabled = v != 0;
        else if (t == MUIA_Window_Open) {
            u->open = v != 0;
            mui_asked = 0;
        }
    }
}

/* NewInput: a requester for an open window whose buttons are all wired and enabled. */
static int mui_dialog(qrx_mos_t *m, int32_t *id)
{
    muiobj_t *win = NULL, *btn[8];
    unsigned i, n = 0;
    char gad[256] = "";
    uint32_t es, title, body, gads, r;
    for (i = 0; i < MAX_MUI; i++) {
        if (!muis[i].obj)
            continue;
        if (muis[i].window && muis[i].open)
            win = &muis[i];
        if (muis[i].button && muis[i].has_id && n < 8)
            btn[n++] = &muis[i];
    }
    if (!win || !n || mui_asked || btn[0]->disabled)
        return 0;
    mui_asked = 1;
    for (i = 0; i < n; i++) {
        if (i)
            strncat(gad, "|", sizeof(gad) - strlen(gad) - 1);
        strncat(gad, btn[i]->text, sizeof(gad) - strlen(gad) - 1);
    }
    es = qrx_mos_alloc(m, 20, MEMF_CLEAR);
    title = qrx_mos_perm_str(m, win->text);
    body = qrx_mos_perm_str(m, win->text);
    gads = qrx_mos_perm_str(m, gad);
    if (!es)
        return 0;
    WR32(es, 20);
    WR32(es + 8, title);
    WR32(es + 12, body);
    WR32(es + 16, gads);
    {
        uint32_t a[6] = { 0, es, 0, 0, 0xFFFFFFFFu, 0xFFFFFFFFu };
        r = qrx_os4_mos_call(m, "intuition.library", -588, NULL, a);      /* EasyRequestArgs */
    }
    qrx_mos_dealloc(m, es);
    /* EasyRequest: 1, 2... from the left, 0 the rightmost */
    i = r == 0 ? n - 1 : r - 1u;
    if (i >= n)
        i = n - 1;
    qrx_mos_log(m, "MUI dialog \"%s\": %s -> \"%s\"", win->text, gad, btn[i]->text);
    *id = btn[i]->retid;
    if (qrx_os4_trace_after_dialog)
        m->trace = 1;
    return 1;
}

/* strgclass and propgclass' own part: the gadget's SpecialInfo, a struct StringInfo (with its
 * buffers) or a struct PropInfo, as a program's subclass reads it (Directory Opus' dopusstrgclass
 * reads StringInfo->Buffer and writes BufferPos after OM_NEW). Behind the PropInfo (22 bytes, 24
 * with padding) PGA_Total, PGA_Visible and PGA_Top; at 36 whether the string buffers are ours
 * (freed at OM_DISPOSE). The gadgets stay out of the AROS window. */
#define STRINGA_Dummy (0x80000000u + 0x32000u)
#define PGA_Dummy (0x80000000u + 0x31000u)
static void strg_prop_tags(qrx_mos_t *m, int k, uint32_t si, uint32_t tags)
{
    uint32_t i;
    for (i = 0; si && tags && i < 128; i++) {
        uint32_t t = RD32(tags + 8u * i), v = RD32(tags + 8u * i + 4u);
        if (t == 0)
            break;
        if (t == 2) { tags = v; i = (uint32_t)-1; continue; }
        if (k == 1) {
            uint32_t buf = RD32(si), max = RD16(si + 10);
            if (t == STRINGA_Dummy + 5) WR16(si + 8, v);                /* BufferPos */
            else if (t == STRINGA_Dummy + 6) WR16(si + 12, v);          /* DispPos */
            else if (t == STRINGA_Dummy + 7) WR32(si + 32, v);          /* AltKeyMap */
            else if ((t == STRINGA_Dummy + 18 || t == STRINGA_Dummy + 17) && buf && max) {
                char tmp[24];
                uint32_t n = 0;
                if (t == STRINGA_Dummy + 17) {                          /* LongVal */
                    snprintf(tmp, sizeof(tmp), "%d", (int32_t)v);
                    WR32(si + 28, v);
                    for (; tmp[n] && n + 1 < max; n++)
                        qrx_mos_wr8(m, buf + n, (uint8_t)tmp[n]);
                } else {                                                /* TextVal */
                    for (; v && n + 1 < max; n++) {
                        uint8_t ch = qrx_mos_rd8(m, v + n);
                        if (!ch)
                            break;
                        qrx_mos_wr8(m, buf + n, ch);
                    }
                }
                qrx_mos_wr8(m, buf + n, 0);
                WR16(si + 16, n);                                       /* NumChars */
                if (RD16(si + 8) > n)
                    WR16(si + 8, n);
            }
        } else {
            uint32_t tot, vis, top, body, pot, vert = RD16(si) & 4u;
            if (t == PGA_Dummy + 1) WR16(si, (RD16(si) & ~6u) | (v & 6u));   /* Freedom */
            else if (t == PGA_Dummy + 3) WR16(si + 2, v);
            else if (t == PGA_Dummy + 4) WR16(si + 6, v);
            else if (t == PGA_Dummy + 5) WR16(si + 4, v);
            else if (t == PGA_Dummy + 6) WR16(si + 8, v);
            else if (t == PGA_Dummy + 7) WR32(si + 24, v);
            else if (t == PGA_Dummy + 8) WR32(si + 28, v);
            else if (t == PGA_Dummy + 9) WR32(si + 32, v);
            else
                continue;
            if (t < PGA_Dummy + 7)
                continue;
            tot = RD32(si + 24); vis = RD32(si + 28); top = RD32(si + 32);
            body = tot > vis ? (uint32_t)(((uint64_t)vis * 0xFFFFu) / tot) : 0xFFFFu;
            pot = tot > vis ? (uint32_t)(((uint64_t)(top > tot - vis ? tot - vis : top) * 0xFFFFu) / (tot - vis)) : 0;
            WR16(si + (vert ? 8 : 6), body);
            WR16(si + (vert ? 4 : 2), pot);
        }
    }
}

static uint32_t strg_prop(qrx_mos_t *m, qrx_os4_t *o, int k, uint32_t cl, uint32_t obj, uint32_t msg)
{
    uint32_t id = RD32(msg), g, si;
    if (id == OM_NEW) {
        uint32_t r = dispatch(m, o, RD32(cl + CL_SUPER), obj, msg), tags = RD32(msg + 4), max = 128, buf = 0, undo = 0;
        if (!r)
            return 0;
        g = r + RD16(classes[B_GADGET].cl + CL_INSTOFFSET);     /* the struct Gadget is gadgetclass' */
        si = qrx_mos_alloc(m, 40, MEMF_CLEAR);   /* at 36: which buffers are ours */
        if (!si)
            return r;
        if (k == 1) {
            max = qrx_os4_tag_value(m, tags, STRINGA_Dummy + 1, 128);
            if (max < 2)
                max = 2;
            if (max > 0xFFFF)
                max = 0xFFFF;
            buf = qrx_os4_tag_value(m, tags, STRINGA_Dummy + 2, 0);
            undo = qrx_os4_tag_value(m, tags, STRINGA_Dummy + 3, 0);
            if (!buf && (buf = qrx_mos_alloc(m, max, MEMF_CLEAR)) != 0)
                qrx_mos_wr8(m, si + 36, 1);
            if (!undo && (undo = qrx_mos_alloc(m, max, MEMF_CLEAR)) != 0)
                qrx_mos_wr8(m, si + 37, 1);
            WR32(si, buf);
            WR32(si + 4, undo);
            WR16(si + 10, max);
            if (buf) {
                uint32_t n = 0;
                while (n + 1 < max && qrx_mos_rd8(m, buf + n))
                    n++;
                WR16(si + 16, n);
            }
        } else {
            WR16(si, 0x0001u | 0x0004u);               /* AUTOKNOB, FREEVERT */
            WR16(si + 6, 0xFFFF);
            WR16(si + 8, 0xFFFF);
            WR32(si + 24, 1);
            WR32(si + 28, 1);
        }
        WR32(g + 34, si);                              /* SpecialInfo */
        strg_prop_tags(m, k, si, tags);
        return r;
    }
    g = obj + RD16(classes[B_GADGET].cl + CL_INSTOFFSET);
    si = RD32(g + 34);
    if ((id == OM_SET || id == OM_UPDATE) && si)
        strg_prop_tags(m, k, si, RD32(msg + 4));
    if (id == OM_GET && si) {
        uint32_t a = RD32(msg + 4), st = RD32(msg + 8), v;
        int ok = 1;
        if (k == 1 && a == STRINGA_Dummy + 18) v = RD32(si);
        else if (k == 1 && a == STRINGA_Dummy + 17) {
            char tmp[16];
            uint32_t n, buf = RD32(si);
            for (n = 0; buf && n + 1 < sizeof(tmp); n++)
                if (!(tmp[n] = (char)qrx_mos_rd8(m, buf + n)))
                    break;
            tmp[n] = 0;
            v = (uint32_t)strtol(tmp, NULL, 10);
        } else if (k == 1 && a == STRINGA_Dummy + 5) v = RD16(si + 8);
        else if (k == 1 && a == STRINGA_Dummy + 1) v = RD16(si + 10);
        else if (k == 2 && a == PGA_Dummy + 7) v = RD32(si + 24);
        else if (k == 2 && a == PGA_Dummy + 8) v = RD32(si + 28);
        else if (k == 2 && a == PGA_Dummy + 9) v = RD32(si + 32);
        else ok = 0;
        if (ok) {
            if (st)
                WR32(st, v);
            return 1;
        }
    }
    if (id == OM_DISPOSE && si) {
        WR32(g + 34, 0);
        if (k == 1 && qrx_mos_rd8(m, si + 36) && RD32(si))
            qrx_mos_dealloc(m, RD32(si));
        if (k == 1 && qrx_mos_rd8(m, si + 37) && RD32(si + 4))
            qrx_mos_dealloc(m, RD32(si + 4));
        qrx_mos_dealloc(m, si);
    }
    return dispatch(m, o, RD32(cl + CL_SUPER), obj, msg);
}

static uint32_t builtin(qrx_mos_t *m, qrx_os4_t *o, int b, uint32_t cl, uint32_t obj, uint32_t msg)
{
    uint32_t id = msg ? RD32(msg) : 0;
    if (b == B_ROOT) {
        switch (id) {
        case OM_NEW: {
            /* obj is the true class: room for its and all superclasses' instance data */
            uint32_t tc = obj, size = RD16(tc + CL_INSTOFFSET) + RD16(tc + CL_INSTSIZE), mem, p;
            mem = qrx_mos_alloc(m, OBJ_HDR + size + 4u, MEMF_CLEAR);
            if (!mem)
                return 0;
            p = mem + OBJ_HDR;
            WR32(mem + 8, tc);
            WR32(tc + CL_OBJECTCOUNT, RD32(tc + CL_OBJECTCOUNT) + 1u);
            track(p, 1);
            return p;
        }
        case OM_DISPOSE: {
            uint32_t tc = RD32(obj - 4u);
            if (tc)
                WR32(tc + CL_OBJECTCOUNT, RD32(tc + CL_OBJECTCOUNT) - 1u);
            track(obj, 0);
            qrx_mos_dealloc(m, obj - OBJ_HDR);
            return 0;
        }
        case OM_ADDTAIL: {
            uint32_t list = RD32(msg + 4), node = obj - OBJ_HDR, pred = RD32(list + 8);
            WR32(node, list + 4);
            WR32(node + 4, pred);
            WR32(pred, node);
            WR32(list + 8, node);
            return 0;
        }
        case OM_REMOVE: {
            uint32_t node = obj - OBJ_HDR, succ = RD32(node), pred = RD32(node + 4);
            if (succ && pred) {
                WR32(pred, succ);
                WR32(succ + 4, pred);
            }
            return 0;
        }
        default:
            return 0;
        }
    }
    if (b == B_POINTER)
        return dispatch(m, o, RD32(cl + CL_SUPER), obj, msg);
    if (b == B_PICDT)
        return qrx_os4_picdt_hook ? qrx_os4_picdt_hook(m, o, cl, obj, msg) : dispatch(m, o, RD32(cl + CL_SUPER), obj, msg);
    if (b == B_REACTION) {
        cls_t *c = cls_of(cl);
        return qrx_os4_reaction_dispatch(m, o, c ? c->rkind : 0, cl, obj, msg);
    }
    if (b == B_BUTTON) {
        cls_t *c = cls_of(cl);
        int k = c && !strcmp(c->id, "strgclass") ? 1 : c && !strcmp(c->id, "propgclass") ? 2 : 0;
        if (k)
            return strg_prop(m, o, k, cl, obj, msg);
    }
    if (b == B_GADGET || b == B_BUTTON) {
        uint32_t r, tags, g, i;
        if (b == B_BUTTON || (id != OM_NEW && id != OM_SET && id != OM_UPDATE && id != OM_GET))
            return dispatch(m, o, RD32(cl + CL_SUPER), obj, msg);
        if (id == OM_GET) {
            uint32_t a = RD32(msg + 4), st = RD32(msg + 8);
            g = obj + RD16(cl + CL_INSTOFFSET);
            if (a == GA_Dummy + 16 && st) { WR32(st, RD16(g + 38)); return 1; }
            if (a == GA_Dummy + 17 && st) { WR32(st, RD32(g + 40)); return 1; }
            return dispatch(m, o, RD32(cl + CL_SUPER), obj, msg);
        }
        r = id == OM_NEW ? dispatch(m, o, RD32(cl + CL_SUPER), obj, msg) : obj;
        if (!r)
            return 0;
        g = r + RD16(cl + CL_INSTOFFSET);
        if (id == OM_NEW)
            WR16(g + 16, 3);                       /* GTYP_CUSTOMGADGET */
        tags = RD32(msg + 4);
        for (i = 0; tags && i < 128; i++) {
            uint32_t t = RD32(tags + 8u * i), v = RD32(tags + 8u * i + 4u);
            if (t == 0)
                break;
            if (t == 2) { tags = v; i = (uint32_t)-1; continue; }
            if (t == GA_Dummy + 1) WR16(g + 4, v);
            else if (t == GA_Dummy + 3) WR16(g + 6, v);
            else if (t == GA_Dummy + 5) WR16(g + 8, v);
            else if (t == GA_Dummy + 7) WR16(g + 10, v);
            else if (t == GA_Dummy + 10) WR32(g + 18, v);
            else if (t == GA_Dummy + 12) WR32(g + 22, v);
            else if (t == GA_Dummy + 16) WR16(g + 38, v);
            else if (t == GA_Dummy + 17) WR32(g + 40, v);
        }
        return id == OM_NEW ? r : 1;
    }
    if (b == B_SYSI) {
        uint32_t r = dispatch(m, o, RD32(cl + CL_SUPER), obj, msg);
        if (id == OM_NEW && r) {
            uint32_t im = r;           /* struct Image at instance offset 0 */
            if (!RD16(im + 4))
                WR16(im + 4, 18);
            if (!RD16(im + 6))
                WR16(im + 6, 14);
        }
        return r;
    }
    if (b == B_MUI) {
        /* an application that never gets input: NewInput hands back a signal to wait for
         * (CTRL-F, which nobody sends) and no return id */
        if (id == MUIM_Application_NewInput && RD32(msg + 4)) {
            int32_t rid;
            if (mui_dialog(m, &rid)) {
                WR32(RD32(msg + 4), 0);
                return (uint32_t)rid;
            }
            WR32(RD32(msg + 4), SIGBREAKF_CTRL_F);
            return 0;
        }
        if (id == OM_SET || id == OM_UPDATE) {
            mui_tags(m, mui_of(obj), RD32(msg + 4));
            return 0;
        }
        if (id == OM_DISPOSE) {
            muiobj_t *u = mui_of(obj);
            if (u)
                memset(u, 0, sizeof(*u));
            return dispatch(m, o, RD32(cl + CL_SUPER), obj, msg);
        }
        if (id == MUIM_Notify) {
            /* { id, TrigAttr, TrigVal, DestObj, FollowParams, method, args... } */
            muiobj_t *u = mui_of(obj);
            if (u && RD32(msg + 4) == MUIA_Pressed && RD32(msg + 20) == MUIM_Application_ReturnID) {
                u->retid = (int32_t)RD32(msg + 24);
                u->has_id = 1;
            }
            return 0;
        }
        if (id == MUIM_Application_Input && RD32(msg + 4)) {
            WR32(RD32(msg + 4), SIGBREAKF_CTRL_F);
            return 0;
        }
        return dispatch(m, o, RD32(cl + CL_SUPER), obj, msg);
    }
    /* imageclass: struct Image as instance data */
    switch (id) {
    case OM_NEW: {
        uint32_t p = dispatch(m, o, RD32(cl + CL_SUPER), obj, msg);
        if (p) {
            uint32_t im = p + RD16(cl + CL_INSTOFFSET);
            WR16(im + 8, 0xFFFF);              /* Depth: CUSTOMIMAGEDEPTH */
            image_set(m, im, RD32(msg + 4));
        }
        return p;
    }
    case OM_SET:
    case OM_UPDATE:
        image_set(m, obj + RD16(cl + CL_INSTOFFSET), RD32(msg + 4));
        return 1;
    case OM_GET: {
        uint32_t im = obj + RD16(cl + CL_INSTOFFSET), a = RD32(msg + 4), st = RD32(msg + 8), v;
        if (a < IA_Dummy + 1 || a > IA_Dummy + 7)
            return dispatch(m, o, RD32(cl + CL_SUPER), obj, msg);
        v = a == IA_Dummy + 1 ? (uint32_t)(int16_t)RD16(im) : a == IA_Dummy + 2 ? (uint32_t)(int16_t)RD16(im + 2) :
            a == IA_Dummy + 3 ? RD16(im + 4) : a == IA_Dummy + 4 ? RD16(im + 6) :
            a == IA_Dummy + 5 ? qrx_mos_rd8(m, im + 14) : a == IA_Dummy + 6 ? qrx_mos_rd8(m, im + 15) : RD32(im + 10);
        if (st)
            WR32(st, v);
        return 1;
    }
    case IM_HITTEST: {
        uint32_t im = obj + RD16(cl + CL_INSTOFFSET), xy = RD32(msg + 4);
        int32_t x = (int16_t)(xy >> 16), y = (int16_t)xy;
        return x >= 0 && y >= 0 && x < RD16(im + 4) && y < RD16(im + 6);
    }
    case IM_DRAW:
        return 0;              /* imageclass itself draws nothing */
    default:
        return dispatch(m, o, RD32(cl + CL_SUPER), obj, msg);
    }
}

static uint32_t dispatch(qrx_mos_t *m, qrx_os4_t *o, uint32_t cl, uint32_t obj, uint32_t msg)
{
    cls_t *c = cls_of(cl);
    uint32_t args[3];
    if (!cl)
        return 0;
    if (c && c->builtin >= 0)
        return builtin(m, o, c->builtin, cl, obj, msg);
    args[0] = cl;
    args[1] = obj;
    args[2] = msg;
    return qrx_mos_call_ppc(m, RD32(cl + CL_ENTRY), args, 3);
}

/* h_Entry of a system class, reached through the interface window. */
uint32_t qrx_os4_boopsi_entry(qrx_mos_t *m, qrx_os4_t *o, uint32_t slot)
{
    if (slot >= B_COUNT)
        return 0;
    return builtin(m, o, (int)slot, ARG(0), ARG(1), ARG(2));
}

static uint32_t msg2(qrx_mos_t *m, uint32_t id, uint32_t a, uint32_t b, uint32_t c)
{
    uint32_t p = qrx_mos_alloc(m, 16, MEMF_CLEAR);
    if (p) {
        WR32(p, id);
        WR32(p + 4, a);
        WR32(p + 8, b);
        WR32(p + 12, c);
    }
    return p;
}

/* ------------------------------------------------------------------ MUI on Zune (QRX OS One)
 * In QRX OS One 64 the MUI calls of AmigaOS 4 programs go to QRXMorphOS' MUI bridge
 * (qrx_mos_mui.c), which puts them on Zune: IMUIMaster's slots become muimaster's vectors, and
 * IDoMethod and friends on Zune's proxy objects go to the bridge's dispatcher. The program's own
 * classes (MUI_CreateCustomClass) keep their dispatcher, a PowerPC function (class, object,
 * message), which the bridge calls through its hook calls. */
#ifdef __AROS__
extern uint32_t qrx_os4_hook_msgs[32];     /* qrx_mos.c: the messages of the hook calls now running */
extern int qrx_os4_hook_depth;
#define MAX_MUI_CCLS 256      /* Odyssey makes well over 64 */
static uint32_t mui_ccls[MAX_MUI_CCLS]; /* guest classes of the program's MUI custom classes */

/* debugging: a tag value that looks like a struct Hook of the program (h_Entry in its code) */
static void mui_hookcheck(qrx_mos_t *m, uint32_t tag, uint32_t v)
{
    if (v >= 0x1000u && qrx_mos_valid(m, v, 20) && qrx_os4_in_image(RD32(v + 8)))
        qrx_mos_log(m, "   ^ tag %08x: a Hook? (h_Entry %08x)", tag, RD32(v + 8));
    if (tag == 0x80423c0au && v && qrx_mos_valid(m, v, 1)) {   /* MUIA_List_Format: its text */
        char f[256];
        qrx_mos_str(m, v, f, sizeof(f));
        qrx_mos_log(m, "   ^ MUIA_List_Format \"%s\"", f);
    }
}

static int mui_gate(qrx_mos_t *m, uint32_t cl)
{
    uint32_t e;
    if (!cl || !qrx_mos_valid(m, cl, 36))
        return 0;
    e = RD32(cl + 8);
    return e && qrx_mos_valid(m, e, 8) && RD16(e) == 0xFF00u &&
           RD32(e + 4) == QRX_MOS_MAGIC_LIB(QRX_MOS_BOOPSI_LIB, 0);
}

static int mui_class(qrx_mos_t *m, uint32_t cl)
{
    unsigned i;
    if (!cl)
        return 0;
    for (i = 0; i < MAX_MUI_CCLS; i++)
        if (mui_ccls[i] == cl)
            return 1;
    return mui_gate(m, cl);
}

static int mui_obj(qrx_mos_t *m, uint32_t obj)
{
    return obj && !is_obj(obj) && qrx_mos_valid(m, obj - 4u, 4) && mui_class(m, RD32(obj - 4u));
}

static uint32_t mui_dispatch(qrx_mos_t *m, uint32_t cl, uint32_t obj, uint32_t msg)
{
    uint32_t args[3] = { cl, obj, msg };
    if (!cl || !msg)
        return 0;
    if (mui_gate(m, cl))
        return qrx_mos_boopsi_dispatch(m, cl, obj, msg);
    return RD32(cl + 8) ? qrx_mos_call_ppc(m, RD32(cl + 8), args, 3) : 0;
}

/* intuition's BOOPSI calls on Zune objects; 0 for everything else */
static int mui_intuition(qrx_mos_t *m, const char *name, uint32_t *r)
{
    uint32_t msg;
    if (!strcmp(name, "NewObjectA") || !strcmp(name, "NewObject")) {
        /* (class, classID, tags): the program's MUI classes and Zune's by name, through
         * QRXMorphOS' intuition (NewObjectA -636: a0 class, a1 classID, a2 tags) */
        char id[64] = "";
        uint32_t d[8], a[6], i;
        if (ARG(2))
            qrx_mos_str(m, ARG(2), id, sizeof(id));
        if (!mui_class(m, ARG(1)) && !(!ARG(1) && (strstr(id, ".mui") || strstr(id, ".mcc"))))
            return 0;
        for (i = 0; i < 8; i++) d[i] = 0xFFFFFFFFu;
        for (i = 0; i < 6; i++) a[i] = 0xFFFFFFFFu;
        a[0] = ARG(1);
        a[1] = ARG(2);
        a[2] = name[9] ? ARG(3) : qrx_os4_varargs(m);
        *r = qrx_os4_mos_call(m, "intuition.library", -636, d, a);
        if (!*r || qrx_mos_env_on("QRX_OS4_MUIDEBUG")) {
            uint32_t k;
            qrx_mos_log(m, "MUI: NewObject(%08x \"%s\") -> %08x (from 0x%08x)", ARG(1), id, *r, m->ppc.cpu.lr);
            for (k = 0; a[2] && k < 40 && RD32(a[2] + 8u * k); k++)
                { qrx_mos_log(m, "   tag %08x = %08x", RD32(a[2] + 8u * k), RD32(a[2] + 8u * k + 4u)); mui_hookcheck(m, RD32(a[2] + 8u * k), RD32(a[2] + 8u * k + 4u)); }
        }
        return 1;
    }
    if (!strcmp(name, "IDoMethodA") || !strcmp(name, "IDoMethod")) {
        uint32_t mg = name[9] ? ARG(2) : qrx_os4_varargs(m);
        if (!mui_obj(m, ARG(1)))
            return 0;
        if (qrx_mos_env_on("QRX_OS4_MUIDEBUG") && mg)
            qrx_mos_log(m, "MUI: IDoMethod(%08x, %08x %08x %08x %08x) from 0x%08x", ARG(1), RD32(mg), RD32(mg + 4),
                        RD32(mg + 8), RD32(mg + 12), m->ppc.cpu.lr);
        *r = mui_dispatch(m, RD32(ARG(1) - 4u), ARG(1), mg);
        return 1;
    }
    if (!strcmp(name, "NextObject")) {
        /* (APTR *state): the MinNode in front of each object (12 bytes before it) */
        uint32_t st = ARG(1), node, succ;
        *r = 0;
        if (!st || !qrx_mos_valid(m, st, 4) || !(node = RD32(st)) || !qrx_mos_valid(m, node, 12))
            return 1;
        succ = RD32(node);
        if (succ) {
            WR32(st, succ);
            *r = node + 12u;
        }
        return 1;
    }
    if (!strcmp(name, "IDoSuperMethodA") || !strcmp(name, "IDoSuperMethod") ||
        !strcmp(name, "ICoerceMethodA") || !strcmp(name, "ICoerceMethod")) {
        uint32_t cl = ARG(1);
        int super = name[1] == 'D', lin = name[strlen(name) - 1] != 'A';
        uint32_t mg = lin ? qrx_os4_varargs(m) : ARG(3);
        if (!mui_class(m, cl))
            return 0;
        /* a dispatcher's own OM_NEW (DoSuperNew, its tags in front of Zune's): the bridge takes it
         * for the OM_NEW Zune sent (2be630d) */
        *r = mui_dispatch(m, super ? RD32(cl + 24) : cl, ARG(2), mg);
        if (qrx_mos_env_on("QRX_OS4_MUIDEBUG")) {
            uint32_t mg = lin ? qrx_os4_varargs(m) : ARG(3);
            qrx_mos_log(m, "MUI: %s(cl %08x super %08x gate %d, obj %08x, msg %08x method %08x) -> %08x", name, cl,
                        RD32(cl + 24), mui_gate(m, RD32(cl + 24)), ARG(2), mg, mg ? RD32(mg) : 0, *r);
            if (mg && RD32(mg) == OM_NEW && !*r) {
                uint32_t t = RD32(mg + 4), k;
                for (k = 0; t && k < 40 && RD32(t + 8u * k); k++)
                    qrx_mos_log(m, "   super tag %08x = %08x", RD32(t + 8u * k), RD32(t + 8u * k + 4u));
            }
            if (mg && RD32(mg) == 0x104u)               /* OM_GET: which attribute, what it gave */
                qrx_mos_log(m, "   OM_GET %08x -> %08x", RD32(mg + 4),
                            qrx_mos_valid(m, RD32(mg + 8), 4) ? RD32(RD32(mg + 8)) : 0);
        }
        return 1;
    }
    if (!strcmp(name, "DoGadgetMethodA")) {
        if (!mui_obj(m, ARG(1)))
            return 0;
        *r = mui_dispatch(m, RD32(ARG(1) - 4u), ARG(1), ARG(4));
        return 1;
    }
    if (!strcmp(name, "SetAttrsA") || !strcmp(name, "SetAttrs") ||
        !strcmp(name, "SetGadgetAttrsA") || !strcmp(name, "SetGadgetAttrs")) {
        int gad = name[3] == 'G', lin = name[strlen(name) - 1] != 'A';
        uint32_t tags = lin ? qrx_os4_varargs(m) : ARG(gad ? 4 : 2);
        if (!mui_obj(m, ARG(1)))
            return 0;
        if (qrx_mos_env_on("QRX_OS4_MUIDEBUG") && tags)
            qrx_mos_log(m, "MUI: SetAttrs(%08x, %08x = %08x ...) from 0x%08x", ARG(1), RD32(tags), RD32(tags + 4),
                        m->ppc.cpu.lr);
        if (qrx_mos_env_on("QRX_OS4_MUIDEBUG") && tags) {
            uint32_t k;
            for (k = 0; k < 40 && RD32(tags + 8u * k) && RD32(tags + 8u * k) != 2u; k++)
                mui_hookcheck(m, RD32(tags + 8u * k), RD32(tags + 8u * k + 4u));
        }
        msg = msg2(m, OM_SET, tags, 0, 0);
        *r = mui_dispatch(m, RD32(ARG(1) - 4u), ARG(1), msg);
        if (msg)
            qrx_mos_dealloc(m, msg);
        return 1;
    }
    if (!strcmp(name, "GetAttr")) {
        if (!mui_obj(m, ARG(2)))
            return 0;
        msg = msg2(m, OM_GET, ARG(1), ARG(3), 0);
        *r = mui_dispatch(m, RD32(ARG(2) - 4u), ARG(2), msg);
        if (msg)
            qrx_mos_dealloc(m, msg);
        return 1;
    }
    return 0;
}

/* MUI_NewObjectA through the bridge: class name and tags (tag, value pairs, n of them) put into
 * guest memory for the call */
static uint32_t mui_new(qrx_mos_t *m, const char *cls, const uint32_t *tv, unsigned n)
{
    uint32_t d[8], a[6], name, tags, r, i;
    name = qrx_mos_alloc(m, (uint32_t)strlen(cls) + 1u, 0);
    tags = qrx_mos_alloc(m, 8u * n + 8u, MEMF_CLEAR);
    if (!name || !tags)
        return 0;
    qrx_mos_put(m, name, cls, (uint32_t)strlen(cls) + 1u);
    for (i = 0; i < 2u * n; i++)
        WR32(tags + 4u * i, tv[i]);
    for (i = 0; i < 8; i++) d[i] = 0xFFFFFFFFu;
    for (i = 0; i < 6; i++) a[i] = 0xFFFFFFFFu;
    a[0] = name;
    a[1] = tags;
    r = qrx_os4_mos_call(m, "muimaster.library", -30, d, a);
    qrx_mos_dealloc(m, tags);
    qrx_mos_dealloc(m, name);
    return r;
}

/* MUI_MakeObject(MUIO_MenustripNM, struct NewMenu *, flags): Menustrip, Menu and Menuitem objects
 * from the gadtools NewMenu array (20 bytes each: Type, Label 2, CommKey 6, Flags 10,
 * MutualExclude 12, UserData 16), children first, as MUIA_Family_Child is init-only */
#define MUIA_Family_Child 0x8042c696u
#define MUIA_UserData 0x80420313u
#define MUIA_Menu_Title 0x8042a0e3u
#define MUIA_Menu_Enabled 0x8042ed48u
static uint32_t mui_menu_item(qrx_mos_t *m, uint32_t e, const uint32_t *kids, unsigned nk)
{
    uint32_t tv[2 * 80], fl = RD16(e + 10);
    unsigned n = 0, k;
    tv[2 * n] = 0x804218beu; tv[2 * n + 1] = RD32(e + 2); n++;              /* Title */
    if (RD32(e + 6) && RD32(e + 2) != 0xFFFFFFFFu) {
        tv[2 * n] = 0x80422030u; tv[2 * n + 1] = RD32(e + 6); n++;          /* Shortcut */
    }
    if (fl & 0x0001u) { tv[2 * n] = 0x80425aceu; tv[2 * n + 1] = 1; n++; } /* Checkit */
    if (fl & 0x0100u) { tv[2 * n] = 0x8042562au; tv[2 * n + 1] = 1; n++; } /* Checked */
    if (fl & 0x0008u) { tv[2 * n] = 0x80424d5cu; tv[2 * n + 1] = 1; n++; } /* Toggle */
    if (fl & 0x0004u) { tv[2 * n] = 0x8042b9ccu; tv[2 * n + 1] = 1; n++; } /* CommandString */
    if (fl & 0x0010u) { tv[2 * n] = 0x8042ae0fu; tv[2 * n + 1] = 0; n++; } /* Enabled */
    if (RD32(e + 12)) { tv[2 * n] = 0x80420bc6u; tv[2 * n + 1] = RD32(e + 12); n++; } /* Exclude */
    tv[2 * n] = MUIA_UserData; tv[2 * n + 1] = RD32(e + 16); n++;
    for (k = 0; k < nk && n < 79; k++) {
        tv[2 * n] = MUIA_Family_Child; tv[2 * n + 1] = kids[k]; n++;
    }
    return mui_new(m, "Menuitem.mui", tv, n);
}

static uint32_t mui_menustrip_nm(qrx_mos_t *m, uint32_t nm)
{
    uint32_t menus[40], items[80], subs[80], tv[2 * 82];
    unsigned nmenus = 0, nitems = 0, nsubs = 0, n, k;
    uint32_t title = 0, item = 0, e;
    for (e = nm;; e += 20u) {
        unsigned type = qrx_mos_rd8(m, e);
        int end = type == 0;
        if (type & 0x40u)                              /* NM_IGNORE */
            continue;
        /* close what this entry ends: the item with its subitems, the menu with its items */
        if (item && (end || type == 1 || type == 2)) {
            if (nitems < 80)
                items[nitems++] = mui_menu_item(m, item, subs, nsubs);
            nsubs = 0;
            item = 0;
        }
        if (title && (end || type == 1)) {
            n = 0;
            tv[2 * n] = MUIA_Menu_Title; tv[2 * n + 1] = RD32(title + 2); n++;
            if (RD16(title + 10) & 0x0001u) { tv[2 * n] = MUIA_Menu_Enabled; tv[2 * n + 1] = 0; n++; }
            tv[2 * n] = MUIA_UserData; tv[2 * n + 1] = RD32(title + 16); n++;
            for (k = 0; k < nitems && n < 81; k++) {
                tv[2 * n] = MUIA_Family_Child; tv[2 * n + 1] = items[k]; n++;
            }
            if (nmenus < 40)
                menus[nmenus++] = mui_new(m, "Menu.mui", tv, n);
            nitems = 0;
            title = 0;
        }
        if (end)
            break;
        if (type == 1) title = e;
        else if (type == 2) item = e;
        else if (type == 3 && item && nsubs < 80) subs[nsubs++] = mui_menu_item(m, e, NULL, 0);
    }
    for (n = 0; n < nmenus && n < 81; n++) {
        tv[2 * n] = MUIA_Family_Child;
        tv[2 * n + 1] = menus[n];
    }
    return mui_new(m, "Menustrip.mui", tv, n);
}

/* Dtpic.mui loads its picture with datatypes, and QRX OS One 64 has no picture datatypes (Odyssey's
 * toolbar stayed empty): a Text.mui instead, its contents the picture decoded here as a
 * MUI_AlphaData ("\33A[host address]", Zune's text engine draws it). The pictures stay. */
uint8_t *qrx_os4_png_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h);
uint8_t *qrx_os4_jpeg_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h);
#define MUIA_Dtpic_Name 0x80423D72u
#define MUIA_Text_Contents 0x8042F8DCu
#define MAX_DTPIC 128
static struct { char name[160]; uint32_t ad; } dtpics[MAX_DTPIC];

static uint32_t dtpic_alpha(qrx_mos_t *m, uint32_t gname)
{
    char name[160], host[QRX_MOS_PATH * 2];
    uint8_t *d = NULL, *pix = NULL;
    uint32_t w = 0, h = 0, ad = 0, i;
    long n = 0;
    FILE *f;
    qrx_mos_str(m, gname, name, sizeof(name));
    for (i = 0; i < MAX_DTPIC && dtpics[i].ad; i++)
        if (!strcmp(dtpics[i].name, name))
            return dtpics[i].ad;
    if (!name[0] || !qrx_mos_host_path(m, name, host, sizeof(host)) || !(f = fopen(host, "rb")))
        return 0;
    if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 8 && n < (16l << 20) && fseek(f, 0, SEEK_SET) == 0 &&
        (d = (uint8_t *)malloc((size_t)n)) != NULL && fread(d, 1, (size_t)n, f) == (size_t)n) {
        if (d[0] == 0x89 && d[1] == 'P')
            pix = qrx_os4_png_decode(d, (size_t)n, &w, &h);
        else if (d[0] == 0xFF && d[1] == 0xD8)
            pix = qrx_os4_jpeg_decode(d, (size_t)n, &w, &h);
    }
    fclose(f);
    free(d);
    if (pix && w && h && w <= 2048 && h <= 2048 && (ad = qrx_mos_alloc(m, 16u + w * h * 4u, MEMF_CLEAR)) != 0) {
        WR32(ad, w);                     /* struct MUI_AlphaData: width, height, two LONGs, ARGB */
        WR32(ad + 4, h);
        memcpy(m->mem + ad + 16, pix, (size_t)w * h * 4u);
        if (i < MAX_DTPIC) {
            snprintf(dtpics[i].name, sizeof(dtpics[i].name), "%s", name);
            dtpics[i].ad = ad;
        }
    }
    free(pix);
    return ad;
}

/* MUI_NewObject("Dtpic.mui", tags) -> ("Text.mui", the tags with the picture as contents); 1 when
 * *cname and *tags (guest, *tags freed by the caller) were replaced */
static int dtpic_as_text(qrx_mos_t *m, uint32_t *cname, uint32_t *tags, uint32_t *str)
{
    static uint32_t text_name;
    char cn[16] = "", buf[64];
    uint32_t ad, t, nt, k = 0, n = 0;
    if (!*cname)
        return 0;
    qrx_mos_str(m, *cname, cn, sizeof(cn));
    if (strcmp(cn, "Dtpic.mui") || !*tags || !(t = qrx_os4_tag_value(m, *tags, MUIA_Dtpic_Name, 0)) ||
        !(ad = dtpic_alpha(m, t)))
        return 0;
    for (t = *tags; t && n < 256; n++) {            /* the tags to copy, TAG_MORE followed */
        uint32_t tag = RD32(t);
        if (tag == 0) break;
        t = tag == 2u ? RD32(t + 4) : t + 8;
    }
    snprintf(buf, sizeof(buf), "\33c\33A[%lx]", (unsigned long)(uintptr_t)(m->mem + ad));
    if (!text_name && (text_name = qrx_mos_alloc(m, 16, MEMF_CLEAR)) != 0)
        qrx_mos_put(m, text_name, "Text.mui", 9);
    if (!text_name || !(*str = qrx_mos_alloc(m, (uint32_t)strlen(buf) + 1u, 0)) ||
        !(nt = qrx_mos_alloc(m, 8u * (n + 2u), MEMF_CLEAR)))
        return 0;
    qrx_mos_put(m, *str, buf, (uint32_t)strlen(buf) + 1u);
    for (t = *tags; t && k < n; ) {
        uint32_t tag = RD32(t), v = RD32(t + 4);
        if (tag == 0) break;
        if (tag == 2u) { t = v; continue; }
        t += 8;
        if (tag == 1u || tag == 3u || tag == MUIA_Dtpic_Name)   /* TAG_IGNORE, TAG_SKIP, the file */
            continue;
        WR32(nt + 8u * k, tag);
        WR32(nt + 8u * k + 4u, v);
        k++;
    }
    WR32(nt + 8u * k, MUIA_Text_Contents);
    WR32(nt + 8u * k + 4u, *str);
    WR32(nt + 8u * k + 8u, 0);
    *cname = text_name;
    *tags = nt;
    return 1;
}

/* IMUIMaster's slots (the MUI SDK for AmigaOS 4: Obtain, Release, Expunge, Clone, then the
 * library's vectors in order, each with its varargs twin) on muimaster's vectors */
uint32_t qrx_os4_mui_bridge(qrx_mos_t *m, qrx_os4_t *o, uint32_t slot)
{
    static const struct { int32_t lvo; const char *name; const char *regs; int va; } tab[] = {
        [4] = { -30, "MUI_NewObjectA", "a0a1", 0 },
        [5] = { -30, "MUI_NewObject", "a0a1", 2 },
        [6] = { -36, "MUI_DisposeObject", "a0", 0 },
        [7] = { -42, "MUI_RequestA", "d0d1d2a0a1a2a3", 0 },
        [8] = { -42, "MUI_Request", "d0d1d2a0a1a2a3", 7 },
        [9] = { 0, "MUI_AllocAslRequest", "", 0 },
        [10] = { 0, "MUI_AllocAslRequestTags", "", 0 },
        [11] = { 0, "MUI_AslRequest", "", 0 },
        [12] = { 0, "MUI_AslRequestTags", "", 0 },
        [13] = { 0, "MUI_FreeAslRequest", "", 0 },
        [14] = { -66, "MUI_Error", "", 0 },
        [15] = { -72, "MUI_SetError", "d0", 0 },
        [16] = { 0, "MUI_GetClass", "", 0 },
        [17] = { 0, "MUI_FreeClass", "", 0 },
        [18] = { -90, "MUI_RequestIDCMP", "a0d0", 0 },
        [19] = { -96, "MUI_RejectIDCMP", "a0d0", 0 },
        [20] = { -102, "MUI_Redraw", "a0d0", 0 },
        [21] = { -108, "MUI_CreateCustomClass", "a0a1a2d0a3", 0 },
        [22] = { -114, "MUI_DeleteCustomClass", "a0", 0 },
        [23] = { -120, "MUI_MakeObjectA", "d0a0", 0 },
        [24] = { -120, "MUI_MakeObject", "d0a0", 2 },
        [25] = { -126, "MUI_Layout", "a0d0d1d2d3d4", 0 },
        [26] = { -156, "MUI_ObtainPen", "a0a1d0", 0 },
        [27] = { -162, "MUI_ReleasePen", "a0d0", 0 },
        [28] = { -168, "MUI_AddClipping", "a0d0d1d2d3", 0 },
        [29] = { -174, "MUI_RemoveClipping", "a0d0", 0 },
        [30] = { 0, "MUI_AddClipRegion", "", 0 },
        [31] = { 0, "MUI_RemoveClipRegion", "", 0 },
        [32] = { -192, "MUI_BeginRefresh", "a0d0", 0 },
        [33] = { -198, "MUI_EndRefresh", "a0d0", 0 },
    };
    uint32_t d[8], a[6], r, i, dt_tags = 0, dt_str = 0;
    const char *p;
    int n = 1;
    (void)o;
    if (slot >= sizeof(tab) / sizeof(tab[0]) || !tab[slot].name || !tab[slot].lvo) {
        qrx_mos_log(m, "MUI: IMUIMaster slot %u (%s) not done (r4=%08x) from 0x%08x", slot,
                    slot < sizeof(tab) / sizeof(tab[0]) && tab[slot].name ? tab[slot].name : "?",
                    ARG(1), m->ppc.cpu.lr);
        return 0;
    }
    if ((slot == 23 || slot == 24) && ARG(1) == 13u) {           /* MUIO_MenustripNM */
        uint32_t par = slot == 24 ? qrx_os4_varargs(m) : ARG(2);
        return par && RD32(par) ? mui_menustrip_nm(m, RD32(par)) : 0;
    }
    for (i = 0; i < 8; i++) d[i] = 0xFFFFFFFFu;
    for (i = 0; i < 6; i++) a[i] = 0xFFFFFFFFu;
    for (p = tab[slot].regs; *p; p += 2, n++) {
        /* the varargs twin: the argument at position va is the linear varargs block */
        uint32_t v = tab[slot].va == n ? qrx_os4_varargs(m) : ARG(n);
        if (p[0] == 'd') d[p[1] - '0'] = v;
        else a[p[1] - '0'] = v;
    }
    if ((slot == 4 || slot == 5) && dtpic_as_text(m, &a[0], &a[1], &dt_str))
        dt_tags = a[1];
    if ((slot == 4 || slot == 5) && qrx_mos_env_on("QRX_OS4_MUIDEBUG")) {
        char cn[64] = "";
        uint32_t t = a[1], k;
        if (a[0])
            qrx_mos_str(m, a[0], cn, sizeof(cn));
        qrx_mos_log(m, "MUI: about to MUI_NewObject(%s)", cn);
        for (k = 0; t && k < 40 && RD32(t + 8u * k); k++)
            { qrx_mos_log(m, "   pre tag %08x = %08x", RD32(t + 8u * k), RD32(t + 8u * k + 4u)); mui_hookcheck(m, RD32(t + 8u * k), RD32(t + 8u * k + 4u)); }
    }
    if (qrx_mos_env_on("QRX_OS4_MUIDEBUG")) {
        char sn[64] = "";
        uint32_t s = slot == 21 ? ARG(2) : slot == 7 ? ARG(1) : 0;
        if (s)
            qrx_mos_str(m, s, sn, sizeof(sn));
        qrx_mos_log(m, "MUI: about to %s(%s) %08x %08x", tab[slot].name, sn, ARG(1), ARG(2));
    }
    r = qrx_os4_mos_call(m, "muimaster.library", tab[slot].lvo, d, a);
    if (dt_tags) {                      /* Text.mui keeps a copy of its contents */
        qrx_mos_dealloc(m, dt_tags);
        qrx_mos_dealloc(m, dt_str);
    }
    if (slot == 21 && qrx_mos_env_on("QRX_OS4_MUIDEBUG")) {
        char sn[64] = "";
        if (ARG(2))
            qrx_mos_str(m, ARG(2), sn, sizeof(sn));
        qrx_mos_log(m, "MUI: MUI_CreateCustomClass(\"%s\", super mcc %08x) -> %08x class %08x", sn, ARG(3), r,
                    r ? RD32(r + 24) : 0);
    }
    if (slot == 21 && r && qrx_mos_valid(m, r, 28)) {
        for (i = 0; i < MAX_MUI_CCLS; i++)
            if (!mui_ccls[i]) {
                mui_ccls[i] = RD32(r + 24);           /* mcc_Class */
                break;
            }
    } else if (slot == 22 && r && ARG(1) && qrx_mos_valid(m, ARG(1), 28)) {
        for (i = 0; i < MAX_MUI_CCLS; i++)
            if (mui_ccls[i] == RD32(ARG(1) + 24))
                mui_ccls[i] = 0;
    }
    if ((slot == 4 || slot == 5 || slot == 23 || slot == 24) && (!r || qrx_mos_env_on("QRX_OS4_MUIDEBUG"))) {
        char cn[64] = "";
        if ((slot == 4 || slot == 5) && ARG(1))
            qrx_mos_str(m, ARG(1), cn, sizeof(cn));
        qrx_mos_log(m, "MUI: %s(%s%s%u) -> %08x (from 0x%08x)", tab[slot].name, cn, cn[0] ? "" : "type ",
                    cn[0] ? 0u : ARG(1), r, m->ppc.cpu.lr);
        if (qrx_mos_env_on("QRX_OS4_MUIDEBUG") && (slot == 4 || slot == 5)) {
            uint32_t t = slot == 5 ? qrx_os4_varargs(m) : ARG(2), k;
            for (k = 0; t && k < 40 && RD32(t + 8u * k); k++)
                { qrx_mos_log(m, "   tag %08x = %08x", RD32(t + 8u * k), RD32(t + 8u * k + 4u)); mui_hookcheck(m, RD32(t + 8u * k), RD32(t + 8u * k + 4u)); }
        }
    }
    if (m->trace)
        qrx_mos_log(m, "%s -> %08x", tab[slot].name, r);
    return r;
}
#endif

int qrx_os4_boopsi_method(qrx_mos_t *m, qrx_os4_t *o, const char *name, uint32_t *r)
{
#define IS(x) (name[0] == (x)[0] && name[1] == (x)[1] && !strcmp(name, x))   /* (two characters first: cheap) */
#ifdef __AROS__
    if (mui_intuition(m, name, r))
        return 1;
#endif
    if (IS("MakeClass")) {
        /* (classID, superClassID, superClassPtr, instanceSize, flags) */
        char id[48] = "";
        cls_t *sup = ARG(3) ? cls_of(ARG(3)) : cls_by_id(m, ARG(2));
        uint32_t super = ARG(3) ? ARG(3) : sup ? sup->cl : 0;
        if (ARG(1))
            qrx_mos_str(m, ARG(1), id, sizeof(id));
        if (!super) {
            char sn[48] = "";
            if (ARG(2))
                qrx_mos_str(m, ARG(2), sn, sizeof(sn));
            qrx_mos_log(m, "MakeClass(\"%s\"): superclass \"%s\" not available", id, sn);
            *r = 0;
            return 1;
        }
        *r = new_class(m, id, super, ARG(4), 0, -1);
        return 1;
    }
    if (IS("AddClass")) {
        cls_t *c = cls_of(ARG(1));
        if (c) {
            c->pub = 1;
            WR32(c->cl + CL_FLAGS, RD32(c->cl + CL_FLAGS) | 1u);
        }
        *r = 0;
        return 1;
    }
    if (IS("RemoveClass")) {
        cls_t *c = cls_of(ARG(1));
        if (c)
            c->pub = 0;
        *r = 0;
        return 1;
    }
    if (IS("FreeClass")) {
        cls_t *c = cls_of(ARG(1));
        *r = 0;
        if (c && c->builtin < 0 && !RD32(c->cl + CL_OBJECTCOUNT)) {
            uint32_t super = RD32(c->cl + CL_SUPER);
            if (super)
                WR32(super + CL_SUBCLASSCOUNT, RD32(super + CL_SUBCLASSCOUNT) - 1u);
            c->cl = 0;
            c->id[0] = 0;
            *r = 1;
        }
        return 1;
    }
    if (IS("NewObjectA")) {
        /* (classPtr, classID, tagList) */
        cls_t *c = ARG(1) ? cls_of(ARG(1)) : cls_by_id(m, ARG(2));
        uint32_t msg;
        *r = 0;
        if (!c) {
            char nm[48] = "";
            if (ARG(2))
                qrx_mos_str(m, ARG(2), nm, sizeof(nm));
#ifdef __AROS__
            if (strstr(nm, ".mui") || strstr(nm, ".mcc"))
                return 0;              /* a MUI class: Zune's, through QRXMorphOS' intuition */
#endif
            if (!ARG(1))
                qrx_mos_log(m, "NewObject: class \"%s\" not available", nm);
            return ARG(1) ? 0 : 1;     /* a class QRXOS4 does not know: maybe the window bridge's */
        }
        msg = msg2(m, OM_NEW, ARG(3), 0, 0);
        if (msg) {
            *r = dispatch(m, o, c->cl, c->cl, msg);
            qrx_mos_dealloc(m, msg);
        }
        return 1;
    }
    if (IS("DisposeObject") && is_obj(ARG(1))) {
        uint32_t msg = msg2(m, OM_DISPOSE, 0, 0, 0);
        if (msg) {
            dispatch(m, o, RD32(ARG(1) - 4u), ARG(1), msg);
            qrx_mos_dealloc(m, msg);
        }
        *r = 0;
        return 1;
    }
    if ((IS("SetAttrsA") || IS("SetGadgetAttrsA")) && is_obj(ARG(1))) {
        /* SetGadgetAttrsA(gadget, window, requester, tags): the window's GadgetInfo, so that a
         * program's class can draw the change at once */
        uint32_t msg = msg2(m, OM_SET, IS("SetAttrsA") ? ARG(2) : ARG(4),
                            IS("SetGadgetAttrsA") && ARG(2) ? qrx_os4_reaction_gi(m, o, ARG(2)) : 0, 0);
        *r = 0;
        if (msg) {
            *r = dispatch(m, o, RD32(ARG(1) - 4u), ARG(1), msg);
            qrx_mos_dealloc(m, msg);
        }
        return 1;
    }
    if (IS("GetAttr") && is_obj(ARG(2))) {
        /* (attrID, object, storage) */
        uint32_t msg = msg2(m, OM_GET, ARG(1), ARG(3), 0);
        *r = 0;
        if (msg) {
            *r = dispatch(m, o, RD32(ARG(2) - 4u), ARG(2), msg);
            qrx_mos_dealloc(m, msg);
        }
        return 1;
    }
    if (IS("IDoMethodA") && is_obj(ARG(1))) {
        if (m->trace && ARG(2))
            qrx_mos_log(m, "IDoMethodA(%08x) lr %08x: method %08x (%08x %08x %08x)", ARG(1), m->ppc.cpu.lr, RD32(ARG(2)), RD32(ARG(2) + 4),
                        RD32(ARG(2) + 8), RD32(ARG(2) + 12));
        *r = dispatch(m, o, RD32(ARG(1) - 4u), ARG(1), ARG(2));
        return 1;
    }
    if (IS("DoGadgetMethodA") && is_obj(ARG(1))) {
        /* (gadget, window, requester, msg): intuition puts the window's GadgetInfo into the
         * message, gpXXX_GInfo for GM_ methods, ops_GInfo for OM_SET/OM_UPDATE/OM_NOTIFY */
        uint32_t gi = ARG(2) && ARG(4) ? qrx_os4_reaction_gi(m, o, ARG(2)) : 0, id = ARG(4) ? RD32(ARG(4)) : 0;
        if (gi && id < 0x100u)
            WR32(ARG(4) + 4u, gi);
        else if (gi && (id == OM_SET || id == OM_UPDATE || id == OM_NOTIFY))
            WR32(ARG(4) + 8u, gi);
        *r = dispatch(m, o, RD32(ARG(1) - 4u), ARG(1), ARG(4));
        return 1;
    }
    if ((IS("ISetSuperAttrsA") || IS("ISetSuperAttrs")) && ARG(1) && is_obj(ARG(2))) {
        /* (class, object, tags): OM_SET to the superclass */
        uint32_t msg = msg2(m, OM_SET, IS("ISetSuperAttrs") ? qrx_os4_varargs(m) : ARG(3), 0, 0);
        *r = 0;
        if (msg) {
            *r = dispatch(m, o, RD32(ARG(1) + CL_SUPER), ARG(2), msg);
            qrx_mos_dealloc(m, msg);
        }
        return 1;
    }
    if (IS("IDoSuperMethodA") || IS("ICoerceMethodA")) {
        /* (class, object, msg): the superclass' dispatcher, or the class' own */
        uint32_t cl = ARG(1);
        *r = dispatch(m, o, IS("IDoSuperMethodA") ? RD32(cl + CL_SUPER) : cl, ARG(2), ARG(3));
        return 1;
    }
    if ((IS("DrawImage") || IS("DrawImageState")) && is_obj(ARG(2))) {
        /* (rp, image, left, top[, state, drawinfo]): IM_DRAW { id, rp, offset x<<16|y, state, drinfo } */
        uint32_t msg = qrx_mos_alloc(m, 24, MEMF_CLEAR);
        if (msg) {
            WR32(msg, IM_DRAW);
            WR32(msg + 4, ARG(1));
            WR32(msg + 8, (ARG(3) & 0xFFFFu) << 16 | (ARG(4) & 0xFFFFu));
            WR32(msg + 12, IS("DrawImageState") ? ARG(5) : 0);
            WR32(msg + 16, IS("DrawImageState") ? ARG(6) : 0);
            dispatch(m, o, RD32(ARG(2) - 4u), ARG(2), msg);
            qrx_mos_dealloc(m, msg);
        }
        *r = 0;
        return 1;
    }
    return 0;
#undef IS
}

/* utility CallHookPkt(hook, object, message) on a PowerPC hook. */
uint32_t qrx_os4_call_hook(qrx_mos_t *m, uint32_t hook, uint32_t obj, uint32_t msg)
{
    uint32_t args[3] = { hook, obj, msg };
    cls_t *c = cls_of(hook);
    if (c && c->builtin >= 0)
        return builtin(m, (qrx_os4_t *)m->ext, c->builtin, hook, obj, msg);
    if (!hook || !RD32(hook + 8))
        return 0;
    return qrx_mos_call_ppc(m, RD32(hook + 8), args, 3);
}

/* muimaster.library (MUI is no part of AmigaOS 4's SDK, so no table): a stand-in whose objects
 * are plain BOOPSI objects that never show; enough for programs that keep a status window. */
uint32_t qrx_os4_mui_method(qrx_mos_t *m, qrx_os4_t *o, uint32_t slot)
{
    uint32_t msg, r = 0;
    {
        char nm[48] = "";
        uint32_t va = qrx_os4_varargs(m), i;
        if (ARG(1) && slot == 5)
            qrx_mos_str(m, ARG(1), nm, sizeof(nm));
        qrx_mos_log(m, "muimaster slot %u (r4=%08x \"%s\") from 0x%08x", slot, ARG(1), nm, m->ppc.cpu.lr);
        for (i = 0; slot == 5 && i < 24; i++) {
            uint32_t t = RD32(va + 8u * i), v = RD32(va + 8u * i + 4u);
            char str[96] = "";
            if (!t)
                break;
            if ((t == 0x8042f8dcu || t == 0x8042ad3du || t == 0x804281b8u) && v)
                qrx_mos_str(m, v, str, sizeof(str));
            if (m->trace || str[0])
                qrx_mos_log(m, "   tag %08x = %08x %s", t, v, str);
        }
    }
    msg = msg2(m, OM_NEW, 0, 0, 0);
    if (msg && ncls > B_MUI) {
        r = dispatch(m, o, classes[B_MUI].cl, classes[B_MUI].cl, msg);
        qrx_mos_dealloc(m, msg);
    }
    if (r && (slot == 4 || slot == 5)) {
        /* MUI_NewObjectA(class, tags) / MUI_NewObject(class, tag, ...) */
        unsigned i;
        for (i = 0; i < MAX_MUI; i++)
            if (!muis[i].obj) {
                muis[i].obj = r;
                mui_tags(m, &muis[i], slot == 5 ? qrx_os4_varargs(m) : ARG(2));
                break;
            }
    }
    return r;
}
