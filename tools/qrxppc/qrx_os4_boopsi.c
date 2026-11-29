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

enum { B_ROOT, B_IMAGE, B_POINTER, B_MUI, B_COUNT };
#define MUIM_Application_Input 0x8042d0f5u
#define MUIM_Application_NewInput 0x80423ba6u
#define SIGBREAKF_CTRL_F 0x8000u

typedef struct {
    uint32_t cl;
    char id[48];
    int builtin;          /* B_..., -1 a program's */
    int pub;              /* AddClass'ed */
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

void qrx_os4_boopsi_init(qrx_mos_t *m, qrx_os4_t *o, uint32_t entry0)
{
    uint32_t root;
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
    if (b == B_MUI) {
        /* an application that never gets input: NewInput hands back a signal to wait for
         * (CTRL-F, which nobody sends) and no return id */
        if (id == MUIM_Application_NewInput && RD32(msg + 4)) {
            WR32(RD32(msg + 4), SIGBREAKF_CTRL_F);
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

int qrx_os4_boopsi_method(qrx_mos_t *m, qrx_os4_t *o, const char *name, uint32_t *r)
{
#define IS(x) (!strcmp(name, x))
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
        uint32_t msg = msg2(m, OM_SET, IS("SetAttrsA") ? ARG(2) : ARG(4), 0, 0);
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
        for (i = 0; m->trace && slot == 5 && i < 24; i++) {
            uint32_t t = RD32(va + 8u * i);
            qrx_mos_log(m, "   tag %08x = %08x", t, RD32(va + 8u * i + 4u));
            if (!t)
                break;
        }
    }
    msg = msg2(m, OM_NEW, 0, 0, 0);
    if (msg && ncls > B_MUI) {
        r = dispatch(m, o, classes[B_MUI].cl, classes[B_MUI].cl, msg);
        qrx_mos_dealloc(m, msg);
    }
    return r;
}
