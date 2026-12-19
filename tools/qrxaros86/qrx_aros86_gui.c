/*
 * QRXAROS86 phase 3: the GUI libraries (intuition, graphics, gadtools, layers, cybergraphics,
 * diskfont, asl, icon, workbench, datatypes, keymap, commodities) for AROS x86 and AArch64 programs.
 *
 * Every library gets its jump table from aros86_vectors_gui.h (gen_conf.py, from the AROS .conf
 * files); a function is implemented once, by name. Windows draw into 32-bit surfaces kept on the
 * host: graphics draws there (pens through a 256-entry palette, text with the 8x8 font), and in
 * QRX OS One 64 the surface goes to a native AROS window on QRXDesktop through WritePixelArray,
 * whose IDCMP messages come back to the program as IntuiMessages on its window's UserPort. On
 * Linux the surfaces can be written out as PPM files (QRX_AROS86_SHOT).
 */
#include "qrx_aros86.h"
#include "aros86_vectors_gui.h"
#include "../qrxppc/qrx_font8x8.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifdef __AROS__
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/cybergraphics.h>
#include <intuition/intuition.h>
#include <cybergraphx/cybergraphics.h>
#undef A
#endif

#define A(i) qa_arg(q, (i))
#define L (q->L)
#define SA(i) ((int32_t)(int16_t)A(i))            /* a WORD argument */

#define MAXSURF 64
#define MAXWIN 16

typedef struct surf {
    uint64_t bm;              /* the guest BitMap standing for it */
    int w, h;
    uint32_t *px;             /* 0xRRGGBB */
    int dirty;
    int win;                  /* window index + 1, or 0 */
} surf_t;

typedef struct gwin {
    int used;
    uint64_t win, rp, layer, bm, port;
    int surf;
    uint32_t idcmp;
    int z;                    /* depth: the higher, the nearer the front */
    char title[128];
#ifdef __AROS__
    struct Window *nw;
#endif
} gwin_t;

typedef struct {
    surf_t s[MAXSURF];
    gwin_t w[MAXWIN];
    uint64_t screen, dri, font, fontname, pens;
    uint64_t active;          /* the active window (IntuitionBase->ActiveWindow) */
    int zfront, zback;        /* the depths of the front- and backmost window so far */
    uint32_t pal[256];
    int npal;
    int scr_w, scr_h;
} gui_t;

static gui_t *G(qa_ctx *q);

/* --------------------------------------------------------------- surfaces */
static int surf_new(qa_ctx *q, int w, int h, uint64_t bm)
{
    gui_t *g = G(q);
    int i;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    for (i = 0; i < MAXSURF; i++)
        if (!g->s[i].px) {
            g->s[i].px = (uint32_t *)calloc((size_t)w * h, 4);
            if (!g->s[i].px) return -1;
            g->s[i].w = w; g->s[i].h = h; g->s[i].bm = bm; g->s[i].dirty = 1; g->s[i].win = 0;
            return i;
        }
    return -1;
}
static void surf_free(qa_ctx *q, int i)
{
    gui_t *g = G(q);
    if (i < 0 || i >= MAXSURF) return;
    free(g->s[i].px);
    memset(&g->s[i], 0, sizeof(g->s[i]));
}
static surf_t *surf_of_bm(qa_ctx *q, uint64_t bm)
{
    gui_t *g = G(q);
    int i;
    if (!bm) return NULL;
    for (i = 0; i < MAXSURF; i++) if (g->s[i].px && g->s[i].bm == bm) return &g->s[i];
    return NULL;
}
static surf_t *surf_of_rp(qa_ctx *q, uint64_t rp)
{
    return rp ? surf_of_bm(q, qa_rdptr(q, rp + L->RastPort_BitMap)) : NULL;
}

/* --------------------------------------------------------------- libraries */
typedef struct { const char *name; qa_fn fn; } impl_t;
static const impl_t impl[];
static const size_t nimpl;

typedef struct { const char *name; uint16_t version; const aros86_vec *v; uint32_t n; const aros86_vec *v0; uint32_t n0;
                 qa_libdef def[2]; qa_func *funcs[2]; } guilib_t;
static guilib_t libs[] = {
    { "intuition.library", 50, aros86_vec_intuition_library, AROS86_NVEC_intuition_library, aros86_vec0_intuition_library, AROS86_NVEC0_intuition_library },
    { "graphics.library", 50, aros86_vec_graphics_library, AROS86_NVEC_graphics_library, aros86_vec0_graphics_library, AROS86_NVEC0_graphics_library },
    { "gadtools.library", 50, aros86_vec_gadtools_library, AROS86_NVEC_gadtools_library, aros86_vec0_gadtools_library, AROS86_NVEC0_gadtools_library },
    { "layers.library", 50, aros86_vec_layers_library, AROS86_NVEC_layers_library, aros86_vec0_layers_library, AROS86_NVEC0_layers_library },
    { "cybergraphics.library", 50, aros86_vec_cybergraphics_library, AROS86_NVEC_cybergraphics_library, aros86_vec0_cybergraphics_library, AROS86_NVEC0_cybergraphics_library },
    { "diskfont.library", 50, aros86_vec_diskfont_library, AROS86_NVEC_diskfont_library, aros86_vec0_diskfont_library, AROS86_NVEC0_diskfont_library },
    { "asl.library", 50, aros86_vec_asl_library, AROS86_NVEC_asl_library, aros86_vec0_asl_library, AROS86_NVEC0_asl_library },
    { "icon.library", 50, aros86_vec_icon_library, AROS86_NVEC_icon_library, aros86_vec0_icon_library, AROS86_NVEC0_icon_library },
    { "workbench.library", 50, aros86_vec_workbench_library, AROS86_NVEC_workbench_library, aros86_vec0_workbench_library, AROS86_NVEC0_workbench_library },
    { "datatypes.library", 50, aros86_vec_datatypes_library, AROS86_NVEC_datatypes_library, aros86_vec0_datatypes_library, AROS86_NVEC0_datatypes_library },
    { "keymap.library", 50, aros86_vec_keymap_library, AROS86_NVEC_keymap_library, aros86_vec0_keymap_library, AROS86_NVEC0_keymap_library },
    { "commodities.library", 50, aros86_vec_commodities_library, AROS86_NVEC_commodities_library, aros86_vec0_commodities_library, AROS86_NVEC0_commodities_library },
    { "muimaster.library", 20, aros86_vec_muimaster_library, AROS86_NVEC_muimaster_library, aros86_vec0_muimaster_library, AROS86_NVEC0_muimaster_library },
};

/* i386 programs use ABI v0 (the alt-abiv0 branch numbers some vectors differently), the others v1 */
const qa_libdef *qa_gui_libdef(qa_ctx *q, const char *name, uint32_t version)
{
    size_t i, k, j, n, maxv;
    int abi0 = !q->is64;
    for (i = 0; i < sizeof(libs) / sizeof(libs[0]); i++) {
        guilib_t *l = &libs[i];
        const aros86_vec *v = abi0 ? l->v0 : l->v;
        uint32_t nv = abi0 ? l->n0 : l->n;
        qa_libdef *d = &l->def[abi0];
        if (strcmp(l->name, name)) continue;
        if (version > l->version) return NULL;
        if (!strcmp(name, "muimaster.library") && !qa_mui_available()) return NULL;   /* no Zune on Linux */
        if (!l->funcs[abi0]) {
            qa_func *f = (qa_func *)calloc(nv, sizeof(qa_func));
            if (!f) return NULL;
            l->funcs[abi0] = f;
            for (k = 0, n = 0, maxv = 0; k < nv; k++) {
                if (v[k].vec > maxv) maxv = v[k].vec;
                for (j = 0; j < nimpl; j++)
                    if (!strcmp(impl[j].name, v[k].name)) {
                        f[n].lvo = (int16_t)(-6 * (int)v[k].vec);
                        f[n].name = v[k].name;
                        f[n].fn = impl[j].fn;
                        n++;
                        break;
                    }
                if (j == nimpl)                 /* muimaster, and BOOPSI on MUI objects (qrx_aros86_mui.c) */
                    for (j = 0; j < qa_mui_nimpl; j++)
                        if (qa_mui_impl[j].name && !strcmp(qa_mui_impl[j].name, v[k].name)) {
                            f[n].lvo = (int16_t)(-6 * (int)v[k].vec);
                            f[n].name = v[k].name;
                            f[n].fn = qa_mui_impl[j].fn;
                            n++;
                            break;
                        }
            }
            d->name = l->name;
            d->version = l->version;
            d->funcs = f;
            d->nfuncs = (uint32_t)n;
            d->possize = 512;
            d->nvec = (uint32_t)maxv + 8;        /* a few spare vectors: calls there are logged, not jumps to 0 */
            d->names = (const qa_vecname *)v;
            d->nnames = nv;
        }
        return d;
    }
    return NULL;
}

static uint64_t g_zero(qa_ctx *q) { (void)q; return 0; }
static uint64_t g_one(qa_ctx *q) { (void)q; return 1; }

/* ---------------------------------------------------------- commodities
 * A CxObj here: type (4 bytes), active flag (4), arg1 and arg2 (pointers); the tree and the native
 * twin are kept on the host side. In QRX OS One 64 every broker, filter, sender, signal and translate
 * object has a native twin in the system's commodities.library: Exchange lists the commodity and sends
 * it its commands, and hotkeys (filters from input descriptions) fire. Their messages arrive at one
 * native port and become the program's own CxMsgs: CXM_IEVENT to the sender's port with its ID (a
 * CxSignal signals its task), CXM_COMMAND to the broker's port. A custom object (CxCustom) has a native custom twin that copies
 * each input event into a ring and signals us; the program's function then runs here with its own
 * copy of the event (what it changes in it does not reach the input stream). On Linux the objects
 * exist and nothing fires. */
#define CX_FILTER 1
#define CX_SEND 3
#define CX_SIGNAL 4
#define CX_TRANSLATE 5
#define CX_BROKER 6
#define CX_CUSTOM 8
#define CXM_IEVENT 0x20
#define CXM_COMMAND 0x40
#define MAXCX 256
#define CXMSG_OFF 64                  /* our fields after the exec Message: type, ID, data */
#ifdef __AROS__
#include <proto/commodities.h>
#include <libraries/commodities.h>
struct Library *CxBase;
static struct MsgPort *cx_nport;
/* CxCustom: the native action runs in input.device's task and only fills this ring */
typedef struct { LONG id; UBYTE cls, sub; UWORD code, qual; WORD x, y; ULONG secs, micro; } cx_ev;
#define CXRING 1024
static cx_ev cx_ring[CXRING];
static volatile ULONG cx_rhead, cx_rtail;
static struct Task *cx_task;
AROS_UFH3(static void, cx_custom_action,
          AROS_UFHA(CxMsg *, msg, A0),
          AROS_UFHA(CxObj *, co, A1),
          AROS_UFHA(struct Library *, base, A6))
{
    AROS_USERFUNC_INIT
    struct InputEvent *ie = (struct InputEvent *)CxMsgData(msg);
    ULONG h = cx_rhead;
    (void)co; (void)base;
    /* full: buttons, keys and moves still get in while timer ticks (10 a second) wait their turn */
    if (ie && h - cx_rtail < (ie->ie_Class == IECLASS_TIMER ? CXRING / 2 : CXRING)) {
        cx_ev *e = &cx_ring[h % CXRING];
        e->id = CxMsgID(msg); e->cls = ie->ie_Class; e->sub = ie->ie_SubClass;
        e->code = ie->ie_Code; e->qual = ie->ie_Qualifier;
        e->x = ie->ie_position.ie_xy.ie_x; e->y = ie->ie_position.ie_xy.ie_y;
        e->secs = ie->ie_TimeStamp.tv_secs; e->micro = ie->ie_TimeStamp.tv_micro;
        cx_rhead = h + 1;
        if (cx_task && cx_nport) Signal(cx_task, 1UL << cx_nport->mp_SigBit);
    }
    AROS_USERFUNC_EXIT
}
#endif
typedef struct {
    uint64_t o, parent;
    uint32_t type;
#ifdef __AROS__
    CxObj *n;
#endif
} cxo_t;
static cxo_t cxo[MAXCX];
static uint64_t cxmsgs[64];           /* CxMsgs handed to the program; freed once it replied them */

static void sync_ibase(qa_ctx *q);
static int cx_find(uint64_t o)
{
    int i;
    if (o) for (i = 0; i < MAXCX; i++) if (cxo[i].o == o) return i;
    return -1;
}
static uint64_t cx_new(qa_ctx *q, uint32_t type, uint64_t a1, uint64_t a2)
{
    uint64_t o = qa_alloc(q, 32, 1);
    int i;
    if (!o) return 0;
    qa_wr32(q, o, type); qa_wr32(q, o + 4, 1); qa_wr64(q, o + 8, a1); qa_wr64(q, o + 16, a2);
    for (i = 0; i < MAXCX; i++) if (!cxo[i].o) { cxo[i].o = o; cxo[i].parent = 0; cxo[i].type = type; break; }
#ifdef __AROS__
    if (i < MAXCX) {
        cxo[i].n = NULL;
        if (!CxBase) CxBase = OpenLibrary((CONST_STRPTR)"commodities.library", 37);
        if (CxBase && !cx_nport) cx_nport = CreateMsgPort();
        if (CxBase && cx_nport) {
            char str[256];
            str[0] = 0;
            if (type == CX_FILTER && a1) { qa_read(q, a1, str, sizeof(str) - 1); str[sizeof(str) - 1] = 0; }
            switch (type) {
            case CX_FILTER: cxo[i].n = CxFilter(a1 ? str : NULL); break;
            case CX_SEND: case CX_SIGNAL: cxo[i].n = CxSender(cx_nport, i); break;
            case CX_TRANSLATE: cxo[i].n = CxTranslate(NULL); break;
            case CX_CUSTOM:
                cx_task = FindTask(NULL);
                cxo[i].n = CxCustom(cx_custom_action, i);
                break;
            }
        }
    }
#endif
    return o;
}
static uint64_t cx_createcxobj(qa_ctx *q) { return cx_new(q, (uint32_t)A(0), A(1), A(2)); }
static uint64_t cx_broker(qa_ctx *q)
{
    uint64_t nb = A(0), err = A(1), o;
    int P = q->is64 ? 8 : 4, i;
    /* struct NewBroker: version, name, title, descr, unique, flags, pri, then nb_Port aligned (24 or 40) */
    o = cx_new(q, CX_BROKER, nb, nb ? qa_rdptr(q, nb + ((4 * P + 5 + P - 1) & ~(P - 1))) : 0);
    if (err) qa_wr32(q, err, o ? 0 : 1);                       /* CBERR_OK, CBERR_SYSERR */
    if (!o) return 0;
    qa_wr32(q, o + 4, 0);                                      /* brokers start inactive */
#ifdef __AROS__
    i = cx_find(o);
    if (i >= 0 && nb && CxBase && cx_nport) {
        static char nm[3][128];
        struct NewBroker n;
        LONG e = 0;
        int k;
        for (k = 0; k < 3; k++) {
            uint64_t sp = qa_rdptr(q, nb + (k + 1) * P);
            nm[k][0] = 0;
            if (sp) { qa_read(q, sp, nm[k], 127); nm[k][127] = 0; }
        }
        memset(&n, 0, sizeof(n));
        n.nb_Version = NB_VERSION;
        n.nb_Name = (STRPTR)nm[0]; n.nb_Title = (STRPTR)nm[1]; n.nb_Descr = (STRPTR)nm[2];
        n.nb_Unique = (WORD)qa_rd16(q, nb + 4 * P);
        n.nb_Flags = (WORD)qa_rd16(q, nb + 4 * P + 2);
        n.nb_Pri = (BYTE)qa_rd8(q, nb + 4 * P + 4);
        n.nb_Port = cx_nport;
        cxo[i].n = CxBroker(&n, &e);
        if (!cxo[i].n && e) {                                  /* CBERR_DUP: the same commodity runs */
            if (err) qa_wr32(q, err, (uint32_t)e);
            qa_free(q, o);
            cxo[i].o = 0;
            return 0;
        }
    }
#else
    (void)P; (void)i;
#endif
    return o;
}
static uint64_t cx_activate(qa_ctx *q)
{
    uint64_t o = A(0);
    uint32_t was;
    int i = cx_find(o);
    if (!o) return 0;
    was = qa_rd32(q, o + 4);
    qa_wr32(q, o + 4, A(1) ? 1 : 0);
#ifdef __AROS__
    if (i >= 0 && cxo[i].n) ActivateCxObj(cxo[i].n, A(1) ? 1 : 0);
#else
    (void)i;
#endif
    return was;
}
/* forgets the object (and with all its children; their native twins go with the parent's) */
static void cx_forget(qa_ctx *q, uint64_t o, int all, int native)
{
    int i = cx_find(o), k;
    if (i < 0) { if (o) qa_free(q, o); return; }
    if (all) for (k = 0; k < MAXCX; k++) if (cxo[k].o && cxo[k].parent == o) cx_forget(q, cxo[k].o, 1, 0);
#ifdef __AROS__
    if (native && cxo[i].n) { if (all) DeleteCxObjAll(cxo[i].n); else DeleteCxObj(cxo[i].n); }
    cxo[i].n = NULL;
#else
    (void)native;
#endif
    cxo[i].o = 0;
    qa_free(q, o);
}
static uint64_t cx_delete(qa_ctx *q) { cx_forget(q, A(0), 0, 1); return 0; }
static uint64_t cx_deleteall(qa_ctx *q) { cx_forget(q, A(0), 1, 1); return 0; }
static uint64_t cx_type(qa_ctx *q) { return A(0) ? qa_rd32(q, A(0)) : 0; }
/* AttachCxObj(head, co), EnqueueCxObj(head, co), InsertCxObj(head, co, pred) */
static uint64_t cx_attach(qa_ctx *q)
{
    int h = cx_find(A(0)), c = cx_find(A(1));
    if (c < 0) return 0;
    cxo[c].parent = A(0);
#ifdef __AROS__
    if (h >= 0 && cxo[h].n && cxo[c].n) AttachCxObj(cxo[h].n, cxo[c].n);
#else
    (void)h;
#endif
    return 0;
}
static uint64_t cx_remove(qa_ctx *q)
{
    int c = cx_find(A(0));
    if (c < 0) return 0;
    cxo[c].parent = 0;
#ifdef __AROS__
    if (cxo[c].n) RemoveCxObj(cxo[c].n);
#endif
    return 0;
}
static uint64_t cx_error(qa_ctx *q)
{
#ifdef __AROS__
    int i = cx_find(A(0));
    if (i >= 0 && cxo[i].n) return (uint64_t)(uint32_t)CxObjError(cxo[i].n);
#endif
    (void)q;
    return 0;
}
/* struct InputXpression: UBYTE version, class; UWORD code, codemask, qualifier, qualmask, qualsame */
static uint64_t cx_parseix(qa_ctx *q)
{
#ifdef __AROS__
    char str[256];
    IX ix;
    LONG r;
    if (!A(0)) return (uint64_t)-1;
    if (!CxBase) CxBase = OpenLibrary((CONST_STRPTR)"commodities.library", 37);
    if (!CxBase) return 0;
    qa_read(q, A(0), str, sizeof(str) - 1); str[sizeof(str) - 1] = 0;
    memset(&ix, 0, sizeof(ix));
    r = ParseIX((STRPTR)str, &ix);
    if (A(1)) {
        qa_wr8(q, A(1), ix.ix_Version); qa_wr8(q, A(1) + 1, ix.ix_Class);
        qa_wr16(q, A(1) + 2, ix.ix_Code); qa_wr16(q, A(1) + 4, ix.ix_CodeMask);
        qa_wr16(q, A(1) + 6, ix.ix_Qualifier); qa_wr16(q, A(1) + 8, ix.ix_QualMask); qa_wr16(q, A(1) + 10, ix.ix_QualSame);
    }
    return (uint64_t)(int64_t)r;
#else
    (void)q;
    return 0;                                                  /* the description is accepted */
#endif
}
static uint64_t cx_setfilter(qa_ctx *q)
{
#ifdef __AROS__
    int i = cx_find(A(0));
    char str[256];
    if (i < 0 || !cxo[i].n || !A(1)) return 0;
    qa_read(q, A(1), str, sizeof(str) - 1); str[sizeof(str) - 1] = 0;
    SetFilter(cxo[i].n, (STRPTR)str);
#endif
    (void)q;
    return 0;
}
static uint64_t cx_setfilterix(qa_ctx *q)
{
#ifdef __AROS__
    int i = cx_find(A(0));
    IX ix;
    uint64_t g = A(1);
    if (i < 0 || !cxo[i].n || !g) return 0;
    ix.ix_Version = qa_rd8(q, g); ix.ix_Class = qa_rd8(q, g + 1);
    ix.ix_Code = qa_rd16(q, g + 2); ix.ix_CodeMask = qa_rd16(q, g + 4);
    ix.ix_Qualifier = qa_rd16(q, g + 6); ix.ix_QualMask = qa_rd16(q, g + 8); ix.ix_QualSame = qa_rd16(q, g + 10);
    SetFilterIX(cxo[i].n, &ix);
#endif
    (void)q;
    return 0;
}
static int cx_ours(uint64_t m) { int i; if (m) for (i = 0; i < 64; i++) if (cxmsgs[i] == m) return 1; return 0; }
static uint64_t cx_msgtype(qa_ctx *q) { return cx_ours(A(0)) ? qa_rd32(q, A(0) + CXMSG_OFF) : 0; }
static uint64_t cx_msgid(qa_ctx *q) { return cx_ours(A(0)) ? (uint64_t)(int64_t)(int32_t)qa_rd32(q, A(0) + CXMSG_OFF + 4) : 0; }
static uint64_t cx_msgdata(qa_ctx *q) { return cx_ours(A(0)) ? qa_rdptr(q, A(0) + CXMSG_OFF + 8) : 0; }
static uint64_t cx_brokercommand(qa_ctx *q)
{
#ifdef __AROS__
    char str[128];
    if (!A(0) || !CxBase) return 0;
    LONG r;
    qa_read(q, A(0), str, sizeof(str) - 1); str[sizeof(str) - 1] = 0;
    r = BrokerCommand((STRPTR)str, (ULONG)A(1));
    if (q->trace) qa_log(q, "commodity: BrokerCommand(\"%s\", %lu) = %ld", str, (unsigned long)(ULONG)A(1), (long)r);
    return (uint64_t)(int64_t)r;
#else
    (void)q;
    return 0;
#endif
}
#ifdef __AROS__
/* a CxMsg for the program at its port; the ones it replied are freed first */
static void cx_post(qa_ctx *q, uint64_t port, uint32_t type, int32_t id)
{
    uint64_t m;
    int i, slot = -1;
    for (i = 0; i < 64; i++) {
        if (cxmsgs[i] && qa_rd8(q, cxmsgs[i] + L->Message_mn_Node + L->Node_ln_Type) == 6) { qa_free(q, cxmsgs[i]); cxmsgs[i] = 0; }
        if (!cxmsgs[i] && slot < 0) slot = i;
    }
    if (!port || slot < 0 || !(m = qa_alloc(q, CXMSG_OFF + 16, 1))) return;
    cxmsgs[slot] = m;
    qa_wr16(q, m + L->Message_mn_Length, CXMSG_OFF + 16);
    qa_wr32(q, m + CXMSG_OFF, type);
    qa_wr32(q, m + CXMSG_OFF + 4, (uint32_t)id);
    qa_wr8(q, m + L->Message_mn_Node + L->Node_ln_Type, 5);
    qa_addtail(q, port + L->MsgPort_mp_MsgList, m);
    qa_signal_port(q, port);
}
/* the native commodity messages: returns 1 if something reached the program */
static int cx_native_msgs(qa_ctx *q)
{
    CxMsg *m;
    int got = 0;
    if (!cx_nport) return 0;
    while (cx_rtail != cx_rhead) {          /* CxCustom: the program's function, one event at a time */
        cx_ev e = cx_ring[cx_rtail % CXRING];
        uint64_t o, ie, m2, args[2];
        int P = q->is64 ? 8 : 4;
        int ok, slot;
        cx_rtail++;
        if (e.id < 0 || e.id >= MAXCX || !cxo[e.id].o || cxo[e.id].type != CX_CUSTOM) continue;
        o = cxo[e.id].o;
        if (!(m2 = qa_alloc(q, CXMSG_OFF + 16 + 48, 1))) continue;
        ie = m2 + CXMSG_OFF + 16;            /* the InputEvent: next, class, subclass, code, qualifier, */
        {                                    /* the position union (pointer-aligned), timeval32 */
            uint64_t u = (P + 6 + P - 1) & ~(uint64_t)(P - 1);
            qa_wr8(q, ie + P, e.cls); qa_wr8(q, ie + P + 1, e.sub);
            qa_wr16(q, ie + P + 2, e.code); qa_wr16(q, ie + P + 4, e.qual);
            qa_wr16(q, ie + u, (uint16_t)e.x); qa_wr16(q, ie + u + 2, (uint16_t)e.y);
            qa_wr32(q, ie + u + P, e.secs); qa_wr32(q, ie + u + P + 4, e.micro);
        }
        qa_wr16(q, m2 + L->Message_mn_Length, CXMSG_OFF + 16);
        qa_wr32(q, m2 + CXMSG_OFF, CXM_IEVENT);
        qa_wr32(q, m2 + CXMSG_OFF + 4, (uint32_t)qa_rd64(q, o + 16));
        qa_wrptr(q, m2 + CXMSG_OFF + 8, ie);
        for (slot = 0; slot < 64 && cxmsgs[slot]; slot++) ;
        if (slot < 64) cxmsgs[slot] = m2;    /* so CxMsgType/ID/Data answer for it */
        args[0] = m2; args[1] = o;
        sync_ibase(q);                       /* the windows as they are now (EdgeSnap follows drags) */
        if (q->trace) qa_log(q, "commodity: custom function for object %ld, class %u code %u", (long)e.id, e.cls, e.code);
        qa_call_guest(q, qa_rd64(q, o + 8), 2, args, &ok);
        if (slot < 64) cxmsgs[slot] = 0;
        qa_free(q, m2);
        got = 1;
        if (!ok) break;
    }
    while ((m = (CxMsg *)GetMsg(cx_nport))) {
        ULONG t = CxMsgType(m);
        LONG id = CxMsgID(m);
        ReplyMsg((struct Message *)m);
        if (t == CXM_IEVENT && id >= 0 && id < MAXCX && cxo[id].o) {
            uint64_t o = cxo[id].o, a1 = qa_rd64(q, o + 8), a2 = qa_rd64(q, o + 16);
            if (q->trace) qa_log(q, "commodity: input event for object %ld", (long)id);
            if (cxo[id].type == CX_SIGNAL) qa_signal_task(q, a1, 1u << (a2 & 31));
            else cx_post(q, a1, CXM_IEVENT, (int32_t)a2);
            got = 1;
        } else if (t == CXM_COMMAND) {
            int i;
            for (i = 0; i < MAXCX; i++) if (cxo[i].o && cxo[i].type == CX_BROKER) break;
            if (q->trace) qa_log(q, "commodity: command %ld", (long)id);
            if (i < MAXCX) { cx_post(q, qa_rd64(q, cxo[i].o + 16), CXM_COMMAND, (int32_t)id); got = 1; }
        }
    }
    return got;
}
/* at the program's end: what it left of its commodity, and the native port */
void qa_cx_cleanup(qa_ctx *q)
{
    int i;
    CxMsg *m;
    for (i = 0; i < MAXCX; i++) if (cxo[i].o && cxo[i].type == CX_BROKER) cx_forget(q, cxo[i].o, 1, 1);
    for (i = 0; i < MAXCX; i++) if (cxo[i].o && !cxo[i].parent) cx_forget(q, cxo[i].o, 1, 1);
    if (cx_nport) { while ((m = (CxMsg *)GetMsg(cx_nport))) ReplyMsg((struct Message *)m); DeleteMsgPort(cx_nport); cx_nport = NULL; }
    if (CxBase) CloseLibrary(CxBase);
    CxBase = NULL;
}
static ULONG cx_sigmask(void) { return cx_nport ? 1UL << cx_nport->mp_SigBit : 0; }
#else
void qa_cx_cleanup(qa_ctx *q) { (void)q; }
#endif

/* --------------------------------------------------------------- tags */
static int tag_next(qa_ctx *q, uint64_t *t, uint32_t *tag, uint64_t *data)
{
    int guard = 0;
    while (*t && guard++ < 4096) {
        uint32_t tg = (uint32_t)qa_rdptr(q, *t + L->TagItem_ti_Tag);
        uint64_t d = qa_rdptr(q, *t + L->TagItem_ti_Data);
        if (tg == 0) { *t = 0; return 0; }
        if (tg == 1) { *t += L->TagItem_SIZE; continue; }
        if (tg == 2) { *t = d; continue; }
        if (tg == 3) { *t += L->TagItem_SIZE * (d + 1); continue; }
        *tag = tg; *data = d;
        *t += L->TagItem_SIZE;
        return 1;
    }
    *t = 0;
    return 0;
}
static uint64_t tag_get(qa_ctx *q, uint64_t list, uint32_t tag, uint64_t dflt)
{
    uint32_t tg;
    uint64_t d;
    while (tag_next(q, &list, &tg, &d)) if (tg == tag) return d;
    return dflt;
}

/* --------------------------------------------------------------- asl.library: file requesters
 * A guest FileRequester (fr_File, fr_Drawer, fr_NumArgs, fr_ArgList, fr_Pattern at the program's
 * pointer size) remembers the tags of AllocAslRequest; AslRequest opens a native ASL requester in
 * QRX OS One 64 and copies the choice back; on Linux it is cancelled. Other requester types fail. */
#ifdef __AROS__
#include <proto/asl.h>
#include <libraries/asl.h>
#endif
#define FR_FILE(q) ((q)->is64 ? 8u : 4u)
#define FR_DRAWER(q) ((q)->is64 ? 16u : 8u)
#define FR_NUMARGS(q) ((q)->is64 ? 44u : 32u)
#define FR_ARGLIST(q) ((q)->is64 ? 48u : 36u)
#define FR_PATTERN(q) ((q)->is64 ? 72u : 52u)
#define FR_SIZE 96u
#define FR_STR 512u            /* file, drawer, pattern, title buffers after the structure */
typedef struct { uint64_t g; int save, dirs; } aslreq_t;
static aslreq_t aslreqs[16];
static void asl_tags(qa_ctx *q, uint64_t g, uint64_t tags, aslreq_t *r)
{
    uint32_t tg;
    uint64_t d;
    char s[FR_STR];
    while (tag_next(q, &tags, &tg, &d)) {
        switch (tg) {
        case 0x80080001u: s[0] = 0; if (d) qa_str(q, d, s, sizeof(s)); qa_write(q, g + FR_SIZE + 3 * FR_STR, s, strlen(s) + 1); break;
        case 0x80080008u: s[0] = 0; if (d) qa_str(q, d, s, sizeof(s)); qa_write(q, g + FR_SIZE, s, strlen(s) + 1); break;
        case 0x80080009u: s[0] = 0; if (d) qa_str(q, d, s, sizeof(s)); qa_write(q, g + FR_SIZE + FR_STR, s, strlen(s) + 1); break;
        case 0x8008000Au: s[0] = 0; if (d) qa_str(q, d, s, sizeof(s)); qa_write(q, g + FR_SIZE + 2 * FR_STR, s, strlen(s) + 1); break;
        case 0x8008002Cu: r->save = d != 0; break;
        case 0x8008002Fu: r->dirs = d != 0; break;
        }
    }
}
static aslreq_t *asl_find(uint64_t g)
{
    int i;
    for (i = 0; i < 16; i++) if (aslreqs[i].g == g && g) return &aslreqs[i];
    return NULL;
}
static uint64_t asl_alloc(qa_ctx *q, uint32_t type, uint64_t tags)
{
    uint64_t g;
    aslreq_t *r;
    int i;
    if (type != 0) return 0;                       /* ASL_FileRequest only */
    for (i = 0; i < 16 && aslreqs[i].g; i++) ;
    if (i == 16) return 0;
    g = qa_alloc(q, FR_SIZE + 4 * FR_STR, 1);
    if (!g) return 0;
    r = &aslreqs[i];
    r->g = g; r->save = r->dirs = 0;
    qa_wrptr(q, g + FR_FILE(q), g + FR_SIZE);
    qa_wrptr(q, g + FR_DRAWER(q), g + FR_SIZE + FR_STR);
    qa_wrptr(q, g + FR_PATTERN(q), g + FR_SIZE + 2 * FR_STR);
    asl_tags(q, g, tags, r);
    return g;
}
static uint64_t asl_allocaslrequest(qa_ctx *q) { return asl_alloc(q, (uint32_t)A(0), A(1)); }
static uint64_t asl_allocfilerequest(qa_ctx *q) { return asl_alloc(q, 0, 0); }
static uint64_t asl_free(qa_ctx *q) { aslreq_t *r = asl_find(A(0)); (void)q; if (r) r->g = 0; return 0; }
static uint64_t asl_request(qa_ctx *q, uint64_t g, uint64_t tags)
{
    aslreq_t *r = asl_find(g);
    char file[FR_STR], drawer[FR_STR], pat[FR_STR], title[FR_STR];
    if (!r) return 0;
    asl_tags(q, g, tags, r);
    qa_str(q, g + FR_SIZE, file, sizeof(file));
    qa_str(q, g + FR_SIZE + FR_STR, drawer, sizeof(drawer));
    qa_str(q, g + FR_SIZE + 2 * FR_STR, pat, sizeof(pat));
    qa_str(q, g + FR_SIZE + 3 * FR_STR, title, sizeof(title));
#ifdef __AROS__
    {
        struct Library *AslBase = OpenLibrary((CONST_STRPTR)"asl.library", 37);
        struct FileRequester *fr;
        int ok = 0;
        if (!AslBase) return 0;
        fr = (struct FileRequester *)AllocAslRequestTags(ASL_FileRequest,
                ASLFR_TitleText, (IPTR)(title[0] ? title : "QRXAROS86"), ASLFR_InitialFile, (IPTR)file,
                ASLFR_InitialDrawer, (IPTR)drawer, ASLFR_InitialPattern, (IPTR)(pat[0] ? pat : "#?"),
                ASLFR_DoSaveMode, (IPTR)r->save, ASLFR_DrawersOnly, (IPTR)r->dirs, TAG_DONE);
        if (fr && AslRequest(fr, NULL)) {
            qa_write(q, g + FR_SIZE, fr->fr_File ? (const char *)fr->fr_File : "", strlen(fr->fr_File ? (const char *)fr->fr_File : "") + 1);
            qa_write(q, g + FR_SIZE + FR_STR, fr->fr_Drawer ? (const char *)fr->fr_Drawer : "", strlen(fr->fr_Drawer ? (const char *)fr->fr_Drawer : "") + 1);
            qa_wr32(q, g + FR_NUMARGS(q), 0);
            ok = 1;
        }
        if (fr) FreeAslRequest(fr);
        CloseLibrary(AslBase);
        return (uint64_t)ok;
    }
#else
    qa_log(q, "file requester \"%s\" (drawer \"%s\", file \"%s\"): cancelled on this host", title, drawer, file);
    return 0;
#endif
}
static uint64_t asl_aslrequest(qa_ctx *q) { return asl_request(q, A(0), A(1)); }
static uint64_t asl_requestfile(qa_ctx *q) { return asl_request(q, A(0), 0); }

/* --------------------------------------------------------------- pens and drawing */
static uint32_t pen_rgb(gui_t *g, uint32_t pen) { return g->pal[pen & 255]; }

static void plot(surf_t *s, int x, int y, uint32_t c)
{
    if (x >= 0 && y >= 0 && x < s->w && y < s->h) s->px[y * s->w + x] = c;
}
static void fill(surf_t *s, int x0, int y0, int x1, int y1, uint32_t c)
{
    int x, y;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= s->w) x1 = s->w - 1;
    if (y1 >= s->h) y1 = s->h - 1;
    for (y = y0; y <= y1; y++) for (x = x0; x <= x1; x++) s->px[y * s->w + x] = c;
    s->dirty = 1;
}
static void line(surf_t *s, int x0, int y0, int x1, int y1, uint32_t c)
{
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, e = dx + dy, n = 0;
    for (;;) {
        plot(s, x0, y0, c);
        if ((x0 == x1 && y0 == y1) || n++ > 100000) break;
        { int e2 = 2 * e; if (e2 >= dy) { e += dy; x0 += sx; } if (e2 <= dx) { e += dx; y0 += sy; } }
    }
    s->dirty = 1;
}
/* the 8x8 glyphs, scaled by sc; UTF-8 sequences and other bytes outside ASCII draw as '?' */
static int glyph_at(const uint8_t *str, int i, int n, int *len)
{
    uint8_t c = str[i];
    *len = 1;
    if (c < 0x80) return c;
    if ((c & 0xE0) == 0xC0) *len = 2; else if ((c & 0xF0) == 0xE0) *len = 3; else if ((c & 0xF8) == 0xF0) *len = 4;
    if (i + *len > n) *len = n - i;
    return '?';
}
static void text(surf_t *s, int x, int ytop, const uint8_t *str, int n, int sc, uint32_t fg, uint32_t bg, int jam2)
{
    int i, r, b, len;
    for (i = 0; i < n; i += len) {
        int c = glyph_at(str, i, n, &len);
        const uint8_t *gl;
        if (c < (int)QRX_FONT_FIRST || c > (int)QRX_FONT_LAST) c = c == '\t' ? ' ' : '?';
        gl = qrx_glyph8x8[c - QRX_FONT_FIRST];
        for (r = 0; r < 8 * sc; r++)
            for (b = 0; b < 8 * sc; b++) {
                if (gl[r / sc] >> (b / sc) & 1) plot(s, x + b, ytop + r, fg);
                else if (jam2) plot(s, x + b, ytop + r, bg);
            }
        x += 8 * sc;
    }
    s->dirty = 1;
}
static int text_chars(const uint8_t *str, int n)
{
    int i, k = 0, len;
    for (i = 0; i < n; i += len) { glyph_at(str, i, n, &len); k++; }
    return k;
}

/* the font a RastPort carries: its YSize picks the scale of the 8x8 glyphs */
static int rp_scale(qa_ctx *q, uint64_t rp)
{
    uint64_t f = qa_rdptr(q, rp + L->RastPort_Font);
    int ys = f ? qa_rd16(q, f + L->TextFont_tf_YSize) : 8;
    return ys >= 15 ? 2 : 1;
}

typedef struct { int fg, bg, mode; uint32_t cfg, cbg; } pens_t;
static void rp_pens(qa_ctx *q, uint64_t rp, pens_t *p)
{
    gui_t *g = G(q);
    p->fg = qa_rd8(q, rp + L->RastPort_FgPen);
    p->bg = qa_rd8(q, rp + L->RastPort_BgPen);
    p->mode = qa_rd8(q, rp + L->RastPort_DrawMode);
    p->cfg = pen_rgb(g, (uint32_t)p->fg);
    p->cbg = pen_rgb(g, (uint32_t)p->bg);
    if (p->mode & 4) { uint32_t t = p->cfg; p->cfg = p->cbg; p->cbg = t; }   /* INVERSVID */
}
static int16_t rd16s(qa_ctx *q, uint64_t a) { return (int16_t)qa_rd16(q, a); }

/* --------------------------------------------------------------- guest objects */
static uint64_t gstrdup(qa_ctx *q, const char *s) { return qa_strdup(q, s); }

static void init_rastport(qa_ctx *q, uint64_t rp)
{
    gui_t *g = G(q);
    qa_wr8(q, rp + L->RastPort_FgPen, 1);
    qa_wr8(q, rp + L->RastPort_BgPen, 0);
    qa_wr8(q, rp + L->RastPort_AOlPen, 1);
    qa_wr8(q, rp + L->RastPort_DrawMode, 1);     /* JAM2 */
    qa_wr16(q, rp + L->RastPort_LinePtrn, 0xFFFF);
    qa_wr8(q, rp + L->RastPort_Mask, 0xFF);
    qa_wrptr(q, rp + L->RastPort_Font, g->font);
    qa_wr16(q, rp + L->RastPort_TxHeight, 8);
    qa_wr16(q, rp + L->RastPort_TxWidth, 8);
    qa_wr16(q, rp + L->RastPort_TxBaseline, 6);
}

static uint64_t make_font(qa_ctx *q, const char *name, int ysize)
{
    uint64_t f = qa_alloc(q, L->TextFont_SIZE, 1);
    int sc = ysize >= 15 ? 2 : 1;
    qa_wrptr(q, f + L->TextFont_tf_Message + L->Message_mn_Node + L->Node_ln_Name, gstrdup(q, name));
    qa_wr8(q, f + L->TextFont_tf_Message + L->Message_mn_Node + L->Node_ln_Type, 12);   /* NT_FONT */
    qa_wr16(q, f + L->TextFont_tf_YSize, (uint16_t)(8 * sc));
    qa_wr16(q, f + L->TextFont_tf_XSize, (uint16_t)(8 * sc));
    qa_wr16(q, f + L->TextFont_tf_Baseline, (uint16_t)(6 * sc + sc - 1));
    qa_wr8(q, f + L->TextFont_tf_Flags, 0x40 | 0x20);     /* FPF_DESIGNED, FPF_ROMFONT-like */
    qa_wr8(q, f + L->TextFont_tf_LoChar, 32);
    qa_wr8(q, f + L->TextFont_tf_HiChar, 255);
    qa_wr16(q, f + L->TextFont_tf_BoldSmear, 1);
    qa_wr16(q, f + L->TextFont_tf_Accessors, 1);
    return f;
}

static void gui_init(qa_ctx *q, gui_t *g)
{
    static const uint32_t wb[8] = { 0xAAAAAA, 0x000000, 0xFFFFFF, 0x6688BB, 0xEE4444, 0x55DD55, 0x0044DD, 0xEE9900 };
    uint64_t scr, ta, dri, pens, bm, cm;
    static const uint16_t drp[12] = { 0, 1, 1, 2, 1, 3, 1, 0, 2, 1, 2, 1 };
    int i;
    memcpy(g->pal, wb, sizeof(wb));
    for (i = 8; i < 256; i++) g->pal[i] = 0;
    g->npal = 8;
    g->scr_w = 1024; g->scr_h = 768;
    g->font = make_font(q, "topaz.font", 8);
    ta = qa_alloc(q, L->TextAttr_SIZE, 1);
    qa_wrptr(q, ta + L->TextAttr_ta_Name, gstrdup(q, "topaz.font"));
    qa_wr16(q, ta + L->TextAttr_ta_YSize, 8);
    scr = qa_alloc(q, L->Screen_SIZE, 1);
    g->screen = scr;
    qa_wr16(q, scr + L->Screen_Width, (uint16_t)g->scr_w);
    qa_wr16(q, scr + L->Screen_Height, (uint16_t)g->scr_h);
    qa_wr16(q, scr + L->Screen_Flags, 0x0001 | 0x0100);     /* WBENCHSCREEN | PUBLICSCREEN */
    qa_wrptr(q, scr + L->Screen_Title, gstrdup(q, "Workbench Screen"));
    qa_wrptr(q, scr + L->Screen_DefaultTitle, qa_rdptr(q, scr + L->Screen_Title));
    qa_wr8(q, scr + L->Screen_BarHeight, 10);
    qa_wr8(q, scr + L->Screen_BarVBorder, 1);
    qa_wr8(q, scr + L->Screen_BarHBorder, 5);
    qa_wr8(q, scr + L->Screen_MenuVBorder, 2);
    qa_wr8(q, scr + L->Screen_MenuHBorder, 4);
    qa_wr8(q, scr + L->Screen_WBorTop, 2);
    qa_wr8(q, scr + L->Screen_WBorLeft, 4);
    qa_wr8(q, scr + L->Screen_WBorRight, 4);
    qa_wr8(q, scr + L->Screen_WBorBottom, 2);
    qa_wrptr(q, scr + L->Screen_Font, ta);
    init_rastport(q, scr + L->Screen_RastPort);
    bm = scr + L->Screen_BitMap_OBSOLETE;
    qa_wr16(q, bm + L->BitMap_BytesPerRow, (uint16_t)(g->scr_w * 4));
    qa_wr16(q, bm + L->BitMap_Rows, (uint16_t)g->scr_h);
    qa_wr8(q, bm + L->BitMap_Depth, 24);
    qa_wrptr(q, scr + L->Screen_RastPort + L->RastPort_BitMap, bm);
    cm = qa_alloc(q, 256, 1);
    qa_wrptr(q, scr + L->Screen_ViewPort + L->ViewPort_ColorMap, cm);
    qa_wr16(q, scr + L->Screen_ViewPort + L->ViewPort_DWidth, (uint16_t)g->scr_w);
    qa_wr16(q, scr + L->Screen_ViewPort + L->ViewPort_DHeight, (uint16_t)g->scr_h);
    dri = qa_alloc(q, L->DrawInfo_SIZE, 1);
    pens = qa_alloc(q, 2 * 16, 1);
    for (i = 0; i < 12; i++) qa_wr16(q, pens + 2 * i, drp[i]);
    qa_wr16(q, pens + 2 * 12, 0xFFFF);
    qa_wr16(q, dri + L->DrawInfo_dri_Version, 2);
    qa_wr16(q, dri + L->DrawInfo_dri_NumPens, 12);
    qa_wrptr(q, dri + L->DrawInfo_dri_Pens, pens);
    qa_wrptr(q, dri + L->DrawInfo_dri_Font, g->font);
    qa_wr16(q, dri + L->DrawInfo_dri_Depth, 24);
    qa_wr16(q, dri + L->DrawInfo_dri_Resolution, 44);
    qa_wr16(q, dri + L->DrawInfo_dri_Resolution + 2, 44);
    g->dri = dri;
    g->pens = pens;
}

/* --------------------------------------------------------------- windows */
#define WFLG_SIZEGADGET 0x1
#define WFLG_DRAGBAR 0x2
#define WFLG_DEPTHGADGET 0x4
#define WFLG_CLOSEGADGET 0x8
#define WFLG_BORDERLESS 0x800
#define WFLG_ACTIVATE 0x1000
#define WFLG_GIMMEZEROZERO 0x400
#define IDCMP_CLOSEWINDOW 0x200
#define IDCMP_REFRESHWINDOW 0x4
#define IDCMP_NEWSIZE 0x2
#define IDCMP_MOUSEBUTTONS 0x8
#define IDCMP_MOUSEMOVE 0x10
#define IDCMP_RAWKEY 0x400
#define IDCMP_VANILLAKEY 0x200000
#define IDCMP_ACTIVEWINDOW 0x40000
#define IDCMP_INTUITICKS 0x400000

static gwin_t *win_of(qa_ctx *q, uint64_t w)
{
    gui_t *g = G(q);
    int i;
    for (i = 0; i < MAXWIN; i++) if (g->w[i].used && g->w[i].win == w) return &g->w[i];
    return NULL;
}

static uint64_t new_port(qa_ctx *q)
{
    uint64_t p = qa_alloc(q, L->MsgPort_SIZE, 1);
    int i;
    qa_wr8(q, p + L->MsgPort_mp_Node + L->Node_ln_Type, 4);
    for (i = 31; i >= 16; i--) if (!(q->sig_alloc & (1u << i))) break;
    q->sig_alloc |= 1u << i;
    qa_wr8(q, p + L->MsgPort_mp_SigBit, (uint8_t)i);
    qa_wrptr(q, p + L->MsgPort_mp_SigTask, q->process);
    qa_newlist(q, p + L->MsgPort_mp_MsgList);
    return p;
}

/* the window's frame, drawn into its surface (in QRX OS One 64 the native window has its own) */
static void draw_frame(qa_ctx *q, gwin_t *w)
{
    gui_t *g = G(q);
    surf_t *s = &g->s[w->surf];
    uint64_t gw = w->win;
    int bl = qa_rd8(q, gw + L->Window_BorderLeft), bt = qa_rd8(q, gw + L->Window_BorderTop);
    int br = qa_rd8(q, gw + L->Window_BorderRight), bb = qa_rd8(q, gw + L->Window_BorderBottom);
    uint32_t shine = g->pal[2], shadow = g->pal[1], fillc = g->pal[3];
    if (!bl && !bt && !br && !bb) return;
    fill(s, 0, 0, s->w - 1, bt - 1, fillc);
    fill(s, 0, 0, bl - 1, s->h - 1, g->pal[0]);
    fill(s, s->w - br, 0, s->w - 1, s->h - 1, g->pal[0]);
    fill(s, 0, s->h - bb, s->w - 1, s->h - 1, g->pal[0]);
    if (bt > 2) fill(s, 0, 0, s->w - 1, bt - 1, fillc);
    line(s, 0, 0, s->w - 1, 0, shine);
    line(s, 0, 0, 0, s->h - 1, shine);
    line(s, s->w - 1, 0, s->w - 1, s->h - 1, shadow);
    line(s, 0, s->h - 1, s->w - 1, s->h - 1, shadow);
    if (w->title[0] && bt >= 10) text(s, bl + 20, (bt - 8) / 2, (const uint8_t *)w->title, (int)strlen(w->title), 1, g->pal[2], 0, 0);
}

#ifdef __AROS__
static void native_open(qa_ctx *q, gwin_t *w);
static void native_close(gwin_t *w);
static struct Window *fw_native(qa_ctx *q, uint64_t gw);
static void native_flush(qa_ctx *q, gwin_t *w);
static int native_poll(qa_ctx *q, int block);
#endif

/* IntuitionBase's FirstScreen, ActiveScreen and ActiveWindow, for programs and libraries that walk
 * intuition's lists (under LockIBase) */
/* the windows' layers in depth order: Screen->LayerInfo.top_layer, then Layer->back (front the
 * other way), as programs walk them to find which window is in front of which */
static void relink_layers(qa_ctx *q)
{
    gui_t *g = G(q);
    int order[MAXWIN], n = 0, i, j;
    for (i = 0; i < MAXWIN; i++) if (g->w[i].used && g->w[i].layer) order[n++] = i;
    for (i = 1; i < n; i++)
        for (j = i; j > 0 && g->w[order[j]].z > g->w[order[j - 1]].z; j--) { int t = order[j]; order[j] = order[j - 1]; order[j - 1] = t; }
    for (i = 0; i < n; i++) {
        uint64_t ly = g->w[order[i]].layer;
        qa_wrptr(q, ly + L->Layer_front, i ? g->w[order[i - 1]].layer : 0);
        qa_wrptr(q, ly + L->Layer_back, i + 1 < n ? g->w[order[i + 1]].layer : 0);
    }
    if (g->screen) qa_wrptr(q, g->screen + L->Screen_LayerInfo, n ? g->w[order[0]].layer : 0);   /* top_layer */
}
static uint64_t i_windowtofront(qa_ctx *q)
{
    gui_t *g = G(q);
    gwin_t *w = win_of(q, A(0));
#ifdef __AROS__
    if (!w) { struct Window *n = fw_native(q, A(0)); if (n) WindowToFront(n); }
#endif
    if (!w) return 0;
    w->z = ++g->zfront;
    relink_layers(q);
#ifdef __AROS__
    if (w->nw) WindowToFront(w->nw);
#endif
    return 0;
}
static uint64_t i_windowtoback(qa_ctx *q)
{
    gui_t *g = G(q);
    gwin_t *w = win_of(q, A(0));
#ifdef __AROS__
    if (!w) { struct Window *n = fw_native(q, A(0)); if (n) WindowToBack(n); }
#endif
    if (!w) return 0;
    w->z = --g->zback;
    relink_layers(q);
#ifdef __AROS__
    if (w->nw) WindowToBack(w->nw);
#endif
    return 0;
}

#ifdef __AROS__
/* QRX OS One 64: the other programs' windows on the public screen. Each native window that is not
 * one of ours gets a guest Window (and Layer) that mirrors its box, flags, title and borders; the
 * screen's window list, the layers' depth order and ActiveWindow follow the native ones. Calls
 * that move, size, raise or activate such a window go to the native window, if it still exists.
 * This is what a commodity like EdgeSnap needs to snap other programs' windows. */
#include <intuition/intuitionbase.h>
#include <graphics/clip.h>
#include <graphics/layers.h>
#define MAXFW 64
static struct { struct Window *n; uint64_t g, ly, title; const char *ntitle; } fw[MAXFW];
static uint64_t fw_guest(qa_ctx *q, struct Window *n)
{
    gui_t *g = G(q);
    int i, k = -1;
    for (i = 0; i < MAXWIN; i++) if (g->w[i].used && g->w[i].nw == n) return g->w[i].win;
    for (i = 0; i < MAXFW; i++) { if (fw[i].n == n) return fw[i].g; }
    return 0;
    (void)k;
}
static uint64_t fw_layer(qa_ctx *q, struct Window *n)
{
    gui_t *g = G(q);
    int i;
    for (i = 0; i < MAXWIN; i++) if (g->w[i].used && g->w[i].nw == n) return g->w[i].layer;
    for (i = 0; i < MAXFW; i++) if (fw[i].n == n) return fw[i].ly;
    return 0;
}
static void fw_fill(qa_ctx *q, int i, struct Window *n)
{
    gui_t *g = G(q);
    uint64_t gw = fw[i].g, ly = fw[i].ly;
    qa_wr16(q, gw + L->Window_LeftEdge, (uint16_t)n->LeftEdge);
    qa_wr16(q, gw + L->Window_TopEdge, (uint16_t)n->TopEdge);
    qa_wr16(q, gw + L->Window_Width, (uint16_t)n->Width);
    qa_wr16(q, gw + L->Window_Height, (uint16_t)n->Height);
    qa_wr16(q, gw + L->Window_MouseX, (uint16_t)n->MouseX);
    qa_wr16(q, gw + L->Window_MouseY, (uint16_t)n->MouseY);
    qa_wr16(q, gw + L->Window_MinWidth, (uint16_t)n->MinWidth);
    qa_wr16(q, gw + L->Window_MinHeight, (uint16_t)n->MinHeight);
    qa_wr16(q, gw + L->Window_MaxWidth, (uint16_t)n->MaxWidth);
    qa_wr16(q, gw + L->Window_MaxHeight, (uint16_t)n->MaxHeight);
    qa_wr32(q, gw + L->Window_Flags, (uint32_t)n->Flags);
    qa_wr8(q, gw + L->Window_BorderLeft, (uint8_t)n->BorderLeft);
    qa_wr8(q, gw + L->Window_BorderTop, (uint8_t)n->BorderTop);
    qa_wr8(q, gw + L->Window_BorderRight, (uint8_t)n->BorderRight);
    qa_wr8(q, gw + L->Window_BorderBottom, (uint8_t)n->BorderBottom);
    qa_wr16(q, gw + L->Window_GZZWidth, (uint16_t)n->GZZWidth);
    qa_wr16(q, gw + L->Window_GZZHeight, (uint16_t)n->GZZHeight);
    qa_wrptr(q, gw + L->Window_WScreen, g->screen);
    qa_wrptr(q, gw + L->Window_WLayer, ly);
    qa_wrptr(q, gw + L->Window_IFont, g->font);
    if ((const char *)n->Title != fw[i].ntitle) {
        if (fw[i].title) qa_free(q, fw[i].title);
        fw[i].title = n->Title ? qa_strdup(q, (const char *)n->Title) : 0;
        fw[i].ntitle = (const char *)n->Title;
        qa_wrptr(q, gw + L->Window_Title, fw[i].title);
    }
    qa_wrptr(q, ly + L->Layer_Window, gw);
    qa_wr16(q, ly + L->Layer_bounds + L->Rectangle_MinX, (uint16_t)n->LeftEdge);
    qa_wr16(q, ly + L->Layer_bounds + L->Rectangle_MinY, (uint16_t)n->TopEdge);
    qa_wr16(q, ly + L->Layer_bounds + L->Rectangle_MaxX, (uint16_t)(n->LeftEdge + n->Width - 1));
    qa_wr16(q, ly + L->Layer_bounds + L->Rectangle_MaxY, (uint16_t)(n->TopEdge + n->Height - 1));
    qa_wr16(q, ly + L->Layer_Width, (uint16_t)n->Width);
    qa_wr16(q, ly + L->Layer_Height, (uint16_t)n->Height);
}
/* rebuild the guest's view of the public screen from the native one */
static void fw_sync(qa_ctx *q)
{
    gui_t *g = G(q);
    struct Screen *scr;
    struct Window *n;
    struct Layer *nl;
    ULONG lk;
    uint64_t prev = 0, prevly = 0, first = 0, top = 0;
    int i, seen[MAXFW];
    if (!g->screen || !(scr = LockPubScreen(NULL))) return;
    for (i = 0; i < MAXFW; i++) seen[i] = 0;
    lk = LockIBase(0);
    for (n = scr->FirstWindow; n; n = n->NextWindow) {             /* the window list, native order */
        uint64_t gw = fw_guest(q, n);
        if (!gw) {
            int k = -1;
            for (i = 0; i < MAXFW; i++) if (!fw[i].n && fw[i].g) { k = i; break; }     /* a free mirror */
            if (k < 0) for (i = 0; i < MAXFW; i++) if (!fw[i].g) { k = i; break; }
            if (k < 0) continue;
            if (!fw[k].g) {
                fw[k].g = qa_alloc(q, L->Window_SIZE, 1);
                fw[k].ly = qa_alloc(q, L->Layer_SIZE, 1);
                if (!fw[k].g || !fw[k].ly) continue;
            }
            fw[k].n = n; fw[k].ntitle = (const char *)-1;
            gw = fw[k].g;
        }
        for (i = 0; i < MAXFW; i++) if (fw[i].n == n) { fw_fill(q, i, n); seen[i] = 1; }
        if (prev) qa_wrptr(q, prev + L->Window_NextWindow, gw); else first = gw;
        prev = gw;
    }
    for (i = 0; i < MAXWIN; i++)                                     /* ours that are not native (yet) */
        if (g->w[i].used && !g->w[i].nw) {
            if (prev) qa_wrptr(q, prev + L->Window_NextWindow, g->w[i].win); else first = g->w[i].win;
            prev = g->w[i].win;
        }
    if (prev) qa_wrptr(q, prev + L->Window_NextWindow, 0);
    qa_wrptr(q, g->screen + L->Screen_FirstWindow, first);
    for (nl = scr->LayerInfo.top_layer; nl; nl = nl->back) {         /* depth order, front first */
        uint64_t ly = nl->Window ? fw_layer(q, (struct Window *)nl->Window) : 0;
        if (!ly) continue;
        qa_wrptr(q, ly + L->Layer_front, prevly);
        qa_wrptr(q, ly + L->Layer_back, 0);
        if (prevly) qa_wrptr(q, prevly + L->Layer_back, ly); else top = ly;
        prevly = ly;
    }
    if (top) qa_wrptr(q, g->screen + L->Screen_LayerInfo, top);      /* top_layer */
    qa_wr16(q, g->screen + L->Screen_MouseX, (uint16_t)scr->MouseX);
    qa_wr16(q, g->screen + L->Screen_MouseY, (uint16_t)scr->MouseY);
    n = IntuitionBase->ActiveWindow;
    if (n && n->WScreen == scr) { uint64_t a = fw_guest(q, n); if (a) g->active = a; }
    UnlockIBase(lk);
    UnlockPubScreen(NULL, scr);
    for (i = 0; i < MAXFW; i++) if (!seen[i] && fw[i].n) fw[i].n = NULL;   /* closed: the mirror waits for reuse */
}
/* the native window behind a mirror, if it is still open */
static struct Window *fw_native(qa_ctx *q, uint64_t gw)
{
    struct Screen *scr;
    struct Window *n, *r = NULL;
    ULONG lk;
    int i;
    (void)q;
    for (i = 0; i < MAXFW; i++) if (gw && fw[i].g == gw && fw[i].n) break;
    if (i == MAXFW || !(scr = LockPubScreen(NULL))) return NULL;
    lk = LockIBase(0);
    for (n = scr->FirstWindow; n; n = n->NextWindow) if (n == fw[i].n) r = n;
    UnlockIBase(lk);
    UnlockPubScreen(NULL, scr);
    return r;
}
#endif
static void sync_ibase(qa_ctx *q)
{
    gui_t *g = G(q);
    uint32_t i;
#ifdef __AROS__
    fw_sync(q);
#endif
    if (!g->active) g->active = qa_rdptr(q, g->screen + L->Screen_FirstWindow);
    for (i = 0; i < q->nlibs; i++)
        if (!strcmp(q->libs[i].def->name, "intuition.library")) {
            uint64_t ib = q->libs[i].base;
            qa_wrptr(q, ib + L->IntuitionBase_FirstScreen, g->screen);
            qa_wrptr(q, ib + L->IntuitionBase_ActiveScreen, g->screen);
            qa_wrptr(q, ib + L->IntuitionBase_ActiveWindow, g->active);
        }
}
/* LockPubScreenList: the one public screen, "Workbench" (struct PubScreenNode: Node, psn_Screen) */
static uint64_t i_lockpubscreenlist(qa_ctx *q)
{
    static uint64_t list;
    gui_t *g = G(q);
    if (!list) {
        uint64_t n = qa_alloc(q, L->Node_SIZE + 4 * q->psize, 1);
        list = qa_alloc(q, L->List_SIZE, 1);
        if (!n || !list) return list = 0;
        qa_newlist(q, list);
        qa_wrptr(q, n + L->Node_ln_Name, qa_strdup(q, "Workbench"));
        qa_wrptr(q, n + L->Node_SIZE, g->screen);
        qa_addtail(q, list, n);
    }
    return list;
}
static uint64_t i_activatewindow(qa_ctx *q)
{
    gui_t *g = G(q);
    gwin_t *w = win_of(q, A(0));
#ifdef __AROS__
    if (!w) { struct Window *n = fw_native(q, A(0)); if (n) ActivateWindow(n); }
#endif
    if (w) { g->active = w->win; sync_ibase(q); }
    return 0;
}

static void gt_refresh(qa_ctx *q, uint64_t win);
static uint64_t i_openwindowtaglist(qa_ctx *q)
{
    gui_t *g = G(q);
    uint64_t nw = A(0), tags = A(1), t, d, gw, rp, ly, bm, scr = g->screen;
    uint32_t tg, flags = 0, idcmp = 0;
    int left = 0, top = 0, width = 200, height = 100, iw = -1, ih = -1, i, si;
    int minw = 0, minh = 0, maxw = 0, maxh = 0, bl, bt, br, bb;
    uint64_t title = 0, scrtitle = 0, gadgets = 0;
    gwin_t *w = NULL;
    if (nw) {
        left = rd16s(q, nw + L->NewWindow_LeftEdge); top = rd16s(q, nw + L->NewWindow_TopEdge);
        width = rd16s(q, nw + L->NewWindow_Width); height = rd16s(q, nw + L->NewWindow_Height);
        idcmp = qa_rd32(q, nw + L->NewWindow_IDCMPFlags); flags = qa_rd32(q, nw + L->NewWindow_Flags);
        title = qa_rdptr(q, nw + L->NewWindow_Title); gadgets = qa_rdptr(q, nw + L->NewWindow_FirstGadget);
        minw = rd16s(q, nw + L->NewWindow_MinWidth); minh = rd16s(q, nw + L->NewWindow_MinHeight);
        maxw = (uint16_t)qa_rd16(q, nw + L->NewWindow_MaxWidth); maxh = (uint16_t)qa_rd16(q, nw + L->NewWindow_MaxHeight);
    }
    t = tags;
    while (tag_next(q, &t, &tg, &d)) {
        switch (tg - 0x80000063u) {
        case 1: left = (int)(int32_t)d; break;
        case 2: top = (int)(int32_t)d; break;
        case 3: width = (int)(int32_t)d; break;
        case 4: height = (int)(int32_t)d; break;
        case 7: idcmp = (uint32_t)d; break;
        case 8: flags = (uint32_t)d; break;
        case 9: gadgets = d; break;
        case 11: title = d; break;
        case 12: scrtitle = d; break;
        case 15: minw = (int)(int32_t)d; break;
        case 16: minh = (int)(int32_t)d; break;
        case 17: maxw = (int)(uint32_t)d; break;
        case 18: maxh = (int)(uint32_t)d; break;
        case 19: iw = (int)(int32_t)d; break;
        case 20: ih = (int)(int32_t)d; break;
        case 30: if (d) flags |= WFLG_SIZEGADGET; else flags &= ~WFLG_SIZEGADGET; break;
        case 31: if (d) flags |= WFLG_DRAGBAR; else flags &= ~WFLG_DRAGBAR; break;
        case 32: if (d) flags |= WFLG_DEPTHGADGET; else flags &= ~WFLG_DEPTHGADGET; break;
        case 33: if (d) flags |= WFLG_CLOSEGADGET; else flags &= ~WFLG_CLOSEGADGET; break;
        case 34: if (d) flags |= 0x100; break;                          /* WA_Backdrop */
        case 35: if (d) flags |= 0x200; break;                          /* WA_ReportMouse */
        case 36: if (d) flags |= 0x20000; break;                        /* WA_NoCareRefresh */
        case 37: if (d) flags |= WFLG_BORDERLESS; else flags &= ~WFLG_BORDERLESS; break;
        case 38: if (d) flags |= WFLG_ACTIVATE; break;
        case 39: if (d) flags |= 0x10000; break;                        /* WA_RMBTrap */
        case 46: if (d) flags |= WFLG_GIMMEZEROZERO; break;
        default: break;
        }
    }
    for (i = 0; i < MAXWIN; i++) if (!g->w[i].used) { w = &g->w[i]; break; }
    if (!w) return 0;
    bl = br = qa_rd8(q, scr + L->Screen_WBorLeft);
    bt = qa_rd8(q, scr + L->Screen_WBorTop); bb = qa_rd8(q, scr + L->Screen_WBorBottom);
    if (title || (flags & (WFLG_DRAGBAR | WFLG_CLOSEGADGET | WFLG_DEPTHGADGET))) bt += 8 + 1;
    if (flags & WFLG_SIZEGADGET) bb = 10;
    if (flags & WFLG_BORDERLESS) bl = br = bt = bb = 0;
    if (iw >= 0) width = iw + bl + br;
    if (ih >= 0) height = ih + bt + bb;
    if (width < 1) width = 1;
    if (height < 1) height = 1;
    if (width > 4096) width = 4096;
    if (height > 4096) height = 4096;
    gw = qa_alloc(q, L->Window_SIZE, 1);
    rp = qa_alloc(q, L->RastPort_SIZE, 1);
    ly = qa_alloc(q, L->Layer_SIZE, 1);
    bm = qa_alloc(q, L->BitMap_SIZE, 1);
    si = surf_new(q, width, height, bm);
    if (!gw || !rp || !ly || !bm || si < 0) return 0;
    memset(w, 0, sizeof(*w));
    w->used = 1; w->win = gw; w->rp = rp; w->layer = ly; w->bm = bm; w->surf = si; w->idcmp = idcmp;
    g->s[si].win = (int)(w - g->w) + 1;
    if (title) qa_str(q, title, w->title, sizeof(w->title));
    qa_wr16(q, bm + L->BitMap_BytesPerRow, (uint16_t)(width * 4));
    qa_wr16(q, bm + L->BitMap_Rows, (uint16_t)height);
    qa_wr8(q, bm + L->BitMap_Depth, 24);
    init_rastport(q, rp);
    qa_wrptr(q, rp + L->RastPort_Layer, ly);
    qa_wrptr(q, rp + L->RastPort_BitMap, bm);
    qa_wrptr(q, ly + L->Layer_rp, rp);
    qa_wr16(q, ly + L->Layer_bounds + L->Rectangle_MinX, (uint16_t)left);
    qa_wr16(q, ly + L->Layer_bounds + L->Rectangle_MinY, (uint16_t)top);
    qa_wr16(q, ly + L->Layer_bounds + L->Rectangle_MaxX, (uint16_t)(left + width - 1));
    qa_wr16(q, ly + L->Layer_bounds + L->Rectangle_MaxY, (uint16_t)(top + height - 1));
    qa_wr16(q, ly + L->Layer_Width, (uint16_t)width);
    qa_wr16(q, ly + L->Layer_Height, (uint16_t)height);
    qa_wrptr(q, ly + L->Layer_Window, gw);
    qa_wr16(q, gw + L->Window_LeftEdge, (uint16_t)left);
    qa_wr16(q, gw + L->Window_TopEdge, (uint16_t)top);
    qa_wr16(q, gw + L->Window_Width, (uint16_t)width);
    qa_wr16(q, gw + L->Window_Height, (uint16_t)height);
    qa_wr16(q, gw + L->Window_MinWidth, (uint16_t)(minw ? minw : width));
    qa_wr16(q, gw + L->Window_MinHeight, (uint16_t)(minh ? minh : height));
    qa_wr16(q, gw + L->Window_MaxWidth, (uint16_t)(maxw ? maxw : width));
    qa_wr16(q, gw + L->Window_MaxHeight, (uint16_t)(maxh ? maxh : height));
    qa_wr32(q, gw + L->Window_Flags, flags | 0x2000);                  /* WFLG_WINDOWACTIVE */
    qa_wrptr(q, gw + L->Window_Title, title);
    qa_wrptr(q, gw + L->Window_ScreenTitle, scrtitle);
    qa_wrptr(q, gw + L->Window_WScreen, scr);
    qa_wrptr(q, gw + L->Window_RPort, rp);
    qa_wr8(q, gw + L->Window_BorderLeft, (uint8_t)bl);
    qa_wr8(q, gw + L->Window_BorderTop, (uint8_t)bt);
    qa_wr8(q, gw + L->Window_BorderRight, (uint8_t)br);
    qa_wr8(q, gw + L->Window_BorderBottom, (uint8_t)bb);
    qa_wrptr(q, gw + L->Window_FirstGadget, gadgets);
    qa_wr32(q, gw + L->Window_IDCMPFlags, idcmp);
    qa_wr8(q, gw + L->Window_DetailPen, 0);
    qa_wr8(q, gw + L->Window_BlockPen, 1);
    qa_wr16(q, gw + L->Window_GZZWidth, (uint16_t)(width - bl - br));
    qa_wr16(q, gw + L->Window_GZZHeight, (uint16_t)(height - bt - bb));
    qa_wrptr(q, gw + L->Window_WLayer, ly);
    qa_wrptr(q, gw + L->Window_IFont, g->font);
    qa_wrptr(q, gw + L->Window_NextWindow, qa_rdptr(q, scr + L->Screen_FirstWindow));
    qa_wrptr(q, scr + L->Screen_FirstWindow, gw);
    w->port = new_port(q);                                             /* WindowPort: replies */
    qa_wrptr(q, gw + L->Window_WindowPort, w->port);
    if (idcmp) qa_wrptr(q, gw + L->Window_UserPort, new_port(q));
    fill(&g->s[si], 0, 0, width - 1, height - 1, g->pal[0]);
    draw_frame(q, w);
    if (gadgets) gt_refresh(q, gw);
#ifdef __AROS__
    native_open(q, w);
#endif
    if (q->trace) qa_log(q, "window %d: %dx%d at %d,%d \"%s\" idcmp %x flags %x", (int)(w - g->w), width, height, left, top, w->title, idcmp, flags);
    w->z = ++g->zfront;
    relink_layers(q);
    g->active = gw;
    sync_ibase(q);
    return gw;
}
static uint64_t i_openwindow(qa_ctx *q)
{
    /* OpenWindow(nw): the tag list of an ExtNewWindow is not read */
    uint64_t save1;
    (void)save1;
    return i_openwindowtaglist(q);   /* A(1) is the base on i386: no tags then */
}

static void post_msg(qa_ctx *q, gwin_t *w, uint32_t cls, uint32_t code, uint32_t qual, uint64_t iaddr, int mx, int my);
/* a window's new place and size: the Window and its Layer, a surface of the new size with the old
 * picture in its corner, a redrawn frame, IDCMP_NEWSIZE/CHANGEWINDOW if the program asked */
static void win_box(qa_ctx *q, gwin_t *w, int left, int top, int width, int height)
{
    gui_t *g = G(q);
    uint64_t gw = w->win, ly = w->layer;
    surf_t *s = &g->s[w->surf];
    int bl = qa_rd8(q, gw + L->Window_BorderLeft), bt = qa_rd8(q, gw + L->Window_BorderTop);
    int br = qa_rd8(q, gw + L->Window_BorderRight), bb = qa_rd8(q, gw + L->Window_BorderBottom);
    int minw = (uint16_t)qa_rd16(q, gw + L->Window_MinWidth), minh = (uint16_t)qa_rd16(q, gw + L->Window_MinHeight);
    int maxw = (uint16_t)qa_rd16(q, gw + L->Window_MaxWidth), maxh = (uint16_t)qa_rd16(q, gw + L->Window_MaxHeight);
    int oldw = s->w, oldh = s->h, resized;
    if (minw && width < minw) width = minw;
    if (minh && height < minh) height = minh;
    if (maxw && maxw != 0xFFFF && width > maxw) width = maxw;
    if (maxh && maxh != 0xFFFF && height > maxh) height = maxh;
    if (width < 1) width = 1;
    if (height < 1) height = 1;
    if (width > 4096) width = 4096;
    if (height > 4096) height = 4096;
    resized = width != oldw || height != oldh;
    if (resized) {
        uint32_t *px = (uint32_t *)calloc((size_t)width * height, 4);
        int y, cw = width < oldw ? width : oldw;
        if (!px) return;
        for (y = 0; y < height && y < oldh; y++) memcpy(px + (size_t)y * width, s->px + (size_t)y * oldw, (size_t)cw * 4);
        for (y = 0; y < height; y++) {
            int x0 = y < oldh ? cw : 0, x;
            for (x = x0; x < width; x++) px[(size_t)y * width + x] = g->pal[0];
        }
        free(s->px);
        s->px = px; s->w = width; s->h = height; s->dirty = 1;
        qa_wr16(q, w->bm + L->BitMap_BytesPerRow, (uint16_t)(width * 4));
        qa_wr16(q, w->bm + L->BitMap_Rows, (uint16_t)height);
    }
    qa_wr16(q, gw + L->Window_LeftEdge, (uint16_t)left);
    qa_wr16(q, gw + L->Window_TopEdge, (uint16_t)top);
    qa_wr16(q, gw + L->Window_Width, (uint16_t)width);
    qa_wr16(q, gw + L->Window_Height, (uint16_t)height);
    qa_wr16(q, gw + L->Window_GZZWidth, (uint16_t)(width - bl - br));
    qa_wr16(q, gw + L->Window_GZZHeight, (uint16_t)(height - bt - bb));
    qa_wr16(q, ly + L->Layer_bounds + L->Rectangle_MinX, (uint16_t)left);
    qa_wr16(q, ly + L->Layer_bounds + L->Rectangle_MinY, (uint16_t)top);
    qa_wr16(q, ly + L->Layer_bounds + L->Rectangle_MaxX, (uint16_t)(left + width - 1));
    qa_wr16(q, ly + L->Layer_bounds + L->Rectangle_MaxY, (uint16_t)(top + height - 1));
    qa_wr16(q, ly + L->Layer_Width, (uint16_t)width);
    qa_wr16(q, ly + L->Layer_Height, (uint16_t)height);
    if (resized) draw_frame(q, w);
#ifdef __AROS__
    if (w->nw) {
        int borderless = (qa_rd32(q, gw + L->Window_Flags) & WFLG_BORDERLESS) != 0;
        int nwid = borderless ? width : width - bl - br + w->nw->BorderLeft + w->nw->BorderRight;
        int nhei = borderless ? height : height - bt - bb + w->nw->BorderTop + w->nw->BorderBottom;
        ChangeWindowBox(w->nw, left, top, nwid, nhei);
    }
#endif
    if (resized) post_msg(q, w, IDCMP_NEWSIZE, 0, 0, 0, 0, 0);
    post_msg(q, w, 0x02000000u /* IDCMP_CHANGEWINDOW */, 0, 0, 0, 0, 0);
}
#ifdef __AROS__
/* a mirrored window of another program: the native one gets the new box, the mirror shows it now */
static int fw_box(qa_ctx *q, uint64_t gw, int how, int a, int b, int c, int d)
{
    struct Window *n = fw_native(q, gw);
    int x, y, wd, ht;
    if (!n) return 0;
    x = rd16s(q, gw + L->Window_LeftEdge); y = rd16s(q, gw + L->Window_TopEdge);
    wd = rd16s(q, gw + L->Window_Width); ht = rd16s(q, gw + L->Window_Height);
    if (how == 0) { x = a; y = b; wd = c; ht = d; }
    else if (how == 1) { x += a; y += b; }
    else { wd += a; ht += b; }
    if (q->trace) qa_log(q, "window of another program \"%s\": box %d,%d %dx%d", n->Title ? (char *)n->Title : "", x, y, wd, ht);
    ChangeWindowBox(n, x, y, wd, ht);
    qa_wr16(q, gw + L->Window_LeftEdge, (uint16_t)x); qa_wr16(q, gw + L->Window_TopEdge, (uint16_t)y);
    qa_wr16(q, gw + L->Window_Width, (uint16_t)wd); qa_wr16(q, gw + L->Window_Height, (uint16_t)ht);
    return 1;
}
#else
static int fw_box(qa_ctx *q, uint64_t gw, int how, int a, int b, int c, int d) { (void)q; (void)gw; (void)how; (void)a; (void)b; (void)c; (void)d; return 0; }
#endif
static uint64_t i_changewindowbox(qa_ctx *q)
{
    gwin_t *w = win_of(q, A(0));
    if (w) win_box(q, w, (int)(int32_t)A(1), (int)(int32_t)A(2), (int)(int32_t)A(3), (int)(int32_t)A(4));
    else fw_box(q, A(0), 0, (int)(int32_t)A(1), (int)(int32_t)A(2), (int)(int32_t)A(3), (int)(int32_t)A(4));
    return 0;
}
static uint64_t i_movewindow(qa_ctx *q)
{
    gwin_t *w = win_of(q, A(0));
    if (!w) fw_box(q, A(0), 1, (int)(int32_t)A(1), (int)(int32_t)A(2), 0, 0);
    if (w) win_box(q, w, rd16s(q, w->win + L->Window_LeftEdge) + (int)(int32_t)A(1), rd16s(q, w->win + L->Window_TopEdge) + (int)(int32_t)A(2),
                   rd16s(q, w->win + L->Window_Width), rd16s(q, w->win + L->Window_Height));
    return 0;
}
static uint64_t i_sizewindow(qa_ctx *q)
{
    gwin_t *w = win_of(q, A(0));
    if (!w) fw_box(q, A(0), 2, (int)(int32_t)A(1), (int)(int32_t)A(2), 0, 0);
    if (w) win_box(q, w, rd16s(q, w->win + L->Window_LeftEdge), rd16s(q, w->win + L->Window_TopEdge),
                   rd16s(q, w->win + L->Window_Width) + (int)(int32_t)A(1), rd16s(q, w->win + L->Window_Height) + (int)(int32_t)A(2));
    return 0;
}

static void free_port(qa_ctx *q, uint64_t p)
{
    if (!p) return;
    q->sig_alloc &= ~(1u << (qa_rd8(q, p + L->MsgPort_mp_SigBit) & 31));
    qa_free(q, p);
}
static uint64_t i_closewindow(qa_ctx *q)
{
    gui_t *g = G(q);
    gwin_t *w = win_of(q, A(0));
    uint64_t scr = g->screen, p, prev = 0;
    if (!w) return 0;
#ifdef __AROS__
    native_close(w);
#endif
    for (p = qa_rdptr(q, scr + L->Screen_FirstWindow); p; prev = p, p = qa_rdptr(q, p + L->Window_NextWindow))
        if (p == w->win) {
            uint64_t nx = qa_rdptr(q, p + L->Window_NextWindow);
            if (prev) qa_wrptr(q, prev + L->Window_NextWindow, nx); else qa_wrptr(q, scr + L->Screen_FirstWindow, nx);
            break;
        }
    free_port(q, qa_rdptr(q, w->win + L->Window_UserPort));
    surf_free(q, w->surf);
    w->used = 0;
    relink_layers(q);
    if (g->active == w->win) g->active = 0;
    sync_ibase(q);
    return 0;
}

/* an IntuiMessage to the window's UserPort; the program replies it to the WindowPort, where the
 * next one is taken from */
static void post_msg(qa_ctx *q, gwin_t *w, uint32_t cls, uint32_t code, uint32_t qual, uint64_t iaddr, int mx, int my)
{
    uint64_t up = qa_rdptr(q, w->win + L->Window_UserPort), m;
    uint32_t want = qa_rd32(q, w->win + L->Window_IDCMPFlags);
    struct timespec ts;
    if (!up || !(want & cls)) return;
    m = qa_remhead(q, w->port + L->MsgPort_mp_MsgList);
    if (!m) m = qa_alloc(q, L->IntuiMessage_SIZE, 1);
    if (!m) return;
    clock_gettime(CLOCK_REALTIME, &ts);
    qa_wrptr(q, m + L->IntuiMessage_ExecMessage + L->Message_mn_ReplyPort, w->port);
    qa_wr16(q, m + L->IntuiMessage_ExecMessage + L->Message_mn_Length, (uint16_t)L->IntuiMessage_SIZE);
    qa_wr32(q, m + L->IntuiMessage_Class, cls);
    qa_wr16(q, m + L->IntuiMessage_Code, (uint16_t)code);
    qa_wr16(q, m + L->IntuiMessage_Qualifier, (uint16_t)qual);
    qa_wrptr(q, m + L->IntuiMessage_IAddress, iaddr);
    qa_wr16(q, m + L->IntuiMessage_MouseX, (uint16_t)mx);
    qa_wr16(q, m + L->IntuiMessage_MouseY, (uint16_t)my);
    qa_wr32(q, m + L->IntuiMessage_Seconds, (uint32_t)(ts.tv_sec - 252460800));
    qa_wr32(q, m + L->IntuiMessage_Micros, (uint32_t)(ts.tv_nsec / 1000));
    qa_wrptr(q, m + L->IntuiMessage_IDCMPWindow, w->win);
    qa_wr8(q, m + L->IntuiMessage_ExecMessage + L->Message_mn_Node + L->Node_ln_Type, 5);
    qa_addtail(q, up + L->MsgPort_mp_MsgList, m);
    qa_signal_port(q, up);
    if (cls != IDCMP_MOUSEMOVE) {
        qa_wr16(q, w->win + L->Window_MouseX, (uint16_t)mx);
        qa_wr16(q, w->win + L->Window_MouseY, (uint16_t)my);
    }
}

static uint64_t i_modifyidcmp(qa_ctx *q)
{
    gwin_t *w = win_of(q, A(0));
    uint32_t f = (uint32_t)A(1);
    if (!w) return 0;
    qa_wr32(q, w->win + L->Window_IDCMPFlags, f);
    if (f && !qa_rdptr(q, w->win + L->Window_UserPort)) qa_wrptr(q, w->win + L->Window_UserPort, new_port(q));
    if (!f) { free_port(q, qa_rdptr(q, w->win + L->Window_UserPort)); qa_wrptr(q, w->win + L->Window_UserPort, 0); }
    return 1;
}

/* screenshots (Linux; in QRX OS One 64 at every flush): every open window as PPM (QRX_AROS86_SHOT=file; window n > 0 as file.n) */
static void write_shots(qa_ctx *q)
{
    gui_t *g = G(q);
    const char *f = q->shot;
    int i, n = 0;
    if (!f || !*f) return;
    for (i = 0; i < MAXWIN; i++) {
        surf_t *s;
        char path[600];
        FILE *o;
        int k;
        if (!g->w[i].used) continue;
        s = &g->s[g->w[i].surf];
        if (n) snprintf(path, sizeof(path), "%s.%d", f, n); else snprintf(path, sizeof(path), "%s", f);
        n++;
        o = fopen(path, "wb");
        if (!o) continue;
        fprintf(o, "P6\n%d %d\n255\n", s->w, s->h);
        for (k = 0; k < s->w * s->h; k++) { uint32_t c = s->px[k]; fputc((int)(c >> 16 & 255), o); fputc((int)(c >> 8 & 255), o); fputc((int)(c & 255), o); }
        fclose(o);
    }
}

/* exec's Wait/WaitPort when nothing is there: windows open, so input can come. In QRX OS One 64
 * the native windows are waited on; on Linux the program is idle: the screenshots are written and
 * it ends (QRX_AROS86_IDLE=n first sends n IDCMP_INTUITICKS rounds). Returns 1 if signals came. */
static uint64_t first_idle;

/* Linux: the run limit with open windows (QRX_AROS86_SECONDS, default 3) */
static int over_limit(qa_ctx *q, uint64_t *left)
{
    const char *e = getenv("QRX_AROS86_SECONDS");
    uint64_t lim = (uint64_t)(e ? atof(e) * 1e6 : 3e6), now = qa_now_us();
    (void)q;
    if (!first_idle) first_idle = now;
    if (left) *left = now - first_idle < lim ? lim - (now - first_idle) : 0;
    return now - first_idle >= lim;
}
static void stop_idle(qa_ctx *q)
{
    write_shots(q);
    qa_log(q, "run limit with open windows: no input on this host; the program stops%s", q->shot ? " (screenshots written)" : "");
    q->exited = 1;
    q->exit_code = 0;
}

void qa_gui_poll(qa_ctx *q)
{
    gui_t *g = (gui_t *)q->gui;
    int i, any = 0;
    if (!g) return;
    qa_dev_due(q);
    for (i = 0; i < MAXWIN; i++) if (g->w[i].used) any = 1;
    if (!any) return;
#ifdef __AROS__
    for (i = 0; i < MAXWIN; i++) if (g->w[i].used) native_flush(q, &g->w[i]);
    native_poll(q, 0);
#else
    if (over_limit(q, NULL)) stop_idle(q);
#endif
}

int qa_gui_wait(qa_ctx *q)
{
    gui_t *g = (gui_t *)q->gui;
    int i, any = 0;
    int64_t tw;
    if (qa_dev_due(q)) return 1;
    tw = qa_dev_pending(q);
    if (g) for (i = 0; i < MAXWIN; i++) if (g->w[i].used) any = 1;
    if (!any) {
        if (tw >= 0) {
            usleep((useconds_t)tw);
            qa_dev_due(q);
            return 1;
        }
        /* nothing can wake the program but a break (a commodity in the background) */
#ifdef __AROS__
        {   /* or a MUI application's Zune signals (qrx_aros86_mui.c) */
            ULONG got = Wait((1UL << 12) | qa_mui_hostmask(q) | cx_sigmask() | qa_rexx_sigmask());     /* SIGBREAKF_CTRL_C */
            if (got & (1UL << 12)) q->sig_recvd |= 1u << 12;
            qa_mui_got(q, (uint32_t)got);
            cx_native_msgs(q);
            qa_rexx_msgs(q);
            return 1;
        }
#else
        {
            uint64_t left;
            if (!over_limit(q, &left)) usleep((useconds_t)left);
            qa_log(q, "run limit: the program waits for a break that cannot come on this host; it stops");
            q->exited = 1;
            q->exit_code = 0;
            return 0;
        }
#endif
    }
#ifdef __AROS__
    for (i = 0; i < MAXWIN; i++) if (g->w[i].used) native_flush(q, &g->w[i]);
    return native_poll(q, tw < 0 ? -1 : (int)(tw / 1000)) | qa_dev_due(q);
#else
    {
        /* Linux: no input. The program runs on its timers until the run limit, then the
         * screenshots are written and it ends. */
        uint64_t left;
        int ticks = 0;
        for (i = 0; i < MAXWIN; i++)
            if (g->w[i].used && (qa_rd32(q, g->w[i].win + L->Window_IDCMPFlags) & IDCMP_INTUITICKS)) ticks = 1;
        if (ticks && (tw < 0 || tw > 100000)) tw = 100000;     /* IntuiTicks: ten a second */
        if (tw >= 0 && !over_limit(q, &left)) {
            if (tw > 0) usleep((useconds_t)((uint64_t)tw < left ? (uint64_t)tw : left));
            if (ticks)
                for (i = 0; i < MAXWIN; i++) if (g->w[i].used) post_msg(q, &g->w[i], IDCMP_INTUITICKS, 0, 0, 0, 0, 0);
            if (qa_dev_due(q) || ticks) return 1;
            if (!over_limit(q, NULL)) return 1;
        }
        stop_idle(q);
        return 0;
    }
#endif
}

/* --------------------------------------------------------------- intuition: screens */
static uint64_t i_lockpubscreen(qa_ctx *q) { return G(q)->screen; }
static uint64_t i_getscreendrawinfo(qa_ctx *q) { return G(q)->dri; }
static uint64_t i_screentofront(qa_ctx *q) { (void)q; return 0; }
/* a Layer_Info of the program's own (no layers are made in it here), an AppWindow that never gets
 * a drop: both just memory the program can free again */
static uint64_t l_newlayerinfo(qa_ctx *q) { return qa_alloc(q, 256, 1); }
/* a layer on the program's own bitmap (an off-screen buffer): its RastPort draws into the bitmap;
 * drawing does not add the layer's position, so it serves layers at 0,0 (the usual case) */
static uint64_t l_createlayer(qa_ctx *q)
{
    uint64_t bm = A(1), ly = qa_alloc(q, L->Layer_SIZE, 1), rp = qa_alloc(q, L->RastPort_SIZE, 1);
    int32_t x0 = (int32_t)A(2), y0 = (int32_t)A(3), x1 = (int32_t)A(4), y1 = (int32_t)A(5);
    if (!ly || !rp) return 0;
    init_rastport(q, rp);
    qa_wrptr(q, rp + L->RastPort_Layer, ly);
    qa_wrptr(q, rp + L->RastPort_BitMap, bm);
    qa_wrptr(q, ly + L->Layer_rp, rp);
    qa_wr16(q, ly + L->Layer_bounds + L->Rectangle_MinX, (uint16_t)x0);
    qa_wr16(q, ly + L->Layer_bounds + L->Rectangle_MinY, (uint16_t)y0);
    qa_wr16(q, ly + L->Layer_bounds + L->Rectangle_MaxX, (uint16_t)x1);
    qa_wr16(q, ly + L->Layer_bounds + L->Rectangle_MaxY, (uint16_t)y1);
    qa_wr16(q, ly + L->Layer_Width, (uint16_t)(x1 - x0 + 1));
    qa_wr16(q, ly + L->Layer_Height, (uint16_t)(y1 - y0 + 1));
    qa_wr16(q, ly + L->Layer_Flags, (uint16_t)A(6));
    if (q->trace && (x0 || y0)) qa_log(q, "CreateUpfrontLayer at %d,%d: drawing is not offset", x0, y0);
    return ly;
}
static uint64_t l_deletelayer(qa_ctx *q)
{
    uint64_t ly = A(1);
    if (!ly) return 0;
    qa_free(q, qa_rdptr(q, ly + L->Layer_rp));
    qa_free(q, ly);
    return 1;
}
static uint64_t g_freearg0(qa_ctx *q) { if (A(0)) qa_free(q, A(0)); return 1; }
static uint64_t w_addappwindow(qa_ctx *q) { return qa_alloc(q, 64, 1); }
/* a program's own screen is the Workbench screen on QRXDesktop: its windows open there */
static uint64_t i_openscreen(qa_ctx *q)
{
    if (q->trace) qa_log(q, "OpenScreen: the program's windows go to the Workbench screen");
    return G(q)->screen;
}
static uint64_t i_getvisualinfo(qa_ctx *q) { return G(q)->screen; }
static uint64_t i_lockibase(qa_ctx *q) { sync_ibase(q); return 0; }

static uint64_t i_setwindowtitles(qa_ctx *q)
{
    gwin_t *w = win_of(q, A(0));
    uint64_t t = A(1);
    if (!w) return 0;
    if (t != (uint64_t)-1 && (q->is64 || t != 0xFFFFFFFFu)) {
        qa_wrptr(q, w->win + L->Window_Title, t);
        w->title[0] = 0;
        if (t) qa_str(q, t, w->title, sizeof(w->title));
        draw_frame(q, w);
#ifdef __AROS__
        if (w->nw) SetWindowTitles(w->nw, (CONST_STRPTR)w->title, (CONST_STRPTR)~0);
#endif
    }
    return 0;
}

/* --------------------------------------------------------------- graphics */
static uint64_t g_setapen(qa_ctx *q) { qa_wr8(q, A(0) + L->RastPort_FgPen, (uint8_t)A(1)); return 0; }
static uint64_t g_setbpen(qa_ctx *q) { qa_wr8(q, A(0) + L->RastPort_BgPen, (uint8_t)A(1)); return 0; }
static uint64_t g_setdrmd(qa_ctx *q) { qa_wr8(q, A(0) + L->RastPort_DrawMode, (uint8_t)A(1)); return 0; }
static uint64_t g_setoutlinepen(qa_ctx *q) { qa_wr8(q, A(0) + L->RastPort_AOlPen, (uint8_t)A(1)); return 0; }
static uint64_t g_setabpendrmd(qa_ctx *q)
{
    qa_wr8(q, A(0) + L->RastPort_FgPen, (uint8_t)A(1));
    qa_wr8(q, A(0) + L->RastPort_BgPen, (uint8_t)A(2));
    qa_wr8(q, A(0) + L->RastPort_DrawMode, (uint8_t)A(3));
    return 0;
}
static uint64_t g_getapen(qa_ctx *q) { return qa_rd8(q, A(0) + L->RastPort_FgPen); }
static uint64_t g_getbpen(qa_ctx *q) { return qa_rd8(q, A(0) + L->RastPort_BgPen); }
static uint64_t g_getdrmd(qa_ctx *q) { return qa_rd8(q, A(0) + L->RastPort_DrawMode); }
static uint64_t g_getoutlinepen(qa_ctx *q) { return qa_rd8(q, A(0) + L->RastPort_AOlPen); }
static uint64_t g_move(qa_ctx *q)
{
    qa_wr16(q, A(0) + L->RastPort_cp_x, (uint16_t)A(1));
    qa_wr16(q, A(0) + L->RastPort_cp_y, (uint16_t)A(2));
    return 0;
}
/* QRX OS One 64: COMPLEMENT drawing into the screen's own bitmap (a commodity's drag frame, as
 * EdgeSnap's preview) is done on the native public screen too; drawn twice it is gone again, so
 * no colours are involved and nothing is left behind */
static int scr_complement(qa_ctx *q, uint64_t rp, int rect, int x0, int y0, int x1, int y1)
{
#ifdef __AROS__
    gui_t *g = G(q);
    uint64_t bm = qa_rdptr(q, rp + L->RastPort_BitMap);
    struct Screen *scr;
    struct RastPort r;
    if (!g->screen || !bm || bm != qa_rdptr(q, g->screen + L->Screen_RastPort + L->RastPort_BitMap)) return 0;
    if (!(qa_rd8(q, rp + L->RastPort_DrawMode) & 2) || !(scr = LockPubScreen(NULL))) return 0;
    r = scr->RastPort;
    r.Layer = NULL;
    SetDrMd(&r, COMPLEMENT);
    SetWriteMask(&r, 0xFF);
    if (rect) {
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 >= scr->Width) x1 = scr->Width - 1;
        if (y1 >= scr->Height) y1 = scr->Height - 1;
        if (x0 <= x1 && y0 <= y1) RectFill(&r, x0, y0, x1, y1);
    } else { Move(&r, x0, y0); Draw(&r, x1, y1); }
    UnlockPubScreen(NULL, scr);
    return 1;
#else
    (void)q; (void)rp; (void)rect; (void)x0; (void)y0; (void)x1; (void)y1;
    return 0;
#endif
}
static uint64_t g_draw(qa_ctx *q)
{
    uint64_t rp = A(0);
    surf_t *s = surf_of_rp(q, rp);
    int x0 = rd16s(q, rp + L->RastPort_cp_x), y0 = rd16s(q, rp + L->RastPort_cp_y);
    pens_t p;
    rp_pens(q, rp, &p);
    if (s) line(s, x0, y0, SA(1), SA(2), p.cfg);
    scr_complement(q, rp, 0, x0, y0, SA(1), SA(2));
    qa_wr16(q, rp + L->RastPort_cp_x, (uint16_t)A(1));
    qa_wr16(q, rp + L->RastPort_cp_y, (uint16_t)A(2));
    return 0;
}
static uint64_t g_polydraw(qa_ctx *q)
{
    uint64_t rp = A(0), arr = A(2);
    int n = (int)(int32_t)A(1), i, x0 = rd16s(q, rp + L->RastPort_cp_x), y0 = rd16s(q, rp + L->RastPort_cp_y);
    surf_t *s = surf_of_rp(q, rp);
    pens_t p;
    rp_pens(q, rp, &p);
    for (i = 0; i < n && i < 65536; i++) {
        int x = rd16s(q, arr + 4 * (uint64_t)i), y = rd16s(q, arr + 4 * (uint64_t)i + 2);
        if (s) line(s, x0, y0, x, y, p.cfg);
        x0 = x; y0 = y;
    }
    qa_wr16(q, rp + L->RastPort_cp_x, (uint16_t)x0);
    qa_wr16(q, rp + L->RastPort_cp_y, (uint16_t)y0);
    return 0;
}
static uint64_t g_rectfill(qa_ctx *q)
{
    surf_t *s = surf_of_rp(q, A(0));
    pens_t p;
    rp_pens(q, A(0), &p);
    scr_complement(q, A(0), 1, SA(1), SA(2), SA(3), SA(4));
    if (s) {
        if ((p.mode & 2)) {                                          /* COMPLEMENT */
            int x, y;
            for (y = SA(2); y <= SA(4); y++) for (x = SA(1); x <= SA(3); x++)
                if (x >= 0 && y >= 0 && x < s->w && y < s->h) s->px[y * s->w + x] ^= 0xFFFFFF;
            s->dirty = 1;
        } else fill(s, SA(1), SA(2), SA(3), SA(4), p.cfg);
    }
    return 0;
}
/* BltTemplate(source, xSrc, srcMod, rp, xDest, yDest, xSize, ySize): a 1-bit template (MSB first,
 * srcMod bytes a row) in the RastPort's pens and draw mode: JAM1 the set bits in the A pen, JAM2
 * the clear ones in the B pen too, COMPLEMENT inverts, INVERSVID swaps set and clear */
static uint64_t g_blttemplate(qa_ctx *q)
{
    surf_t *s = surf_of_rp(q, A(3));
    uint64_t src = A(0);
    int xs = SA(1), mod = SA(2), xd = SA(4), yd = SA(5), w = SA(6), h = SA(7), x, y;
    pens_t p;
    if (!s || !src || w <= 0 || h <= 0 || w > 4096 || h > 4096) return 0;
    rp_pens(q, A(3), &p);
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            int b = xs + x, on = (qa_rd8(q, src + (uint64_t)((int64_t)y * mod + (b >> 3))) >> (7 - (b & 7))) & 1;
            int dx = xd + x, dy = yd + y;
            if (p.mode & 4) on = !on;                                   /* INVERSVID */
            if (dx < 0 || dy < 0 || dx >= s->w || dy >= s->h) continue;
            if (p.mode & 2) { if (on) s->px[dy * s->w + dx] ^= 0xFFFFFF; }
            else if (on) s->px[dy * s->w + dx] = p.cfg;
            else if (p.mode & 1) s->px[dy * s->w + dx] = p.cbg;
        }
    s->dirty = 1;
    return 0;
}
/* ItemAddress(strip, number): the MenuItem a menu number names (menu bits 0-4, item 5-10, sub
 * 11-15; 31/63/31 = none), 0 for MENUNULL or one past the end */
static uint64_t i_itemaddress(qa_ctx *q)
{
    uint64_t m = A(0), it;
    uint32_t n = (uint32_t)A(1) & 0xFFFF, mn = n & 31, in = (n >> 5) & 63, sn = (n >> 11) & 31, k;
    if (n == 0xFFFF || !m || mn == 31) return 0;
    for (k = 0; k < mn && m; k++) m = qa_rdptr(q, m + L->Menu_NextMenu);
    if (!m || in == 63) return 0;
    for (it = qa_rdptr(q, m + L->Menu_FirstItem), k = 0; k < in && it; k++) it = qa_rdptr(q, it + L->MenuItem_NextItem);
    if (!it || sn == 31) return it;
    for (it = qa_rdptr(q, it + L->MenuItem_SubItem), k = 0; k < sn && it; k++) it = qa_rdptr(q, it + L->MenuItem_NextItem);
    return it;
}
static uint64_t g_eraserect(qa_ctx *q)
{
    surf_t *s = surf_of_rp(q, A(0));
    if (s) fill(s, SA(1), SA(2), SA(3), SA(4), G(q)->pal[0]);
    return 0;
}
static uint64_t g_setrast(qa_ctx *q)
{
    surf_t *s = surf_of_rp(q, A(0));
    if (s) fill(s, 0, 0, s->w - 1, s->h - 1, pen_rgb(G(q), (uint32_t)A(1)));
    return 0;
}
static uint64_t g_writepixel(qa_ctx *q)
{
    surf_t *s = surf_of_rp(q, A(0));
    pens_t p;
    rp_pens(q, A(0), &p);
    if (s) { plot(s, SA(1), SA(2), p.cfg); s->dirty = 1; }
    return 0;
}
static uint64_t g_readpixel(qa_ctx *q)
{
    surf_t *s = surf_of_rp(q, A(0));
    gui_t *g = G(q);
    int x = SA(1), y = SA(2), i;
    uint32_t c;
    if (!s || x < 0 || y < 0 || x >= s->w || y >= s->h) return (uint64_t)-1;
    c = s->px[y * s->w + x];
    for (i = 0; i < 256; i++) if (g->pal[i] == c) return (uint64_t)i;
    return 0;
}
static uint64_t g_drawellipse(qa_ctx *q)
{
    surf_t *s = surf_of_rp(q, A(0));
    int cx = SA(1), cy = SA(2), rx = SA(3), ry = SA(4), i;
    pens_t p;
    rp_pens(q, A(0), &p);
    if (!s || rx < 0 || ry < 0) return 0;
    for (i = 0; i < 360; i++) {
        double a0 = i * 3.14159265358979 / 180, a1 = (i + 1) * 3.14159265358979 / 180;
        line(s, cx + (int)(rx * __builtin_cos(a0)), cy + (int)(ry * __builtin_sin(a0)),
             cx + (int)(rx * __builtin_cos(a1)), cy + (int)(ry * __builtin_sin(a1)), p.cfg);
    }
    return 0;
}

/* Text(rp, string, count) at the pen position, its baseline at cp_y */
static uint64_t g_text(qa_ctx *q)
{
    uint64_t rp = A(0), str = A(1);
    int n = (int)(A(2) & 0xFFFF), sc = rp_scale(q, rp), x = rd16s(q, rp + L->RastPort_cp_x), y = rd16s(q, rp + L->RastPort_cp_y);
    surf_t *s = surf_of_rp(q, rp);
    uint8_t buf[1024];
    pens_t p;
    if (n > (int)sizeof(buf)) n = (int)sizeof(buf);
    if (n > 0) qa_read(q, str, buf, (uint64_t)n);
    rp_pens(q, rp, &p);
    if (s && n > 0) text(s, x, y - (6 * sc + sc - 1), buf, n, sc, p.cfg, p.cbg, (p.mode & 1) != 0);
    qa_wr16(q, rp + L->RastPort_cp_x, (uint16_t)(x + 8 * sc * text_chars(buf, n > 0 ? n : 0)));
    return 0;
}
static uint64_t g_textlength(qa_ctx *q)
{
    uint8_t buf[1024];
    int n = (int)(A(2) & 0xFFFF);
    if (n > (int)sizeof(buf)) n = (int)sizeof(buf);
    if (n > 0) qa_read(q, A(1), buf, (uint64_t)n);
    return (uint64_t)(8 * rp_scale(q, A(0)) * text_chars(buf, n > 0 ? n : 0));
}
/* TextExtent(rp, string, count, struct TextExtent *) */
static uint64_t g_textextent(qa_ctx *q)
{
    uint64_t te = A(3);
    int sc = rp_scale(q, A(0)), w = (int)g_textlength(q);
    if (!te) return 0;
    qa_wr16(q, te + L->TextExtent_te_Width, (uint16_t)w);
    qa_wr16(q, te + L->TextExtent_te_Height, (uint16_t)(8 * sc));
    qa_wr16(q, te + L->TextExtent_te_Extent + L->Rectangle_MinX, 0);
    qa_wr16(q, te + L->TextExtent_te_Extent + L->Rectangle_MinY, (uint16_t)(-(6 * sc + sc - 1)));
    qa_wr16(q, te + L->TextExtent_te_Extent + L->Rectangle_MaxX, (uint16_t)(w - 1));
    qa_wr16(q, te + L->TextExtent_te_Extent + L->Rectangle_MaxY, (uint16_t)(8 * sc - (6 * sc + sc - 1) - 1));
    return 0;
}
/* TextFit(rp, string, count, te, constrainte, strdirection, width, height) */
static uint64_t g_textfit(qa_ctx *q)
{
    int sc = rp_scale(q, A(0)), n = (int)(A(2) & 0xFFFF), wmax = (int)(A(6) & 0xFFFF), k = wmax / (8 * sc);
    uint64_t te = A(3);
    if (k > n) k = n;
    if (te) {
        qa_wr16(q, te + L->TextExtent_te_Width, (uint16_t)(k * 8 * sc));
        qa_wr16(q, te + L->TextExtent_te_Height, (uint16_t)(8 * sc));
    }
    return (uint64_t)k;
}
/* SetRPAttrsA/GetRPAttrsA: RPTAG_Font, APen, BPen, DrMd, OutlinePen, WriteMask, MaxPen */
static uint64_t g_setrpattrs(qa_ctx *q)
{
    uint64_t rp = A(0), t = A(1), d;
    uint32_t tag;
    while (rp && tag_next(q, &t, &tag, &d))
        switch (tag) {
        case 0x80000000u: if (d) { qa_wrptr(q, rp + L->RastPort_Font, d); } break;
        case 0x80000002u: qa_wr8(q, rp + L->RastPort_FgPen, (uint8_t)d); break;
        case 0x80000003u: qa_wr8(q, rp + L->RastPort_BgPen, (uint8_t)d); break;
        case 0x80000004u: qa_wr8(q, rp + L->RastPort_DrawMode, (uint8_t)d); break;
        case 0x80000005u: qa_wr8(q, rp + L->RastPort_AOlPen, (uint8_t)d); break;
        default: break;
        }
    return 0;
}
static uint64_t g_getrpattrs(qa_ctx *q)
{
    uint64_t rp = A(0), t = A(1), d;
    uint32_t tag;
    while (rp && tag_next(q, &t, &tag, &d)) {
        uint64_t v;
        switch (tag) {
        case 0x80000000u: qa_wrptr(q, d, qa_rdptr(q, rp + L->RastPort_Font)); continue;
        case 0x80000002u: v = qa_rd8(q, rp + L->RastPort_FgPen); break;
        case 0x80000003u: v = qa_rd8(q, rp + L->RastPort_BgPen); break;
        case 0x80000004u: v = qa_rd8(q, rp + L->RastPort_DrawMode); break;
        case 0x80000005u: v = qa_rd8(q, rp + L->RastPort_AOlPen); break;
        case 0x80000006u: v = 0xFFFFFFFFu; break;
        case 0x80000007u: v = 256; break;
        default: continue;
        }
        qa_wr32(q, d, (uint32_t)v);
    }
    return 0;
}
static void g_setfont_to(qa_ctx *q, uint64_t rp, uint64_t f)
{
    int ys, xs, bl;
    if (!rp || !f) return;
    ys = qa_rd16(q, f + L->TextFont_tf_YSize); xs = qa_rd16(q, f + L->TextFont_tf_XSize); bl = qa_rd16(q, f + L->TextFont_tf_Baseline);
    qa_wrptr(q, rp + L->RastPort_Font, f);
    qa_wr16(q, rp + L->RastPort_TxHeight, (uint16_t)ys);
    qa_wr16(q, rp + L->RastPort_TxWidth, (uint16_t)xs);
    qa_wr16(q, rp + L->RastPort_TxBaseline, (uint16_t)bl);
}
static uint64_t g_setfont(qa_ctx *q) { g_setfont_to(q, A(0), A(1)); return 0; }
/* OpenFont/OpenDiskFont(TextAttr): the 8x8 glyphs, doubled from YSize 15 */
static uint64_t g_openfont(qa_ctx *q)
{
    uint64_t ta = A(0);
    char name[64] = "topaz.font";
    int ys = 8;
    if (ta) {
        uint64_t n = qa_rdptr(q, ta + L->TextAttr_ta_Name);
        if (n) qa_str(q, n, name, sizeof(name));
        ys = qa_rd16(q, ta + L->TextAttr_ta_YSize);
    }
    return make_font(q, name, ys);
}
static uint64_t g_askfont(qa_ctx *q)
{
    uint64_t rp = A(0), ta = A(1), f = qa_rdptr(q, rp + L->RastPort_Font);
    if (!ta || !f) return 0;
    qa_wrptr(q, ta + L->TextAttr_ta_Name, qa_rdptr(q, f + L->TextFont_tf_Message + L->Message_mn_Node + L->Node_ln_Name));
    qa_wr16(q, ta + L->TextAttr_ta_YSize, qa_rd16(q, f + L->TextFont_tf_YSize));
    return 0;
}
static uint64_t g_setsoftstyle(qa_ctx *q) { qa_wr8(q, A(0) + L->RastPort_AlgoStyle, (uint8_t)(A(1) & A(2))); return A(1) & A(2); }
static uint64_t g_asksoftstyle(qa_ctx *q) { (void)q; return 0x0F; }
static uint64_t g_initrastport(qa_ctx *q) { uint64_t rp = A(0); memset(&rp, rp ? 0 : 0, 0); if (rp) { uint8_t z[256] = {0}; qa_write(q, rp, z, L->RastPort_SIZE); init_rastport(q, rp); } return 0; }
static uint64_t g_initbitmap(qa_ctx *q)
{
    uint64_t bm = A(0);
    int w = (int)(A(2) & 0xFFFF), h = (int)(A(3) & 0xFFFF);
    if (!bm) return 0;
    qa_wr8(q, bm + L->BitMap_Depth, (uint8_t)A(1));
    qa_wr16(q, bm + L->BitMap_BytesPerRow, (uint16_t)(((w + 15) >> 4) << 1));
    qa_wr16(q, bm + L->BitMap_Rows, (uint16_t)h);
    return 0;
}
/* AllocBitMap(w, h, depth, flags, friend): a surface of its own */
static uint64_t g_allocbitmap(qa_ctx *q)
{
    int w = (int)(uint32_t)A(0), h = (int)(uint32_t)A(1);
    uint64_t bm = qa_alloc(q, L->BitMap_SIZE + 64, 1);
    int si;
    if (!bm || w <= 0 || h <= 0 || w > 8192 || h > 8192) return 0;
    si = surf_new(q, w, h, bm);
    if (si < 0) { qa_free(q, bm); return 0; }
    qa_wr16(q, bm + L->BitMap_BytesPerRow, (uint16_t)(w * 4));
    qa_wr16(q, bm + L->BitMap_Rows, (uint16_t)h);
    qa_wr8(q, bm + L->BitMap_Depth, 24);
    return bm;
}
static uint64_t g_freebitmap(qa_ctx *q)
{
    gui_t *g = G(q);
    surf_t *s = surf_of_bm(q, A(0));
    if (s && !s->win) { surf_free(q, (int)(s - g->s)); qa_free(q, A(0)); }
    return 0;
}
/* GetBitMapAttr(bm, attr): BMA_HEIGHT 0, BMA_DEPTH 4, BMA_WIDTH 8, BMA_FLAGS 12 */
static uint64_t g_getbitmapattr(qa_ctx *q)
{
    surf_t *s = surf_of_bm(q, A(0));
    switch ((uint32_t)A(1)) {
    case 0: return s ? (uint64_t)s->h : qa_rd16(q, A(0) + L->BitMap_Rows);
    case 4: return s ? 24 : qa_rd8(q, A(0) + L->BitMap_Depth);
    case 8: return s ? (uint64_t)s->w : (uint64_t)qa_rd16(q, A(0) + L->BitMap_BytesPerRow) * 8;
    case 12: return s ? 0x10 : 0;        /* BMF_STANDARD-less, interleaved no: BMF_DISPLAYABLE-ish */
    }
    return 0;
}
static void blit(surf_t *src, int sx, int sy, surf_t *dst, int dx, int dy, int w, int h)
{
    int x, y;
    if (!src || !dst) return;
    if (src == dst && (dy > sy || (dy == sy && dx > sx))) {
        for (y = h - 1; y >= 0; y--) for (x = w - 1; x >= 0; x--)
            if (sx + x >= 0 && sy + y >= 0 && sx + x < src->w && sy + y < src->h) plot(dst, dx + x, dy + y, src->px[(sy + y) * src->w + sx + x]);
    } else {
        for (y = 0; y < h; y++) for (x = 0; x < w; x++)
            if (sx + x >= 0 && sy + y >= 0 && sx + x < src->w && sy + y < src->h) plot(dst, dx + x, dy + y, src->px[(sy + y) * src->w + sx + x]);
    }
    dst->dirty = 1;
}
/* BltBitMapRastPort(src, sx, sy, destrp, dx, dy, w, h, minterm) */
static uint64_t g_bltbitmaprastport(qa_ctx *q)
{
    blit(surf_of_bm(q, A(0)), SA(1), SA(2), surf_of_rp(q, A(3)), SA(4), SA(5), SA(6), SA(7));
    return 0;
}
/* BltBitMap(src, sx, sy, dst, dx, dy, w, h, minterm, mask, temp) */
static uint64_t g_bltbitmap(qa_ctx *q)
{
    blit(surf_of_bm(q, A(0)), SA(1), SA(2), surf_of_bm(q, A(3)), SA(4), SA(5), SA(6), SA(7));
    return (uint64_t)(int64_t)A(6);
}
/* ClipBlit(srcrp, sx, sy, destrp, dx, dy, w, h, minterm) */
static uint64_t g_clipblit(qa_ctx *q)
{
    blit(surf_of_rp(q, A(0)), SA(1), SA(2), surf_of_rp(q, A(3)), SA(4), SA(5), SA(6), SA(7));
    return 0;
}
/* ScrollRaster(rp, dx, dy, xmin, ymin, xmax, ymax): moves the rectangle by -dx,-dy, clears the rest */
static uint64_t g_scrollraster(qa_ctx *q)
{
    surf_t *s = surf_of_rp(q, A(0));
    int dx = SA(1), dy = SA(2), x0 = SA(3), y0 = SA(4), x1 = SA(5), y1 = SA(6), w = x1 - x0 + 1, h = y1 - y0 + 1;
    uint32_t bg;
    pens_t p;
    if (!s || w <= 0 || h <= 0) return 0;
    rp_pens(q, A(0), &p);
    bg = p.cbg;
    {
        uint32_t *tmp = (uint32_t *)malloc((size_t)w * h * 4);
        int x, y;
        if (!tmp) return 0;
        for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
            int sx = x0 + x + dx, sy = y0 + y + dy;
            tmp[y * w + x] = (sx >= x0 && sx <= x1 && sy >= y0 && sy <= y1 && sx >= 0 && sy >= 0 && sx < s->w && sy < s->h) ? s->px[sy * s->w + sx] : bg;
        }
        for (y = 0; y < h; y++) for (x = 0; x < w; x++) plot(s, x0 + x, y0 + y, tmp[y * w + x]);
        free(tmp);
        s->dirty = 1;
    }
    return 0;
}

/* pens: SetRGB32(vp, n, r, g, b), ObtainBestPenA(cm, r, g, b, tags), ObtainPen(cm, n, r, g, b, flags) */
static uint32_t rgb32(uint64_t r, uint64_t g, uint64_t b) { return (uint32_t)(r >> 24 & 255) << 16 | (uint32_t)(g >> 24 & 255) << 8 | (uint32_t)(b >> 24 & 255); }
static uint64_t g_setrgb32(qa_ctx *q) { G(q)->pal[A(1) & 255] = rgb32(A(2), A(3), A(4)); return 0; }
static uint64_t g_setrgb4(qa_ctx *q)
{
    uint32_t r = (uint32_t)A(2) & 15, gg = (uint32_t)A(3) & 15, b = (uint32_t)A(4) & 15;
    G(q)->pal[A(1) & 255] = (r * 17) << 16 | (gg * 17) << 8 | b * 17;
    return 0;
}
static uint64_t g_getrgb32(qa_ctx *q)
{
    gui_t *g = G(q);
    uint32_t first = (uint32_t)A(1), n = (uint32_t)A(2), i;
    uint64_t t = A(3);
    for (i = 0; i < n && first + i < 256; i++) {
        uint32_t c = g->pal[first + i];
        qa_wr32(q, t + 12 * (uint64_t)i, (c >> 16 & 255) * 0x01010101u);
        qa_wr32(q, t + 12 * (uint64_t)i + 4, (c >> 8 & 255) * 0x01010101u);
        qa_wr32(q, t + 12 * (uint64_t)i + 8, (c & 255) * 0x01010101u);
    }
    return 0;
}
static uint64_t g_loadrgb32(qa_ctx *q)
{
    gui_t *g = G(q);
    uint64_t t = A(1);
    int guard = 0;
    while (t && guard++ < 64) {
        uint32_t n = qa_rd32(q, t) >> 16, first = qa_rd32(q, t) & 0xFFFF, i;
        if (!n) break;
        t += 4;
        for (i = 0; i < n; i++, t += 12) if (first + i < 256) g->pal[first + i] = rgb32(qa_rd32(q, t), qa_rd32(q, t + 4), qa_rd32(q, t + 8));
    }
    return 0;
}
static uint64_t pen_for(qa_ctx *q, uint32_t c)
{
    gui_t *g = G(q);
    int i;
    for (i = 0; i < g->npal; i++) if (g->pal[i] == c) return (uint64_t)i;
    if (g->npal < 256) { g->pal[g->npal] = c; return (uint64_t)g->npal++; }
    return 1;
}
static uint64_t g_obtainbestpen(qa_ctx *q) { return pen_for(q, rgb32(A(1), A(2), A(3))); }
static uint64_t g_obtainpen(qa_ctx *q)
{
    int32_t n = (int32_t)A(1);
    gui_t *g = G(q);
    if (n >= 0 && n < 256) { g->pal[n] = rgb32(A(2), A(3), A(4)); return (uint64_t)n; }
    return pen_for(q, rgb32(A(2), A(3), A(4)));
}
static uint64_t g_findcolor(qa_ctx *q)
{
    gui_t *g = G(q);
    uint32_t c = rgb32(A(1), A(2), A(3));
    int i, best = 0;
    long bd = 1L << 30;
    for (i = 0; i < g->npal; i++) {
        long dr = (long)(g->pal[i] >> 16 & 255) - (c >> 16 & 255), dg = (long)(g->pal[i] >> 8 & 255) - (c >> 8 & 255), db = (long)(g->pal[i] & 255) - (c & 255);
        long d = dr * dr + dg * dg + db * db;
        if (d < bd) { bd = d; best = i; }
    }
    return (uint64_t)best;
}

/* --------------------------------------------------------------- cybergraphics */
/* WritePixelArray(src, srcx, srcy, srcmod, rp, dx, dy, w, h, format): RECTFMT_RGB 0, RGBA 1,
 * ARGB 2, LUT8 3, GREY8 4, RAW 5, RGB16 6.., BGR24 ?, RGBA/ARGB as in cybergraphics.h */
static uint32_t fmt_px(qa_ctx *q, const uint8_t *p, int fmt)
{
    switch (fmt) {
    case 0: return (uint32_t)p[0] << 16 | p[1] << 8 | p[2];                   /* RGB */
    case 1: return (uint32_t)p[0] << 16 | p[1] << 8 | p[2];                   /* RGBA */
    case 2: return (uint32_t)p[1] << 16 | p[2] << 8 | p[3];                   /* ARGB */
    case 3: return G(q)->pal[p[0]];                                            /* LUT8 */
    case 4: return (uint32_t)p[0] * 0x010101u;                                 /* GREY8 */
    case 15: return (uint32_t)p[2] << 16 | p[1] << 8 | p[0];                  /* BGRA */
    case 16: return (uint32_t)p[2] << 16 | p[1] << 8 | p[0];                  /* RAW-ish */
    default: return (uint32_t)p[1] << 16 | p[2] << 8 | p[3];
    }
}
static int fmt_bpp(int fmt) { return fmt == 0 ? 3 : (fmt == 3 || fmt == 4) ? 1 : 4; }
static void wpa(qa_ctx *q, uint64_t src, int sx, int sy, int mod, uint64_t rp, int dx, int dy, int w, int h, int fmt, int alpha)
{
    surf_t *s = surf_of_rp(q, rp);
    int bpp = fmt_bpp(fmt), x, y;
    uint8_t *row;
    if (!s || w <= 0 || h <= 0 || w > 8192) return;
    row = (uint8_t *)malloc((size_t)w * bpp);
    if (!row) return;
    for (y = 0; y < h; y++) {
        qa_read(q, src + (uint64_t)(sy + y) * (uint32_t)mod + (uint64_t)sx * bpp, row, (uint64_t)w * bpp);
        for (x = 0; x < w; x++) {
            const uint8_t *p = row + x * bpp;
            int px = dx + x, py = dy + y;
            uint32_t c = fmt_px(q, p, fmt);
            if (px < 0 || py < 0 || px >= s->w || py >= s->h) continue;
            if (alpha && bpp == 4) {
                uint32_t a = fmt == 1 ? p[3] : p[0], d = s->px[py * s->w + px];
                if (a == 0) continue;
                if (a < 255) {
                    uint32_t r = ((c >> 16 & 255) * a + (d >> 16 & 255) * (255 - a)) / 255;
                    uint32_t gg = ((c >> 8 & 255) * a + (d >> 8 & 255) * (255 - a)) / 255;
                    uint32_t b = ((c & 255) * a + (d & 255) * (255 - a)) / 255;
                    c = r << 16 | gg << 8 | b;
                }
            }
            s->px[py * s->w + px] = c;
        }
    }
    free(row);
    s->dirty = 1;
}
static uint64_t c_writepixelarray(qa_ctx *q)
{
    wpa(q, A(0), (int)(A(1) & 0xFFFF), (int)(A(2) & 0xFFFF), (int)(A(3) & 0xFFFF), A(4), SA(5), SA(6), (int)(A(7) & 0xFFFF), (int)(A(8) & 0xFFFF), (int)(A(9) & 0xFF), 0);
    return (uint64_t)((A(7) & 0xFFFF) * (A(8) & 0xFFFF));
}
/* WritePixelArrayAlpha(src, srcx, srcy, srcmod, rp, dx, dy, w, h, globalalpha): ARGB */
static uint64_t c_writepixelarrayalpha(qa_ctx *q)
{
    wpa(q, A(0), (int)(A(1) & 0xFFFF), (int)(A(2) & 0xFFFF), (int)(A(3) & 0xFFFF), A(4), SA(5), SA(6), (int)(A(7) & 0xFFFF), (int)(A(8) & 0xFFFF), 2, 1);
    return (uint64_t)((A(7) & 0xFFFF) * (A(8) & 0xFFFF));
}
/* FillPixelArray(rp, x, y, w, h, argb) */
static uint64_t c_fillpixelarray(qa_ctx *q)
{
    surf_t *s = surf_of_rp(q, A(0));
    int x = SA(1), y = SA(2), w = (int)(A(3) & 0xFFFF), h = (int)(A(4) & 0xFFFF);
    if (s && w > 0 && h > 0) fill(s, x, y, x + w - 1, y + h - 1, (uint32_t)A(5) & 0xFFFFFF);
    return 0;
}
/* WriteRGBPixel(rp, x, y, argb), ReadRGBPixel(rp, x, y) */
static uint64_t c_writergbpixel(qa_ctx *q) { surf_t *s = surf_of_rp(q, A(0)); if (s) { plot(s, SA(1), SA(2), (uint32_t)A(3) & 0xFFFFFF); s->dirty = 1; } return 0; }
static uint64_t c_readrgbpixel(qa_ctx *q)
{
    surf_t *s = surf_of_rp(q, A(0));
    int x = SA(1), y = SA(2);
    return (s && x >= 0 && y >= 0 && x < s->w && y < s->h) ? (0xFF000000u | s->px[y * s->w + x]) : 0;
}
/* ReadPixelArray(dst, dx, dy, dstmod, rp, sx, sy, w, h, format) */
static uint64_t c_readpixelarray(qa_ctx *q)
{
    surf_t *s = surf_of_rp(q, A(4));
    uint64_t dst = A(0);
    int dx = (int)(A(1) & 0xFFFF), dy = (int)(A(2) & 0xFFFF), mod = (int)(A(3) & 0xFFFF), sx = SA(5), sy = SA(6);
    int w = (int)(A(7) & 0xFFFF), h = (int)(A(8) & 0xFFFF), fmt = (int)(A(9) & 0xFF), bpp = fmt_bpp(fmt), x, y;
    if (!s) return 0;
    for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
        int px = sx + x, py = sy + y;
        uint32_t c = (px >= 0 && py >= 0 && px < s->w && py < s->h) ? s->px[py * s->w + px] : 0;
        uint64_t o = dst + (uint64_t)(dy + y) * (uint32_t)mod + (uint64_t)(dx + x) * bpp;
        uint8_t b[4];
        if (fmt == 0) { b[0] = c >> 16; b[1] = c >> 8; b[2] = c; }
        else if (fmt == 1) { b[0] = c >> 16; b[1] = c >> 8; b[2] = c; b[3] = 255; }
        else if (fmt == 3 || fmt == 4) b[0] = (uint8_t)(((c >> 16 & 255) + (c >> 8 & 255) + (c & 255)) / 3);
        else { b[0] = 255; b[1] = c >> 16; b[2] = c >> 8; b[3] = c; }
        qa_write(q, o, b, (uint64_t)bpp);
    }
    return (uint64_t)(w * h);
}
/* GetCyberMapAttr(bm, attr): LBMI/CYBRMATTR_XMOD 0x80000001, BPPIX 2, DISPADR 3, PIXFMT 4, WIDTH 5,
 * HEIGHT 6, DEPTH 7, ISCYBERGFX 8, ISLINEARMEM 9 */
static uint64_t c_getcybermapattr(qa_ctx *q)
{
    surf_t *s = surf_of_bm(q, A(0));
    switch ((uint32_t)A(1)) {
    case 0x80000001u: return s ? (uint64_t)s->w * 4 : 0;
    case 0x80000002u: return 4;
    case 0x80000004u: return 9;                         /* PIXFMT_ARGB32 */
    case 0x80000005u: return s ? (uint64_t)s->w : 0;
    case 0x80000006u: return s ? (uint64_t)s->h : 0;
    case 0x80000007u: return 24;
    case 0x80000008u: return 1;
    }
    return 0;
}
static uint64_t c_getcyberidattr(qa_ctx *q)
{
    gui_t *g = G(q);
    switch ((uint32_t)A(0)) {
    case 0x80000001u: return 9;          /* CYBRIDATTR_PIXFMT */
    case 0x80000002u: return (uint64_t)g->scr_w;
    case 0x80000003u: return (uint64_t)g->scr_h;
    case 0x80000004u: return 24;
    case 0x80000005u: return 4;
    }
    return 0;
}
static uint64_t c_iscybermodeid(qa_ctx *q) { (void)q; return 1; }
/* BestModeIDA(tags): one mode, the host screen's (a CyberGraphX-style ID; OpenScreen takes any) */
static uint64_t g_bestmodeid(qa_ctx *q) { (void)q; return 0x50001000u; }

/* --------------------------------------------------------------- timer-free helpers */
static uint64_t i_currenttime(qa_ctx *q)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    if (A(0)) qa_wr32(q, A(0), (uint32_t)(ts.tv_sec - 252460800));
    if (A(1)) qa_wr32(q, A(1), (uint32_t)(ts.tv_nsec / 1000));
    return 0;
}
static uint64_t i_displaybeep(qa_ctx *q) { (void)q; return 0; }
static uint64_t i_refreshwindowframe(qa_ctx *q) { gwin_t *w = win_of(q, A(0)); if (w) draw_frame(q, w); return 0; }
static uint64_t i_beginrefresh(qa_ctx *q) { (void)q; return 1; }
static uint64_t i_windowlimits(qa_ctx *q)
{
    gwin_t *w = win_of(q, A(0));
    if (!w) return 0;
    if (A(1) & 0xFFFF) qa_wr16(q, w->win + L->Window_MinWidth, (uint16_t)A(1));
    if (A(2) & 0xFFFF) qa_wr16(q, w->win + L->Window_MinHeight, (uint16_t)A(2));
    if (A(3) & 0xFFFF) qa_wr16(q, w->win + L->Window_MaxWidth, (uint16_t)A(3));
    if (A(4) & 0xFFFF) qa_wr16(q, w->win + L->Window_MaxHeight, (uint16_t)A(4));
    return 1;
}

/* EasyRequestArgs(win, easystruct, idcmp_ptr, args): the text formatted here (RawDoFmt); in QRX
 * OS One 64 a native requester, on Linux the text on stderr and the rightmost gadget (0) */
static uint64_t i_easyrequestargs(qa_ctx *q)
{
    uint64_t es = A(1), args = A(3), end;
    char title[128] = "", fmt[1024] = "", body[2048] = "", gads[256] = "OK";
    if (!es) return 0;
    if (qa_rdptr(q, es + L->EasyStruct_es_Title)) qa_str(q, qa_rdptr(q, es + L->EasyStruct_es_Title), title, sizeof(title));
    if (qa_rdptr(q, es + L->EasyStruct_es_TextFormat)) qa_str(q, qa_rdptr(q, es + L->EasyStruct_es_TextFormat), fmt, sizeof(fmt));
    if (qa_rdptr(q, es + L->EasyStruct_es_GadgetFormat)) qa_str(q, qa_rdptr(q, es + L->EasyStruct_es_GadgetFormat), gads, sizeof(gads));
    qa_rawdofmt(q, fmt, args, body, sizeof(body), &end);
#ifdef __AROS__
    {
        struct EasyStruct nes = { sizeof(struct EasyStruct), 0, (CONST_STRPTR)title, (CONST_STRPTR)"%s", (CONST_STRPTR)gads };
        gwin_t *w = win_of(q, A(0));
        return (uint64_t)EasyRequest(w ? w->nw : NULL, &nes, NULL, (IPTR)body);
    }
#else
    qa_log(q, "requester \"%s\": %s [%s]", title, body, gads);
    return 0;
#endif
}


/* -------------------------------------------------------------------- icon
 * GetDiskObject reads the .info file (the classic format, big endian): type, default tool, tool
 * types, stack, position. The images are not converted: a program gets the icon's data, not its
 * look. The DiskObject and its strings are one block in the program's memory. */
static uint32_t be32p(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint16_t be16p(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }

static uint64_t icon_build(qa_ctx *q, int type, const char *tool, char **tt, int ntt, uint32_t stack,
                           int32_t x, int32_t y, uint16_t w, uint16_t h)
{
    uint64_t size = L->DiskObject_SIZE + (uint64_t)(ntt + 1) * q->psize, d, arr, sp;
    int i;
    size += tool ? strlen(tool) + 1 : 0;
    for (i = 0; i < ntt; i++) size += strlen(tt[i]) + 1;
    d = qa_alloc(q, size, 1);
    if (!d) return 0;
    qa_wr16(q, d + L->DiskObject_do_Magic, 0xE310);
    qa_wr16(q, d + L->DiskObject_do_Version, 1);
    qa_wr16(q, d + L->DiskObject_do_Gadget + L->Gadget_Width, w);
    qa_wr16(q, d + L->DiskObject_do_Gadget + L->Gadget_Height, h);
    qa_wr8(q, d + L->DiskObject_do_Type, (uint8_t)type);
    qa_wr32(q, d + L->DiskObject_do_CurrentX, (uint32_t)x);
    qa_wr32(q, d + L->DiskObject_do_CurrentY, (uint32_t)y);
    qa_wr32(q, d + L->DiskObject_do_StackSize, stack);
    arr = d + L->DiskObject_SIZE;
    sp = arr + (uint64_t)(ntt + 1) * q->psize;
    if (tool) {
        qa_write(q, sp, tool, strlen(tool) + 1);
        qa_wrptr(q, d + L->DiskObject_do_DefaultTool, sp);
        sp += strlen(tool) + 1;
    }
    for (i = 0; i < ntt; i++) {
        qa_write(q, sp, tt[i], strlen(tt[i]) + 1);
        qa_wrptr(q, arr + (uint64_t)i * q->psize, sp);
        sp += strlen(tt[i]) + 1;
    }
    qa_wrptr(q, d + L->DiskObject_do_ToolTypes, arr);
    return d;
}

/* the string at *p (ULONG length, then the bytes), or NULL */
static char *icon_str(const uint8_t *b, size_t n, size_t *p)
{
    uint32_t len;
    char *s;
    if (*p + 4 > n) return NULL;
    len = be32p(b + *p);
    *p += 4;
    if (len > 65536 || *p + len > n) return NULL;
    s = (char *)calloc(1, len + 1);
    if (s) memcpy(s, b + *p, len);
    *p += len;
    return s;
}
static size_t icon_skip_image(const uint8_t *b, size_t n, size_t p)
{
    uint16_t w, h, depth;
    if (p + 20 > n) return n;
    w = be16p(b + p + 4); h = be16p(b + p + 6); depth = be16p(b + p + 8);
    p += 20;
    return p + (size_t)((w + 15) / 16) * 2 * h * depth;
}

static uint64_t icon_read(qa_ctx *q, const char *name)
{
    char path[QA_PATH + 8], host[QA_PATH * 2], *tool = NULL, *tt[256];
    uint8_t *b;
    size_t n, p;
    long len;
    FILE *f;
    int ntt = 0, i;
    uint32_t ttp, toolp, ddp, gr, sr;
    uint64_t d;
    snprintf(path, sizeof(path), "%s.info", name);
    if (!qa_host_path(q, path, host, sizeof(host)) || !(f = fopen(host, "rb"))) return 0;
    fseek(f, 0, SEEK_END);
    len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len < 78 || len > (1 << 22) || !(b = (uint8_t *)malloc((size_t)len))) { fclose(f); return 0; }
    n = fread(b, 1, (size_t)len, f);
    fclose(f);
    if (n > 33 && !memcmp(b, "\x89PNG\r\n\x1a\n", 8)) {
        /* an AROS/OS4 PNG icon: the icon's attributes are tags in its "icOn" chunk */
        uint32_t type = 3, stack = 4096, w = be32p(b + 16), h = be32p(b + 20);
        int32_t x = (int32_t)0x80000000, y = (int32_t)0x80000000;
        p = 8;
        while (p + 12 <= n) {
            uint32_t cl = be32p(b + p);
            size_t e, k;
            if (cl > n - p - 12) break;
            if (!memcmp(b + p + 4, "icOn", 4))
                for (k = p + 8, e = p + 8 + cl; k + 4 <= e;) {
                    uint32_t tag = be32p(b + k);
                    k += 4;
                    if (tag == 0x80001008 || tag == 0x8000100a || tag == 0x8000100b) {   /* strings */
                        size_t z = k;
                        while (z < e && b[z]) z++;
                        if (z >= e) break;
                        if (tag == 0x8000100a && !tool) tool = strdup((const char *)b + k);
                        if (tag == 0x8000100b && ntt < 256) tt[ntt++] = strdup((const char *)b + k);
                        k = z + 1;
                    } else {
                        uint32_t v;
                        if (k + 4 > e) break;
                        v = be32p(b + k);
                        k += 4;
                        if (tag == 0x8000100f) type = v;
                        else if (tag == 0x80001009) stack = v;
                        else if (tag == 0x80001001) x = (int32_t)v;
                        else if (tag == 0x80001002) y = (int32_t)v;
                    }
                }
            p += 12 + cl;
        }
        d = icon_build(q, (int)type, tool, tt, ntt, stack, x, y, (uint16_t)w, (uint16_t)h);
        free(tool);
        for (i = 0; i < ntt; i++) free(tt[i]);
        free(b);
        return d;
    }
    if (n < 78 || be16p(b) != 0xE310) { free(b); return 0; }
    gr = be32p(b + 4 + 18); sr = be32p(b + 4 + 22);
    toolp = be32p(b + 50); ttp = be32p(b + 54); ddp = be32p(b + 66);
    p = 78;
    if (ddp) p += 56;
    if (gr) p = icon_skip_image(b, n, p);
    if (sr) p = icon_skip_image(b, n, p);
    if (toolp) tool = icon_str(b, n, &p);
    if (ttp && p + 4 <= n) {
        uint32_t cnt = be32p(b + p) / 4;
        p += 4;
        for (i = 0; cnt && i < (int)cnt - 1 && ntt < 256; i++) {
            char *s = icon_str(b, n, &p);
            if (!s) break;
            tt[ntt++] = s;
        }
    }
    d = icon_build(q, b[48], tool, tt, ntt, be32p(b + 74), (int32_t)be32p(b + 58), (int32_t)be32p(b + 62),
                   be16p(b + 4 + 8), be16p(b + 4 + 10));
    free(tool);
    for (i = 0; i < ntt; i++) free(tt[i]);
    free(b);
    return d;
}

static uint64_t ic_getdiskobject(qa_ctx *q)
{
    char name[QA_PATH];
    if (!A(0)) return 0;
    qa_str(q, A(0), name, sizeof(name));
    return icon_read(q, name);
}
static uint64_t icon_default(qa_ctx *q, uint32_t type)
{
    return icon_build(q, type ? (int)type : 3 /* WBTOOL */, NULL, NULL, 0, 4096, (int32_t)0x80000000, (int32_t)0x80000000, 32, 32);
}
static uint64_t ic_getdefdiskobject(qa_ctx *q) { return icon_default(q, (uint32_t)A(0)); }
static uint64_t ic_getdiskobjectnew(qa_ctx *q)
{
    uint64_t d = ic_getdiskobject(q);
    return d ? d : icon_default(q, 3);
}
static uint64_t ic_freediskobject(qa_ctx *q) { if (A(0)) qa_free(q, A(0)); return 0; }

/* the value of NAME=value in a tool type array (NAME alone: an empty value) */
static uint64_t ic_findtooltype(qa_ctx *q)
{
    char want[128], s[512];
    uint64_t arr = A(0), e;
    size_t wl;
    int i;
    if (!arr || !A(1)) return 0;
    qa_str(q, A(1), want, sizeof(want));
    wl = strlen(want);
    for (i = 0; i < 1024 && (e = qa_rdptr(q, arr + (uint64_t)i * q->psize)) != 0; i++) {
        qa_str(q, e, s, sizeof(s));
        if (strncasecmp(s, want, wl)) continue;
        if (s[wl] == '=') return e + wl + 1;
        if (!s[wl]) return e + wl;
    }
    return 0;
}
/* is value one of the |-separated words of typeString */
static uint64_t ic_matchtoolvalue(qa_ctx *q)
{
    char t[512], v[128], *w, *save = NULL;
    if (!A(0) || !A(1)) return 0;
    qa_str(q, A(0), t, sizeof(t));
    qa_str(q, A(1), v, sizeof(v));
    for (w = strtok_r(t, "|", &save); w; w = strtok_r(NULL, "|", &save))
        if (!strcasecmp(w, v)) return 1;
    return 0;
}

/* QRX OS One 64: RastPorts, fonts and pens that stand for native ones. A custom MUI class of the
 * program draws into Zune's window: its _rp(obj) is a guest RastPort registered here, and the
 * drawing calls on it go to a copy of the native RastPort, the guest pens as their RGB colours. */
#define MAXNRP 32
#define MAXNF 32
#ifdef __AROS__
#include <graphics/rpattr.h>
static struct { uint64_t g; struct RastPort *n; } nrp[MAXNRP];
static struct { uint64_t g; struct TextFont *n; } nfont[MAXNF];
static struct RastPort nrp_tmp;

uint64_t qa_gui_native_font(qa_ctx *q, void *tf)
{
    struct TextFont *f = (struct TextFont *)tf;
    uint64_t g;
    int i, k = -1;
    if (!f) return G(q)->font;
    for (i = 0; i < MAXNF; i++) { if (nfont[i].n == f) return nfont[i].g; if (k < 0 && !nfont[i].n) k = i; }
    g = make_font(q, f->tf_Message.mn_Node.ln_Name ? (const char *)f->tf_Message.mn_Node.ln_Name : "topaz.font", f->tf_YSize);
    if (!g) return G(q)->font;
    qa_wr16(q, g + L->TextFont_tf_YSize, f->tf_YSize);
    qa_wr16(q, g + L->TextFont_tf_XSize, f->tf_XSize);
    qa_wr16(q, g + L->TextFont_tf_Baseline, f->tf_Baseline);
    qa_wr8(q, g + L->TextFont_tf_Style, f->tf_Style);
    qa_wr8(q, g + L->TextFont_tf_Flags, f->tf_Flags);
    if (k >= 0) { nfont[k].n = f; nfont[k].g = g; }
    return g;
}
static struct TextFont *nfont_of(uint64_t g)
{
    int i;
    for (i = 0; g && i < MAXNF; i++) if (nfont[i].g == g) return nfont[i].n;
    return NULL;
}
uint64_t qa_gui_native_rp(qa_ctx *q, void *rp)
{
    struct RastPort *n = (struct RastPort *)rp;
    uint64_t g;
    int i, k = -1;
    if (!n) return 0;
    for (i = 0; i < MAXNRP; i++) { if (nrp[i].n == n) return nrp[i].g; if (k < 0 && !nrp[i].n) k = i; }
    if (k < 0) k = 0;                          /* the oldest goes */
    g = nrp[k].g ? nrp[k].g : qa_alloc(q, L->RastPort_SIZE, 1);
    if (!g) return 0;
    init_rastport(q, g);
    g_setfont_to(q, g, qa_gui_native_font(q, n->Font));
    nrp[k].n = n; nrp[k].g = g;
    return g;
}
void qa_gui_native_rp_gone(void *rp)
{
    int i;
    for (i = 0; i < MAXNRP; i++) if (nrp[i].n == (struct RastPort *)rp) nrp[i].n = NULL;
}
/* a native pen (Zune's mri_Pens) as a guest pen of the same colour */
uint64_t qa_gui_native_pen(qa_ctx *q, uint32_t pen)
{
    struct Screen *scr = LockPubScreen(NULL);
    ULONG rgb[3] = { 0, 0, 0 };
    if (!scr) return 1;
    GetRGB32(scr->ViewPort.ColorMap, pen, 1, rgb);
    UnlockPubScreen(NULL, scr);
    return pen_for(q, rgb32(rgb[0], rgb[1], rgb[2]));
}
/* the native RastPort behind a guest one, set up with its pens, mode, font and position */
static struct RastPort *nrp_begin(qa_ctx *q, uint64_t rp)
{
    gui_t *g = G(q);
    struct RastPort *r = &nrp_tmp;
    struct TextFont *f;
    int i;
    for (i = 0; rp && i < MAXNRP; i++) if (nrp[i].g == rp && nrp[i].n) break;
    if (!rp || i == MAXNRP) return NULL;
    *r = *nrp[i].n;
    SetDrMd(r, qa_rd8(q, rp + L->RastPort_DrawMode) & 7);
    SetRPAttrs(r, RPTAG_FgColor, (IPTR)(0xFF000000u | g->pal[qa_rd8(q, rp + L->RastPort_FgPen)]),
                  RPTAG_BgColor, (IPTR)(0xFF000000u | g->pal[qa_rd8(q, rp + L->RastPort_BgPen)]), TAG_DONE);
    if ((f = nfont_of(qa_rdptr(q, rp + L->RastPort_Font))) != NULL) SetFont(r, f);
    Move(r, (WORD)rd16s(q, rp + L->RastPort_cp_x), (WORD)rd16s(q, rp + L->RastPort_cp_y));
    return r;
}
static void nrp_end(qa_ctx *q, uint64_t rp, struct RastPort *r)
{
    qa_wr16(q, rp + L->RastPort_cp_x, (uint16_t)r->cp_x);
    qa_wr16(q, rp + L->RastPort_cp_y, (uint16_t)r->cp_y);
}
static int nrp_str(qa_ctx *q, uint64_t s, int n, char *buf, int max)
{
    if (n > max) n = max;
    if (n > 0) qa_read(q, s, buf, (uint64_t)n);
    return n > 0 ? n : 0;
}
#define NRP(rp) struct RastPort *r = nrp_begin(q, (rp)); if (r)
static uint64_t n_draw(qa_ctx *q) { NRP(A(0)) { Draw(r, SA(1), SA(2)); nrp_end(q, A(0), r); return 0; } return g_draw(q); }
static uint64_t n_rectfill(qa_ctx *q) { NRP(A(0)) { if (SA(1) <= SA(3) && SA(2) <= SA(4)) RectFill(r, SA(1), SA(2), SA(3), SA(4)); return 0; } return g_rectfill(q); }
static uint64_t n_eraserect(qa_ctx *q) { NRP(A(0)) { if (SA(1) <= SA(3) && SA(2) <= SA(4)) EraseRect(r, SA(1), SA(2), SA(3), SA(4)); return 0; } return g_eraserect(q); }
static uint64_t n_writepixel(qa_ctx *q) { NRP(A(0)) { WritePixel(r, SA(1), SA(2)); return 0; } return g_writepixel(q); }
static uint64_t n_drawellipse(qa_ctx *q) { NRP(A(0)) { DrawEllipse(r, SA(1), SA(2), SA(3), SA(4)); return 0; } return g_drawellipse(q); }
static uint64_t n_scrollraster(qa_ctx *q) { NRP(A(0)) { ScrollRaster(r, SA(1), SA(2), SA(3), SA(4), SA(5), SA(6)); return 0; } return g_scrollraster(q); }
static uint64_t n_readpixel(qa_ctx *q)
{
    NRP(A(0)) { ULONG c = ReadRGBPixel(r, SA(1), SA(2)); return pen_for(q, c & 0xFFFFFF); }
    return g_readpixel(q);
}
static uint64_t n_polydraw(qa_ctx *q)
{
    NRP(A(0)) {
        int n = (int)(int32_t)A(1), i;
        for (i = 0; i < n && i < 65536; i++) Draw(r, rd16s(q, A(2) + 4 * (uint64_t)i), rd16s(q, A(2) + 4 * (uint64_t)i + 2));
        nrp_end(q, A(0), r);
        return 0;
    }
    return g_polydraw(q);
}
static uint64_t n_text(qa_ctx *q)
{
    char buf[1024];
    NRP(A(0)) { int n = nrp_str(q, A(1), (int)(A(2) & 0xFFFF), buf, sizeof(buf)); if (n) Text(r, buf, n); nrp_end(q, A(0), r); return 0; }
    return g_text(q);
}
static uint64_t n_textlength(qa_ctx *q)
{
    char buf[1024];
    NRP(A(0)) { int n = nrp_str(q, A(1), (int)(A(2) & 0xFFFF), buf, sizeof(buf)); return n ? TextLength(r, buf, n) : 0; }
    return g_textlength(q);
}
static uint64_t n_textextent(qa_ctx *q)
{
    char buf[1024];
    uint64_t te = A(3);
    NRP(A(0)) {
        struct TextExtent e;
        int n = nrp_str(q, A(1), (int)(A(2) & 0xFFFF), buf, sizeof(buf));
        memset(&e, 0, sizeof(e));
        TextExtent(r, buf, n, &e);
        if (te) {
            qa_wr16(q, te + L->TextExtent_te_Width, (uint16_t)e.te_Width);
            qa_wr16(q, te + L->TextExtent_te_Height, (uint16_t)e.te_Height);
            qa_wr16(q, te + L->TextExtent_te_Extent + L->Rectangle_MinX, (uint16_t)e.te_Extent.MinX);
            qa_wr16(q, te + L->TextExtent_te_Extent + L->Rectangle_MinY, (uint16_t)e.te_Extent.MinY);
            qa_wr16(q, te + L->TextExtent_te_Extent + L->Rectangle_MaxX, (uint16_t)e.te_Extent.MaxX);
            qa_wr16(q, te + L->TextExtent_te_Extent + L->Rectangle_MaxY, (uint16_t)e.te_Extent.MaxY);
        }
        return 0;
    }
    return g_textextent(q);
}
static uint64_t n_textfit(qa_ctx *q)
{
    char buf[1024];
    NRP(A(0)) {
        int n = nrp_str(q, A(1), (int)(A(2) & 0xFFFF), buf, sizeof(buf)), k = 0, wmax = (int)(A(6) & 0xFFFF);
        while (k < n && TextLength(r, buf, k + 1) <= wmax) k++;
        if (A(3)) {
            qa_wr16(q, A(3) + L->TextExtent_te_Width, (uint16_t)(k ? TextLength(r, buf, k) : 0));
            qa_wr16(q, A(3) + L->TextExtent_te_Height, (uint16_t)r->TxHeight);
        }
        return (uint64_t)k;
    }
    return g_textfit(q);
}
/* BltBitMapRastPort from one of the program's bitmaps into a native RastPort */
static uint64_t n_bltbitmaprastport(qa_ctx *q)
{
    NRP(A(3)) {
        surf_t *s = surf_of_bm(q, A(0));
        int sx = SA(1), sy = SA(2), w = SA(6), h = SA(7);
        if (s && w > 0 && h > 0 && sx >= 0 && sy >= 0 && sx + w <= s->w && sy + h <= s->h)
            WritePixelArray(s->px, sx, sy, s->w * 4, r, SA(4), SA(5), w, h, RECTFMT_BGRA32);
        return 0;
    }
    return g_bltbitmaprastport(q);
}
static uint64_t n_writepixelarray(qa_ctx *q)
{
    NRP(A(4)) {
        int sx = (int)(A(1) & 0xFFFF), sy = (int)(A(2) & 0xFFFF), mod = (int)(A(3) & 0xFFFF);
        int w = (int)(A(7) & 0xFFFF), h = (int)(A(8) & 0xFFFF), fmt = (int)(A(9) & 0xFF), bpp = fmt_bpp(fmt), x, y;
        uint32_t *px;
        uint8_t *row;
        if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return 0;
        px = (uint32_t *)malloc((size_t)w * h * 4);
        row = (uint8_t *)malloc((size_t)w * bpp);
        if (px && row)
            for (y = 0; y < h; y++) {
                qa_read(q, A(0) + (uint64_t)(sy + y) * (uint32_t)mod + (uint64_t)sx * bpp, row, (uint64_t)w * bpp);
                for (x = 0; x < w; x++) px[y * w + x] = fmt_px(q, row + x * bpp, fmt);
            }
        if (px && row) WritePixelArray(px, 0, 0, w * 4, r, SA(5), SA(6), w, h, RECTFMT_BGRA32);
        free(px); free(row);
        return (uint64_t)w * h;
    }
    return c_writepixelarray(q);
}
static uint64_t n_fillpixelarray(qa_ctx *q)
{
    NRP(A(0)) { FillPixelArray(r, SA(1), SA(2), (UWORD)A(3), (UWORD)A(4), (ULONG)A(5)); return 0; }
    return c_fillpixelarray(q);
}
static uint64_t n_writergbpixel(qa_ctx *q)
{
    NRP(A(0)) { WriteRGBPixel(r, SA(1), SA(2), (ULONG)A(3)); return 0; }
    return c_writergbpixel(q);
}
#undef NRP
#else
uint64_t qa_gui_native_font(qa_ctx *q, void *tf) { (void)tf; return G(q)->font; }
uint64_t qa_gui_native_rp(qa_ctx *q, void *rp) { (void)q; (void)rp; return 0; }
void qa_gui_native_rp_gone(void *rp) { (void)rp; }
uint64_t qa_gui_native_pen(qa_ctx *q, uint32_t pen) { (void)q; return pen; }
#define n_draw g_draw
#define n_rectfill g_rectfill
#define n_eraserect g_eraserect
#define n_writepixel g_writepixel
#define n_drawellipse g_drawellipse
#define n_scrollraster g_scrollraster
#define n_readpixel g_readpixel
#define n_polydraw g_polydraw
#define n_text g_text
#define n_textlength g_textlength
#define n_textextent g_textextent
#define n_textfit g_textfit
#define n_bltbitmaprastport g_bltbitmaprastport
#define n_writepixelarray c_writepixelarray
#define n_fillpixelarray c_fillpixelarray
#define n_writergbpixel c_writergbpixel
#endif
uint64_t qa_gui_screen(qa_ctx *q) { return G(q)->screen; }
uint64_t qa_gui_dri(qa_ctx *q) { return G(q)->dri; }
#ifdef __AROS__
uint64_t qa_gui_native_win(qa_ctx *q, void *w) { fw_sync(q); return fw_guest(q, (struct Window *)w); }
#else
uint64_t qa_gui_native_win(qa_ctx *q, void *w) { (void)q; (void)w; return 0; }
#endif

/* --------------------------------------------------------------- gadtools
 * GadTools in software: CreateGadgetA makes a guest struct Gadget (with a StringInfo for STRING and
 * INTEGER) and keeps the gadget's state here. The gadgets are drawn into the window's surface;
 * clicks and keys on them turn into IDCMP_GADGETUP/GADGETDOWN (IAddress = the gadget) as GadTools
 * sends them. Menus are made (CreateMenusA) but not shown. */
#define IDCMP_GADGETDOWN 0x20
#define IDCMP_GADGETUP 0x40
#define GTB 0x80080000u
enum { GT_GENERIC, GT_BUTTON, GT_CHECKBOX, GT_INTEGER, GT_LISTVIEW, GT_MX, GT_NUMBER, GT_CYCLE, GT_PALETTE,
       GT_SCROLLER, GT_10, GT_SLIDER, GT_STRING, GT_TEXT };
typedef struct gtg {
    uint64_t g, win, labels, si, buf, textp, fmt;
    int kind, x, y, w, h, id, place, under, border, disabled, ctx;
    int checked, active, num, level, min, max, top, total, visible, sel, showsel, itemh, spacing, readonly;
    int pressed, editing, cur, maxchars, nlabels;
    char str[512], label[128], text[256];
} gtg_t;
#define MAXGT 512
static gtg_t *gts[MAXGT];
static gtg_t *gt_of(uint64_t g) { int i; if (g) for (i = 0; i < MAXGT; i++) if (gts[i] && gts[i]->g == g) return gts[i]; return NULL; }
static int gt_fonth(void) { return 8; }
static int gt_tlen(const char *s) { return 8 * text_chars((const uint8_t *)s, (int)strlen(s)); }
static void gt_text(surf_t *s, int x, int y, const char *str, uint32_t c) { text(s, x, y, (const uint8_t *)str, (int)strlen(str), 1, c, 0, 0); }
/* a label without its underscore; *ux = the underlined character's x offset or -1 */
static void gt_strip(const char *in, int under, char *out, int n, int *ux)
{
    int i = 0, k = 0;
    *ux = -1;
    for (; in[i] && k < n - 1; i++) {
        if (under && (uint8_t)in[i] == under && in[i + 1]) { *ux = k; continue; }
        out[k++] = in[i];
    }
    out[k] = 0;
}
static void bevel(surf_t *s, int x, int y, int w, int h, uint32_t hi, uint32_t lo)
{
    if (w < 2 || h < 2) return;
    line(s, x, y, x + w - 1, y, hi); line(s, x, y, x, y + h - 1, hi);
    line(s, x + 1, y + h - 1, x + w - 1, y + h - 1, lo); line(s, x + w - 1, y + 1, x + w - 1, y + h - 1, lo);
}
static uint64_t gt_label_at(qa_ctx *q, gtg_t *t, int i)
{
    if (!t->labels || i < 0 || i >= t->nlabels) return 0;
    return qa_rdptr(q, t->labels + (uint64_t)i * q->psize);
}
static int gt_count(qa_ctx *q, uint64_t arr)
{
    int n = 0;
    if (arr) while (n < 256 && qa_rdptr(q, arr + (uint64_t)n * q->psize)) n++;
    return n;
}
/* the listview's List: the n-th node's name */
static int lv_count(qa_ctx *q, uint64_t list)
{
    uint64_t n;
    int k = 0;
    if (!list || list == ~(uint64_t)0 || (q->psize == 4 && list == 0xFFFFFFFFu)) return 0;
    for (n = qa_rdptr(q, list + L->List_lh_Head); n && qa_rdptr(q, n + L->Node_ln_Succ) && k < 100000; n = qa_rdptr(q, n + L->Node_ln_Succ)) k++;
    return k;
}
static uint64_t lv_node(qa_ctx *q, uint64_t list, int i)
{
    uint64_t n;
    int k = 0;
    if (!lv_count(q, list)) return 0;
    for (n = qa_rdptr(q, list + L->List_lh_Head); n && qa_rdptr(q, n + L->Node_ln_Succ); n = qa_rdptr(q, n + L->Node_ln_Succ))
        if (k++ == i) return n;
    return 0;
}
static void gt_fmt(char *out, int n, const char *fmt, long v)
{
    char f[32];
    int k = 0, o = 0;
    const char *p = fmt;
    while (*p && o < n - 1) {
        if (*p != '%') { out[o++] = *p++; continue; }
        if (p[1] == '%') { out[o++] = '%'; p += 2; continue; }
        k = 0; f[k++] = *p++;
        while (*p && strchr("-+ 0#123456789", *p) && k < 20) f[k++] = *p++;
        while (*p == 'l' || *p == 'h') p++;
        if (*p && strchr("dioux", *p)) { f[k++] = 'l'; f[k++] = *p++; f[k] = 0; o += snprintf(out + o, (size_t)(n - o), f, v); }
        else if (*p) p++;
        if (o > n - 1) o = n - 1;
    }
    out[o] = 0;
}
static void gt_si_write(qa_ctx *q, gtg_t *t)
{
    uint64_t si = t->si;
    int len = (int)strlen(t->str), P = (int)q->psize;
    if (!si) return;
    if (t->buf) { qa_write(q, t->buf, t->str, (uint64_t)len + 1); }
    if (t->cur > len) t->cur = len;
    qa_wr16(q, si + 2 * P + 0, (uint16_t)t->cur);          /* BufferPos */
    qa_wr16(q, si + 2 * P + 2, (uint16_t)t->maxchars);     /* MaxChars */
    qa_wr16(q, si + 2 * P + 8, (uint16_t)len);             /* NumChars */
    qa_wr32(q, si + 3 * P + 16, (uint32_t)(int32_t)strtol(t->str, NULL, 10));   /* LongInt */
}
static void gt_draw(qa_ctx *q, gtg_t *t)
{
    gui_t *g = G(q);
    gwin_t *w = win_of(q, t->win);
    surf_t *s;
    uint32_t bg = g->pal[0], tx = g->pal[1], hi = g->pal[2], lo = g->pal[1], fi = g->pal[3];
    int x = t->x, y = t->y, W = t->w, H = t->h, fh = gt_fonth(), ux, i;
    char lab[160], b[300];
    if (!w || t->ctx || t->kind == GT_GENERIC) return;
    s = &g->s[w->surf];
    /* the label */
    if (t->label[0] && t->kind != GT_BUTTON) {
        int lw, lx, ly, pl = t->place;
        gt_strip(t->label, t->under, lab, sizeof(lab), &ux);
        lw = gt_tlen(lab);
        if (!(pl & 0x1F)) pl = 1;
        if (t->kind == GT_MX) { lx = 0; ly = 0; }
        if (pl & 2) { lx = x + W + 4; ly = y + (H - fh) / 2; }
        else if (pl & 4) { lx = x + (W - lw) / 2; ly = y - fh - 2; }
        else if (pl & 8) { lx = x + (W - lw) / 2; ly = y + H + 2; }
        else if (pl & 0x10) { lx = x + (W - lw) / 2; ly = y + (H - fh) / 2; }
        else { lx = x - lw - 4; ly = y + (H - fh) / 2; }
        if (t->kind != GT_MX) {
            fill(s, lx, ly, lx + lw - 1, ly + fh - 1, bg);
            gt_text(s, lx, ly, lab, tx);
            if (ux >= 0) line(s, lx + 8 * ux, ly + fh, lx + 8 * ux + 6, ly + fh, tx);
        }
    }
    switch (t->kind) {
    case GT_BUTTON:
        fill(s, x, y, x + W - 1, y + H - 1, t->pressed ? fi : bg);
        if (t->pressed) bevel(s, x, y, W, H, lo, hi); else bevel(s, x, y, W, H, hi, lo);
        gt_strip(t->label, t->under, lab, sizeof(lab), &ux);
        { int lx = x + (W - gt_tlen(lab)) / 2, ly = y + (H - fh) / 2;
          gt_text(s, lx, ly, lab, t->disabled ? lo : tx);
          if (ux >= 0) line(s, lx + 8 * ux, ly + fh, lx + 8 * ux + 6, ly + fh, tx); }
        break;
    case GT_CHECKBOX:
        fill(s, x, y, x + W - 1, y + H - 1, bg);
        bevel(s, x, y, W, H, hi, lo);
        if (t->checked) {
            int cx = x + W / 2, cy = y + H / 2;
            for (i = 0; i < 2; i++) {
                line(s, cx - W / 4 + i, cy, cx - 1 + i, cy + H / 4, tx);
                line(s, cx - 1 + i, cy + H / 4, cx + W / 4 + i, cy - H / 4, tx);
            }
        }
        break;
    case GT_STRING: case GT_INTEGER: {
        int vis = (W - 12) / 8, st = 0, n = (int)strlen(t->str);
        fill(s, x, y, x + W - 1, y + H - 1, bg);
        bevel(s, x, y, W, H, hi, lo); bevel(s, x + 1, y + 1, W - 2, H - 2, lo, hi);
        if (vis < 1) vis = 1;
        if (t->cur > vis - 1) st = t->cur - (vis - 1);
        snprintf(b, sizeof(b), "%.*s", vis, t->str + (st < n ? st : n));
        gt_text(s, x + 6, y + (H - fh) / 2, b, t->disabled ? lo : tx);
        if (t->editing) { int cx = x + 6 + 8 * (t->cur - st); fill(s, cx, y + (H - fh) / 2, cx + 7, y + (H - fh) / 2 + fh - 1, fi);
            if (t->cur < n) { char c[2] = { t->str[t->cur], 0 }; gt_text(s, cx, y + (H - fh) / 2, c, hi); } }
        break; }
    case GT_TEXT: case GT_NUMBER: {
        const char *v = b;
        fill(s, x, y, x + W - 1, y + H - 1, bg);
        if (t->border) bevel(s, x, y, W, H, lo, hi);
        if (t->kind == GT_NUMBER) gt_fmt(b, sizeof(b), t->fmt ? t->text : "%ld", t->num);
        else if (t->textp) qa_str(q, t->textp, b, sizeof(b));
        else b[0] = 0;
        snprintf(lab, sizeof(lab), "%.*s", (W - 4) / 8 > 0 ? (W - 4) / 8 : 0, v);
        gt_text(s, x + (t->border ? 4 : 0), y + (H - fh) / 2, lab, tx);
        break; }
    case GT_CYCLE: {
        uint64_t l = gt_label_at(q, t, t->active);
        fill(s, x, y, x + W - 1, y + H - 1, bg);
        bevel(s, x, y, W, H, hi, lo);
        /* the cycle glyph and its separator */
        line(s, x + 6, y + 3, x + 6, y + H - 4, tx); line(s, x + 6, y + 3, x + 11, y + 3, tx);
        line(s, x + 6, y + H - 4, x + 11, y + H - 4, tx); line(s, x + 9, y + 1, x + 11, y + 3, tx); line(s, x + 9, y + 5, x + 11, y + 3, tx);
        line(s, x + 16, y + 2, x + 16, y + H - 3, lo); line(s, x + 17, y + 2, x + 17, y + H - 3, hi);
        if (l) { qa_str(q, l, b, sizeof(b)); snprintf(lab, sizeof(lab), "%.*s", (W - 24) / 8 > 0 ? (W - 24) / 8 : 0, b);
            gt_text(s, x + 18 + (W - 18 - gt_tlen(lab)) / 2, y + (H - fh) / 2, lab, tx); }
        break; }
    case GT_MX:
        for (i = 0; i < t->nlabels; i++) {
            int yy = y + i * (H + t->spacing);
            uint64_t l = gt_label_at(q, t, i);
            fill(s, x, yy, x + W - 1, yy + H - 1, bg);
            bevel(s, x, yy, W, H, i == t->active ? lo : hi, i == t->active ? hi : lo);
            if (i == t->active) fill(s, x + 3, yy + 2, x + W - 4, yy + H - 3, fi);
            if (l) { qa_str(q, l, b, sizeof(b)); gt_strip(b, t->under, lab, sizeof(lab), &ux);
                if (t->place & 2 || !(t->place & 1)) gt_text(s, x + W + 6, yy + (H - fh) / 2, lab, tx);
                else gt_text(s, x - gt_tlen(lab) - 6, yy + (H - fh) / 2, lab, tx); }
        }
        break;
    case GT_SLIDER: case GT_SCROLLER: {
        int range, kw, kx, horiz = W >= H, len = horiz ? W - 4 : H - 4;
        long lv = t->kind == GT_SLIDER ? t->level - t->min : t->top;
        range = t->kind == GT_SLIDER ? t->max - t->min + 1 : (t->total > 0 ? t->total : 1);
        kw = t->kind == GT_SLIDER ? len / (range > 0 ? range : 1) : (int)((long)len * (t->visible > 0 ? t->visible : 1) / range);
        if (kw < 6) kw = 6;
        if (kw > len) kw = len;
        kx = range > 1 ? (int)((long)(len - kw) * lv / (t->kind == GT_SLIDER ? range - 1 : (range - t->visible > 0 ? range - t->visible : 1))) : 0;
        if (kx < 0) kx = 0;
        if (kx > len - kw) kx = len - kw;
        fill(s, x, y, x + W - 1, y + H - 1, bg);
        bevel(s, x, y, W, H, lo, hi);
        if (horiz) { fill(s, x + 2 + kx, y + 2, x + 2 + kx + kw - 1, y + H - 3, fi); bevel(s, x + 2 + kx, y + 2, kw, H - 4, hi, lo); }
        else { fill(s, x + 2, y + 2 + kx, x + W - 3, y + 2 + kx + kw - 1, fi); bevel(s, x + 2, y + 2 + kx, W - 4, kw, hi, lo); }
        if (t->kind == GT_SLIDER && t->fmt) {
            int ml = t->maxchars > 0 ? t->maxchars : 3;
            gt_fmt(b, sizeof(b), t->text, t->level);
            fill(s, x - 8 * ml - 6, y, x - 5, y + H - 1, bg);
            if (t->place & 2) gt_text(s, x + W + 4, y + (H - fh) / 2, b, tx);
            else gt_text(s, x - gt_tlen(b) - 4, y + (H - fh) / 2, b, tx);
        }
        break; }
    case GT_LISTVIEW: {
        int ih = t->itemh > 0 ? t->itemh : fh, sw = 16, rows, n = lv_count(q, t->labels);
        rows = (H - 4) / ih;
        fill(s, x, y, x + W - 1, y + H - 1, bg);
        bevel(s, x, y, W - sw, H, lo, hi);
        for (i = 0; i < rows && t->top + i < n; i++) {
            uint64_t nd = lv_node(q, t->labels, t->top + i), nm = nd ? qa_rdptr(q, nd + L->Node_ln_Name) : 0;
            int yy = y + 2 + i * ih, sel = t->top + i == t->sel && t->sel >= 0;
            if (sel) fill(s, x + 2, yy, x + W - sw - 3, yy + ih - 1, fi);
            if (nm) { qa_str(q, nm, b, sizeof(b)); snprintf(lab, sizeof(lab), "%.*s", (W - sw - 8) / 8 > 0 ? (W - sw - 8) / 8 : 0, b);
                gt_text(s, x + 4, yy + (ih - fh) / 2, lab, sel ? hi : tx); }
        }
        { int sx = x + W - sw, len = H - 4, kw = n > rows ? len * rows / n : len, kx = n > rows ? (len - kw) * t->top / (n - rows) : 0;
          if (kw < 6) kw = 6;
          bevel(s, sx, y, sw, H, lo, hi);
          fill(s, sx + 2, y + 2 + kx, sx + sw - 3, y + 2 + kx + kw - 1, fi); bevel(s, sx + 2, y + 2 + kx, sw - 4, kw, hi, lo); }
        break; }
    case GT_PALETTE:
        bevel(s, x, y, W, H, lo, hi);
        break;
    default: break;
    }
    if (t->disabled) {                                            /* the ghosting pattern */
        int xx, yy;
        for (yy = y; yy < y + H; yy++) for (xx = x + (yy & 1); xx < x + W; xx += 2) plot(s, xx, yy, bg);
    }
    s->dirty = 1;
}
/* every GadTools gadget in a window's list gets the window and is drawn */
static void gt_refresh(qa_ctx *q, uint64_t win)
{
    uint64_t gd;
    int k = 0;
    if (!win) return;
    for (gd = qa_rdptr(q, win + L->Window_FirstGadget); gd && k < 4096; gd = qa_rdptr(q, gd + L->Gadget_NextGadget), k++) {
        gtg_t *t = gt_of(gd);
        if (t) { t->win = win; gt_draw(q, t); }
    }
}
static void gt_settags(qa_ctx *q, gtg_t *t, uint64_t tags, int create)
{
    uint64_t tp = tags, d;
    uint32_t tg;
    while (tag_next(q, &tp, &tg, &d)) {
        int32_t v = (int32_t)d;
        switch (tg) {
        case GTB + 4: t->checked = d != 0; break;
        case GTB + 5: t->top = v; break;
        case GTB + 6: t->labels = d; if (t->kind == GT_LISTVIEW && !lv_count(q, d)) t->sel = t->sel; break;
        case GTB + 7: t->readonly = d != 0; break;
        case GTB + 9: case GTB + 14: t->labels = d; t->nlabels = gt_count(q, d); if (t->active >= t->nlabels) t->active = 0; break;
        case GTB + 10: case GTB + 15: t->active = v; break;
        case GTB + 11: t->textp = d; break;
        case GTB + 12: if (create && t->textp) { char b[256]; qa_str(q, t->textp, b, sizeof(b)); t->textp = gstrdup(q, b); } break;
        case GTB + 13: case GTB + 47: t->num = v; if (t->kind == GT_INTEGER) snprintf(t->str, sizeof(t->str), "%ld", (long)v); break;
        case GTB + 21: t->top = v; break;
        case GTB + 22: t->total = v; break;
        case GTB + 23: t->visible = v; break;
        case GTB + 38: t->min = v; break;
        case GTB + 39: t->max = v; break;
        case GTB + 40: t->level = v; break;
        case GTB + 41: t->maxchars = v; break;
        case GTB + 42: t->fmt = d; if (d) qa_str(q, d, t->text, sizeof(t->text)); break;
        case GTB + 75: t->fmt = d; if (d) qa_str(q, d, t->text, sizeof(t->text)); break;
        case GTB + 45: if (d) qa_str(q, d, t->str, sizeof(t->str)); else t->str[0] = 0; t->cur = (int)strlen(t->str); break;
        case GTB + 46: case GTB + 48: if (create) t->maxchars = v; break;
        case GTB + 53: t->showsel = 1; break;
        case GTB + 54: t->sel = v; break;
        case GTB + 57: case GTB + 58: t->border = d != 0; break;
        case GTB + 61: t->spacing = v; break;
        case GTB + 64: t->under = (int)(d & 0xFF); break;
        case GTB + 78: t->top = v; break;
        case GTB + 79: t->itemh = v; break;
        case 0x8003000Eu: t->disabled = d != 0; break;                  /* GA_Disabled */
        default: break;
        }
    }
    if (t->kind == GT_SLIDER) { if (t->level < t->min) t->level = t->min; if (t->level > t->max) t->level = t->max; }
    if (t->kind == GT_STRING || t->kind == GT_INTEGER) { if (t->maxchars > 0 && (int)strlen(t->str) >= t->maxchars) t->str[t->maxchars - 1] = 0; gt_si_write(q, t); }
    if (t->g) {
        uint16_t f = qa_rd16(q, t->g + L->Gadget_Flags);
        qa_wr16(q, t->g + L->Gadget_Flags, (uint16_t)(t->disabled ? f | 0x100 : f & ~0x100));
        if (t->kind == GT_CHECKBOX) qa_wr16(q, t->g + L->Gadget_Flags, (uint16_t)(t->checked ? qa_rd16(q, t->g + L->Gadget_Flags) | 0x80 : qa_rd16(q, t->g + L->Gadget_Flags) & ~0x80));
    }
}
static gtg_t *gt_new(qa_ctx *q, int kind, int ctx)
{
    int i;
    for (i = 0; i < MAXGT; i++) if (!gts[i]) break;
    if (i == MAXGT) return NULL;
    gts[i] = (gtg_t *)calloc(1, sizeof(gtg_t));
    if (!gts[i]) return NULL;
    gts[i]->kind = kind; gts[i]->ctx = ctx; gts[i]->sel = -1; gts[i]->max = 15; gts[i]->spacing = 1;
    gts[i]->g = qa_alloc(q, L->Gadget_SIZE + 64, 1);
    if (!gts[i]->g) { free(gts[i]); gts[i] = NULL; return NULL; }
    qa_wr16(q, gts[i]->g + L->Gadget_GadgetType, 0x0100 | 0x0001);   /* GTYP_GADTOOLS | GTYP_BOOLGADGET */
    return gts[i];
}
static uint64_t gt_createcontext(qa_ctx *q)
{
    gtg_t *t = gt_new(q, GT_GENERIC, 1);
    if (!t) return 0;
    if (A(0)) qa_wrptr(q, A(0), t->g);
    return t->g;
}
static uint64_t gt_creategadget(qa_ctx *q)
{
    uint32_t kind = (uint32_t)A(0);
    uint64_t prev = A(1), ng = A(2), tags = A(3), gt;
    gtg_t *t;
    if (!prev || !ng || kind >= 14) return 0;
    t = gt_new(q, (int)kind, 0);
    if (!t) return 0;
    gt = t->g;
    t->x = rd16s(q, ng + L->NewGadget_ng_LeftEdge); t->y = rd16s(q, ng + L->NewGadget_ng_TopEdge);
    t->w = rd16s(q, ng + L->NewGadget_ng_Width); t->h = rd16s(q, ng + L->NewGadget_ng_Height);
    t->id = qa_rd16(q, ng + L->NewGadget_ng_GadgetID);
    t->place = (int)qa_rd32(q, ng + L->NewGadget_ng_Flags);
    if (!(t->place & 0x1F)) t->place = kind == GT_BUTTON ? 0x10 : (kind == GT_LISTVIEW ? 4 : 1);
    { uint64_t gtx = qa_rdptr(q, ng + L->NewGadget_ng_GadgetText); if (gtx) qa_str(q, gtx, t->label, sizeof(t->label)); }
    if (kind == GT_CHECKBOX && !tag_get(q, tags, GTB + 68, 0)) { t->w = 26; t->h = 11; }
    if (kind == GT_MX && !tag_get(q, tags, GTB + 69, 0)) { t->w = 17; t->h = 9; }
    if (kind == GT_STRING || kind == GT_INTEGER) {
        t->maxchars = kind == GT_STRING ? 64 : 10;
        t->maxchars = (int)tag_get(q, tags, kind == GT_STRING ? GTB + 46 : GTB + 48, (uint64_t)t->maxchars) + (kind == GT_INTEGER);
        if (t->maxchars > (int)sizeof(t->str)) t->maxchars = (int)sizeof(t->str);
        t->si = qa_alloc(q, 8 * q->psize + 32, 1);
        t->buf = qa_alloc(q, (uint64_t)t->maxchars + 2, 1);
        qa_wrptr(q, t->si, t->buf);
        qa_wrptr(q, t->si + q->psize, qa_alloc(q, (uint64_t)t->maxchars + 2, 1));
        qa_wrptr(q, gt + L->Gadget_SpecialInfo, t->si);
        qa_wr16(q, gt + L->Gadget_GadgetType, 0x0100 | 0x0004);   /* GTYP_STRGADGET */
        if (kind == GT_INTEGER) { strcpy(t->str, "0"); qa_wr16(q, gt + L->Gadget_Activation, 0x0800); }   /* GACT_LONGINT */
    }
    if (kind == GT_SLIDER) t->max = 15;
    if (kind == GT_SCROLLER) { t->total = 0; t->visible = 2; }
    gt_settags(q, t, tags, 1);
    qa_wr16(q, gt + L->Gadget_LeftEdge, (uint16_t)t->x);
    qa_wr16(q, gt + L->Gadget_TopEdge, (uint16_t)t->y);
    qa_wr16(q, gt + L->Gadget_Width, (uint16_t)(kind == GT_MX ? t->w : t->w));
    qa_wr16(q, gt + L->Gadget_Height, (uint16_t)(kind == GT_MX ? t->nlabels * (t->h + t->spacing) : t->h));
    qa_wr16(q, gt + L->Gadget_GadgetID, (uint16_t)t->id);
    qa_wr16(q, gt + L->Gadget_Activation, (uint16_t)(qa_rd16(q, gt + L->Gadget_Activation) | 0x0001));  /* GACT_RELVERIFY */
    qa_wrptr(q, gt + L->Gadget_UserData, qa_rdptr(q, ng + L->NewGadget_ng_UserData));
    qa_wrptr(q, prev + L->Gadget_NextGadget, gt);
    if (q->trace) qa_log(q, "gadtools: kind %u id %d at %d,%d %dx%d \"%s\"", kind, t->id, t->x, t->y, t->w, t->h, t->label);
    return gt;
}
static uint64_t gt_freegadgets(qa_ctx *q)
{
    uint64_t gd = A(0);
    int k = 0;
    while (gd && k++ < 4096) {
        uint64_t nx = qa_rdptr(q, gd + L->Gadget_NextGadget);
        gtg_t *t = gt_of(gd);
        if (t) { int i; for (i = 0; i < MAXGT; i++) if (gts[i] == t) gts[i] = NULL; free(t); }
        gd = nx;
    }
    return 0;
}
static uint64_t gt_setgadgetattrs(qa_ctx *q)
{
    gtg_t *t = gt_of(A(0));
    if (!t) return 0;
    gt_settags(q, t, A(3), 0);
    if (A(1)) t->win = A(1);
    gt_draw(q, t);
    return 0;
}
static uint64_t gt_getgadgetattrs(qa_ctx *q)
{
    gtg_t *t = gt_of(A(0));
    uint64_t tp = A(3), d;
    uint32_t tg;
    long n = 0;
    if (!t) return 0;
    while (tag_next(q, &tp, &tg, &d)) {
        int64_t v; int ok = 1;
        switch (tg) {
        case GTB + 4: v = t->checked; break;
        case GTB + 5: case GTB + 21: case GTB + 78: v = t->top; break;
        case GTB + 6: case GTB + 9: case GTB + 14: v = (int64_t)t->labels; break;
        case GTB + 10: case GTB + 15: v = t->active; break;
        case GTB + 11: v = (int64_t)t->textp; break;
        case GTB + 13: v = t->num; break;
        case GTB + 47: v = strtol(t->str, NULL, 10); break;
        case GTB + 45: v = (int64_t)t->buf; break;
        case GTB + 22: v = t->total; break;
        case GTB + 23: v = t->visible; break;
        case GTB + 38: v = t->min; break;
        case GTB + 39: v = t->max; break;
        case GTB + 40: v = t->level; break;
        case GTB + 54: v = t->sel; break;
        case 0x8003000Eu: v = t->disabled; break;
        default: ok = 0; v = 0; break;
        }
        if (ok && d) { qa_wrptr(q, d, (uint64_t)v); n++; }
    }
    return (uint64_t)n;
}
static uint64_t gt_getimsg(qa_ctx *q)
{
    uint64_t m = qa_remhead(q, A(0) + L->MsgPort_mp_MsgList);
    if (!m) { qa_gui_poll(q); m = qa_remhead(q, A(0) + L->MsgPort_mp_MsgList); }
    return m;
}
static uint64_t gt_replyimsg(qa_ctx *q)
{
    uint64_t m = A(0), rp;
    if (!m) return 0;
    rp = qa_rdptr(q, m + L->Message_mn_ReplyPort);
    if (rp) { qa_addtail(q, rp + L->MsgPort_mp_MsgList, m); qa_wr8(q, m + L->Message_mn_Node + L->Node_ln_Type, 7); }
    return 0;
}
static uint64_t gt_arg0(qa_ctx *q) { return A(0); }
static uint64_t gt_refreshwindow(qa_ctx *q) { gt_refresh(q, A(0)); return 0; }
static uint64_t i_refreshglist(qa_ctx *q)
{
    uint64_t gd = A(0), win = A(1);
    int n = (int)(int32_t)A(3), k = 0;
    if (!win) return 0;
    for (; gd && (n < 0 || k < n) && k < 4096; gd = qa_rdptr(q, gd + L->Gadget_NextGadget), k++) {
        gtg_t *t = gt_of(gd);
        if (t) { t->win = win; gt_draw(q, t); }
    }
    return 0;
}
static uint64_t i_refreshgadgets(qa_ctx *q) { uint64_t gd = A(0), win = A(1); int k = 0;
    for (; win && gd && k < 4096; gd = qa_rdptr(q, gd + L->Gadget_NextGadget), k++) { gtg_t *t = gt_of(gd); if (t) { t->win = win; gt_draw(q, t); } }
    return 0; }
/* AddGList(win, gad, pos, num, req): the gadgets go to the end of the window's list */
static uint64_t i_addglist(qa_ctx *q)
{
    uint64_t win = A(0), gd = A(1), last = win + L->Window_FirstGadget, x;
    int n = (int)(int32_t)A(3), k = 0;
    if (!win || !gd) return 0;
    while ((x = qa_rdptr(q, last)) && k++ < 4096) { if (x == gd) return 0; last = x + L->Gadget_NextGadget; }
    qa_wrptr(q, last, gd);
    if (n >= 0) {                                                  /* only num of them */
        uint64_t e = gd;
        for (k = 1; k < n && qa_rdptr(q, e + L->Gadget_NextGadget); k++) e = qa_rdptr(q, e + L->Gadget_NextGadget);
        qa_wrptr(q, e + L->Gadget_NextGadget, 0);
    }
    return 0;
}
static uint64_t i_removeglist(qa_ctx *q)
{
    uint64_t win = A(0), gd = A(1), p = win + L->Window_FirstGadget, x, e = gd;
    int n = (int)(int32_t)A(2), k;
    if (!win || !gd) return 0;
    for (k = 1; (n < 0 || k < n) && qa_rdptr(q, e + L->Gadget_NextGadget) && k < 4096; k++) e = qa_rdptr(q, e + L->Gadget_NextGadget);
    for (k = 0; (x = qa_rdptr(q, p)) && k < 4096; k++) {
        if (x == gd) { qa_wrptr(q, p, qa_rdptr(q, e + L->Gadget_NextGadget)); qa_wrptr(q, e + L->Gadget_NextGadget, 0); return (uint64_t)k; }
        p = x + L->Gadget_NextGadget;
    }
    return (uint64_t)-1;
}
static uint64_t gt_drawbevelbox(qa_ctx *q)
{
    surf_t *s = surf_of_rp(q, A(0));
    gui_t *g = G(q);
    int rec = (int)tag_get(q, A(5), GTB + 51, 0) != 0;
    if (s) { if (rec) bevel(s, SA(1), SA(2), SA(3), SA(4), g->pal[1], g->pal[2]); else bevel(s, SA(1), SA(2), SA(3), SA(4), g->pal[2], g->pal[1]); }
    return 0;
}
static uint64_t gt_createmenus(qa_ctx *q) { return qa_alloc(q, 256, 1); }
static uint64_t gt_freemenus(qa_ctx *q) { if (A(0)) qa_free(q, A(0)); return 0; }

/* input: the window's gadgets under the mouse, the active string gadget gets the keys */
static gtg_t *gt_active;
static gtg_t *gt_hit(qa_ctx *q, gwin_t *w, int mx, int my)
{
    uint64_t gd;
    int k = 0;
    for (gd = qa_rdptr(q, w->win + L->Window_FirstGadget); gd && k < 4096; gd = qa_rdptr(q, gd + L->Gadget_NextGadget), k++) {
        gtg_t *t = gt_of(gd);
        int h;
        if (!t || t->ctx || t->disabled || t->kind == GT_TEXT || t->kind == GT_NUMBER || t->kind == GT_GENERIC) continue;
        h = t->kind == GT_MX ? t->nlabels * (t->h + t->spacing) : t->h;
        if (mx >= t->x && mx < t->x + t->w && my >= t->y && my < t->y + h) { t->win = w->win; return t; }
    }
    return NULL;
}
static void gt_end_edit(qa_ctx *q, gwin_t *w, int code, int post)
{
    gtg_t *t = gt_active;
    if (!t) return;
    gt_active = NULL;
    t->editing = 0;
    if (t->kind == GT_INTEGER) { t->num = (int)strtol(t->str, NULL, 10); }
    gt_si_write(q, t);
    gt_draw(q, t);
    if (post && w) post_msg(q, w, IDCMP_GADGETUP, (uint32_t)code, 0, t->g, 0, 0);
}
static int gt_slider_set(gtg_t *t, int mx, int my)
{
    int horiz = t->w >= t->h, len = horiz ? t->w - 4 : t->h - 4, pos = horiz ? mx - t->x - 2 : my - t->y - 2, old;
    if (len < 1) len = 1;
    if (pos < 0) pos = 0;
    if (pos > len) pos = len;
    if (t->kind == GT_SLIDER) { old = t->level; t->level = t->min + (int)((long)pos * (t->max - t->min) / len); return t->level != old; }
    old = t->top;
    t->top = (int)((long)pos * t->total / len) - t->visible / 2;
    if (t->top > t->total - t->visible) t->top = t->total - t->visible;
    if (t->top < 0) t->top = 0;
    return t->top != old;
}
static gtg_t *gt_drag;
/* 1: the click or release belonged to a gadget */
static int gt_mouse(qa_ctx *q, gwin_t *w, int code, int qual, int mx, int my)
{
    gtg_t *t;
    if (code == 0x68) {                                            /* SELECTDOWN */
        t = gt_hit(q, w, mx, my);
        if (gt_active && gt_active != t) gt_end_edit(q, w, 0, 1);
        if (!t) return 0;
        switch (t->kind) {
        case GT_BUTTON: t->pressed = 1; gt_drag = t; gt_draw(q, t); break;
        case GT_CHECKBOX: t->checked = !t->checked; gt_settags(q, t, 0, 0); gt_draw(q, t); post_msg(q, w, IDCMP_GADGETUP, (uint32_t)t->checked, (uint32_t)qual, t->g, mx, my); break;
        case GT_CYCLE:
            if (t->nlabels > 0) t->active = (qual & 3) ? (t->active + t->nlabels - 1) % t->nlabels : (t->active + 1) % t->nlabels;
            gt_draw(q, t); post_msg(q, w, IDCMP_GADGETUP, (uint32_t)t->active, (uint32_t)qual, t->g, mx, my); break;
        case GT_MX: {
            int i = (my - t->y) / (t->h + t->spacing);
            if (i >= 0 && i < t->nlabels) { t->active = i; gt_draw(q, t); post_msg(q, w, IDCMP_GADGETDOWN, (uint32_t)i, (uint32_t)qual, t->g, mx, my); }
            break; }
        case GT_STRING: case GT_INTEGER:
            gt_active = t; t->editing = 1;
            t->cur = (mx - t->x - 6) / 8 + (t->cur > (t->w - 12) / 8 - 1 ? t->cur - ((t->w - 12) / 8 - 1) : 0);
            if (t->cur > (int)strlen(t->str)) t->cur = (int)strlen(t->str);
            if (t->cur < 0) t->cur = 0;
            gt_draw(q, t); break;
        case GT_SLIDER: case GT_SCROLLER:
            gt_slider_set(t, mx, my); gt_drag = t; gt_draw(q, t);
            post_msg(q, w, IDCMP_GADGETDOWN, (uint32_t)(t->kind == GT_SLIDER ? t->level : t->top), (uint32_t)qual, t->g, mx, my); break;
        case GT_LISTVIEW: {
            int ih = t->itemh > 0 ? t->itemh : gt_fonth(), n = lv_count(q, t->labels), rows = (t->h - 4) / ih;
            if (mx >= t->x + t->w - 16) {                               /* the scroller */
                int len = t->h - 4, pos = my - t->y - 2;
                if (n > rows && len > 0) { t->top = (int)((long)pos * n / len) - rows / 2; if (t->top > n - rows) t->top = n - rows; if (t->top < 0) t->top = 0; }
                gt_draw(q, t);
            } else if (!t->readonly) {
                int i = t->top + (my - t->y - 2) / ih;
                if (i >= 0 && i < n) { t->sel = i; gt_draw(q, t); post_msg(q, w, IDCMP_GADGETUP, (uint32_t)i, (uint32_t)qual, t->g, mx, my); }
            }
            break; }
        default: break;
        }
        return 1;
    }
    if (code == 0xE8 && gt_drag) {                                 /* SELECTUP */
        t = gt_drag; gt_drag = NULL;
        if (t->kind == GT_BUTTON) {
            t->pressed = 0; gt_draw(q, t);
            if (mx >= t->x && mx < t->x + t->w && my >= t->y && my < t->y + t->h) post_msg(q, w, IDCMP_GADGETUP, 0, (uint32_t)qual, t->g, mx, my);
        } else post_msg(q, w, IDCMP_GADGETUP, (uint32_t)(t->kind == GT_SLIDER ? t->level : t->top), (uint32_t)qual, t->g, mx, my);
        return 1;
    }
    return 0;
}
static int gt_move(qa_ctx *q, gwin_t *w, int mx, int my)
{
    gtg_t *t = gt_drag;
    if (!t || (t->kind != GT_SLIDER && t->kind != GT_SCROLLER)) return 0;
    if (gt_slider_set(t, mx, my)) { gt_draw(q, t); post_msg(q, w, IDCMP_MOUSEMOVE, (uint32_t)(t->kind == GT_SLIDER ? t->level : t->top), 0, t->g, mx, my); }
    return 1;
}
/* a key for the active string gadget: c is the character (0: none), raw the raw key code */
static int gt_key(qa_ctx *q, gwin_t *w, int c, int raw)
{
    gtg_t *t = gt_active;
    int n;
    if (!t || (raw & 0x80)) return t != NULL;
    n = (int)strlen(t->str);
    if (raw == 0x4F) { if (t->cur > 0) t->cur--; }
    else if (raw == 0x4E) { if (t->cur < n) t->cur++; }
    else if (c == 13 || c == 10) { gt_end_edit(q, w, 0, 1); return 1; }
    else if (c == 9) { gt_end_edit(q, w, 9, 1); return 1; }
    else if (c == 27) { gt_end_edit(q, w, 0, 0); return 1; }
    else if (c == 8) { if (t->cur > 0) { memmove(t->str + t->cur - 1, t->str + t->cur, (size_t)(n - t->cur + 1)); t->cur--; } }
    else if (c == 127) { if (t->cur < n) memmove(t->str + t->cur, t->str + t->cur + 1, (size_t)(n - t->cur)); }
    else if (c >= 32 && c != 127 && n + 1 < (t->maxchars > 0 ? t->maxchars : (int)sizeof(t->str))) {
        if (t->kind == GT_INTEGER && !((c >= '0' && c <= '9') || (c == '-' && t->cur == 0))) return 1;
        memmove(t->str + t->cur + 1, t->str + t->cur, (size_t)(n - t->cur + 1));
        t->str[t->cur++] = (char)c;
    }
    gt_si_write(q, t);
    gt_draw(q, t);
    return 1;
}
static uint64_t i_addgadget(qa_ctx *q)
{
    uint64_t win = A(0), gd = A(1), last = win + L->Window_FirstGadget, x;
    int k = 0;
    if (!win || !gd) return 0;
    while ((x = qa_rdptr(q, last)) && k++ < 4096) { if (x == gd) return 0; last = x + L->Gadget_NextGadget; }
    qa_wrptr(q, gd + L->Gadget_NextGadget, 0);
    qa_wrptr(q, last, gd);
    return (uint64_t)k;
}
static uint64_t i_removegadget(qa_ctx *q)
{
    uint64_t win = A(0), gd = A(1), p = win + L->Window_FirstGadget, x;
    int k;
    if (!win || !gd) return (uint64_t)-1;
    for (k = 0; (x = qa_rdptr(q, p)) && k < 4096; k++) {
        if (x == gd) { qa_wrptr(q, p, qa_rdptr(q, gd + L->Gadget_NextGadget)); qa_wrptr(q, gd + L->Gadget_NextGadget, 0); return (uint64_t)k; }
        p = x + L->Gadget_NextGadget;
    }
    return (uint64_t)-1;
}

static const impl_t impl[] = {
    /* intuition */
    { "EasyRequestArgs", i_easyrequestargs },
    { "OpenWindowTagList", i_openwindowtaglist }, { "OpenWindow", i_openwindow }, { "CloseWindow", i_closewindow },
    { "ModifyIDCMP", i_modifyidcmp }, { "LockPubScreen", i_lockpubscreen }, { "UnlockPubScreen", g_zero },
    { "LockPubScreenList", i_lockpubscreenlist }, { "UnlockPubScreenList", g_zero },
    { "GetScreenDrawInfo", i_getscreendrawinfo }, { "FreeScreenDrawInfo", g_zero },
    { "ScreenToFront", i_screentofront }, { "OpenScreenTagList", i_openscreen }, { "OpenScreen", i_openscreen },
    { "CloseScreen", g_one }, { "ScreenToBack", g_zero }, { "PubScreenStatus", g_zero }, { "MoveScreen", g_zero }, { "ChangeWindowBox", i_changewindowbox }, { "MoveWindow", i_movewindow }, { "SizeWindow", i_sizewindow },
    { "WindowToFront", i_windowtofront }, { "WindowToBack", i_windowtoback },
    { "CreateCxObj", cx_createcxobj }, { "CxBroker", cx_broker }, { "ActivateCxObj", cx_activate },
    { "DeleteCxObj", cx_delete }, { "DeleteCxObjAll", cx_deleteall }, { "CxObjType", cx_type }, { "CxObjError", cx_error },
    { "ClearCxObjError", g_zero }, { "SetCxObjPri", g_zero }, { "AttachCxObj", cx_attach }, { "EnqueueCxObj", cx_attach },
    { "InsertCxObj", cx_attach }, { "RemoveCxObj", cx_remove }, { "SetTranslate", g_zero }, { "SetFilter", cx_setfilter },
    { "SetFilterIX", cx_setfilterix }, { "ParseIX", cx_parseix }, { "CxMsgType", cx_msgtype }, { "CxMsgData", cx_msgdata },
    { "CxMsgID", cx_msgid }, { "DivertCxMsg", g_zero }, { "RouteCxMsg", g_zero }, { "DisposeCxMsg", g_zero },
    { "InvertKeyMap", g_zero }, { "AddIEvents", g_zero }, { "CopyBrokerList", g_zero }, { "FreeBrokerList", g_zero },
    { "BrokerCommand", cx_brokercommand }, { "MatchIX", g_zero },
    { "ActivateWindow", i_activatewindow }, { "LockIBase", i_lockibase }, { "UnlockIBase", g_zero },
    { "SetWindowTitles", i_setwindowtitles }, { "CurrentTime", i_currenttime }, { "DisplayBeep", i_displaybeep },
    { "RefreshWindowFrame", i_refreshwindowframe }, { "BeginRefresh", i_beginrefresh }, { "EndRefresh", g_zero },
    { "WindowLimits", i_windowlimits }, { "SetWindowPointerA", g_zero }, { "ClearPointer", g_zero },
    { "SetPointer", g_zero }, { "ShowTitle", g_zero }, { "OffMenu", g_zero }, { "OnMenu", g_zero },
    { "ClearMenuStrip", g_zero }, { "ItemAddress", i_itemaddress }, { "SetMenuStrip", g_one }, { "ResetMenuStrip", g_one },
    { "RefreshGList", i_refreshglist }, { "RefreshGadgets", i_refreshgadgets }, { "AddGList", i_addglist }, { "RemoveGList", i_removeglist },
    { "AddGadget", i_addgadget }, { "RemoveGadget", i_removegadget },
    /* asl */
    { "AllocAslRequest", asl_allocaslrequest }, { "AllocFileRequest", asl_allocfilerequest },
    { "FreeAslRequest", asl_free }, { "FreeFileRequest", asl_free }, { "AslRequest", asl_aslrequest },
    { "RequestFile", asl_requestfile },
    /* graphics */
    { "SetAPen", g_setapen }, { "SetRPAttrsA", g_setrpattrs }, { "GetRPAttrsA", g_getrpattrs }, { "SetBPen", g_setbpen }, { "SetDrMd", g_setdrmd }, { "SetOutlinePen", g_setoutlinepen },
    { "SetABPenDrMd", g_setabpendrmd }, { "GetAPen", g_getapen }, { "GetBPen", g_getbpen }, { "GetDrMd", g_getdrmd },
    { "GetOutlinePen", g_getoutlinepen }, { "Move", g_move }, { "Draw", n_draw }, { "PolyDraw", n_polydraw },
    { "RectFill", n_rectfill }, { "EraseRect", n_eraserect }, { "SetRast", g_setrast }, { "WritePixel", n_writepixel },
    { "ReadPixel", n_readpixel }, { "DrawEllipse", n_drawellipse }, { "Text", n_text }, { "TextLength", n_textlength },
    { "TextExtent", n_textextent }, { "TextFit", n_textfit }, { "SetFont", g_setfont }, { "OpenFont", g_openfont },
    { "OpenDiskFont", g_openfont }, { "CloseFont", g_zero }, { "AskFont", g_askfont }, { "SetSoftStyle", g_setsoftstyle },
    { "AskSoftStyle", g_asksoftstyle }, { "InitRastPort", g_initrastport }, { "InitBitMap", g_initbitmap },
    { "AllocBitMap", g_allocbitmap }, { "FreeBitMap", g_freebitmap }, { "GetBitMapAttr", g_getbitmapattr },
    { "BltBitMapRastPort", n_bltbitmaprastport }, { "BltBitMap", g_bltbitmap }, { "ClipBlit", g_clipblit },
    { "ScrollRaster", n_scrollraster }, { "ScrollRasterBF", n_scrollraster }, { "SetRGB32", g_setrgb32 },
    { "SetRGB4", g_setrgb4 }, { "GetRGB32", g_getrgb32 }, { "LoadRGB32", g_loadrgb32 },
    { "ObtainBestPenA", g_obtainbestpen }, { "ObtainPen", g_obtainpen }, { "ReleasePen", g_zero },
    { "FindColor", g_findcolor }, { "WaitTOF", g_zero }, { "WaitBlit", g_zero }, { "OwnBlitter", g_zero },
    { "DisownBlitter", g_zero }, { "SetWriteMask", g_one }, { "LockLayerRom", g_zero }, { "UnlockLayerRom", g_zero },
    { "GetVPModeID", g_zero }, { "BestModeIDA", g_bestmodeid }, { "BltTemplate", g_blttemplate }, { "SetMaxPen", g_zero }, { "WaitBOVP", g_zero },
    /* layers */
    { "NewLayerInfo", l_newlayerinfo }, { "CreateUpfrontLayer", l_createlayer }, { "CreateBehindLayer", l_createlayer },
    { "CreateUpfrontLayerTagList", l_createlayer }, { "CreateBehindLayerTagList", l_createlayer }, { "DeleteLayer", l_deletelayer }, { "DisposeLayerInfo", g_freearg0 },
    { "AddAppWindowA", w_addappwindow }, { "RemoveAppWindow", g_freearg0 },
    { "LockLayer", g_zero }, { "UnlockLayer", g_zero }, { "LockLayerInfo", g_zero }, { "UnlockLayerInfo", g_zero },
    { "InstallClipRegion", g_zero }, { "InstallLayerHook", g_zero },
    /* graphics regions: no clipping */
    { "NewRegion", g_one }, { "DisposeRegion", g_zero }, { "OrRectRegion", g_one }, { "AndRectRegion", g_zero },
    { "ClearRegion", g_zero },
    /* cybergraphics */
    { "WritePixelArray", n_writepixelarray }, { "WritePixelArrayAlpha", c_writepixelarrayalpha },
    { "FillPixelArray", n_fillpixelarray }, { "WriteRGBPixel", n_writergbpixel }, { "ReadRGBPixel", c_readrgbpixel },
    { "ReadPixelArray", c_readpixelarray }, { "GetCyberMapAttr", c_getcybermapattr }, { "GetCyberIDAttr", c_getcyberidattr },
    { "IsCyberModeID", c_iscybermodeid },
    /* icon */
    { "GetDiskObject", ic_getdiskobject }, { "GetDiskObjectNew", ic_getdiskobjectnew },
    { "GetDefDiskObject", ic_getdefdiskobject }, { "GetIconTagList", ic_getdiskobjectnew }, { "FreeDiskObject", ic_freediskobject },
    { "FindToolType", ic_findtooltype }, { "MatchToolValue", ic_matchtoolvalue },
    /* gadtools */
    { "GetVisualInfoA", i_getvisualinfo }, { "FreeVisualInfo", g_zero }, { "GT_RefreshWindow", gt_refreshwindow },
    { "GT_BeginRefresh", g_zero }, { "GT_EndRefresh", g_zero }, { "CreateContext", gt_createcontext },
    { "CreateGadgetA", gt_creategadget }, { "FreeGadgets", gt_freegadgets }, { "GT_SetGadgetAttrsA", gt_setgadgetattrs },
    { "GT_GetGadgetAttrsA", gt_getgadgetattrs }, { "GT_GetIMsg", gt_getimsg }, { "GT_ReplyIMsg", gt_replyimsg },
    { "GT_FilterIMsg", gt_arg0 }, { "GT_PostFilterIMsg", gt_arg0 }, { "DrawBevelBoxA", gt_drawbevelbox },
    { "CreateMenusA", gt_createmenus }, { "FreeMenus", gt_freemenus }, { "LayoutMenusA", g_one }, { "LayoutMenuItemsA", g_one },
};
static const size_t nimpl = sizeof(impl) / sizeof(impl[0]);

static gui_t *G(qa_ctx *q)
{
    if (!q->gui) {
        q->gui = calloc(1, sizeof(gui_t));
        gui_init(q, (gui_t *)q->gui);
    }
    return (gui_t *)q->gui;
}

#ifdef __AROS__
/* --------------------------------------------------------------- QRX OS One 64: native windows */
#include <proto/keymap.h>
#include <proto/dos.h>
#include <dos/dos.h>
#include <devices/inputevent.h>

static void native_open(qa_ctx *q, gwin_t *w)
{
    gui_t *g = G(q);
    surf_t *s = &g->s[w->surf];
    uint64_t gw = w->win;
    uint32_t flags = qa_rd32(q, gw + L->Window_Flags), want = qa_rd32(q, gw + L->Window_IDCMPFlags);
    int bl = qa_rd8(q, gw + L->Window_BorderLeft), bt = qa_rd8(q, gw + L->Window_BorderTop);
    int br = qa_rd8(q, gw + L->Window_BorderRight), bb = qa_rd8(q, gw + L->Window_BorderBottom);
    int borderless = (flags & WFLG_BORDERLESS) != 0;
    ULONG idcmp = IDCMP_CLOSEWINDOW | IDCMP_MOUSEBUTTONS | IDCMP_RAWKEY | IDCMP_ACTIVEWINDOW | IDCMP_INACTIVEWINDOW;
    if ((want & IDCMP_MOUSEMOVE) || qa_rdptr(q, gw + L->Window_FirstGadget)) idcmp |= IDCMP_MOUSEMOVE;
    if (want & IDCMP_INTUITICKS) idcmp |= IDCMP_INTUITICKS;
    w->nw = OpenWindowTags(NULL,
        WA_Left, (IPTR)(int16_t)qa_rd16(q, gw + L->Window_LeftEdge), WA_Top, (IPTR)(int16_t)qa_rd16(q, gw + L->Window_TopEdge),
        WA_InnerWidth, (IPTR)(borderless ? s->w : s->w - bl - br), WA_InnerHeight, (IPTR)(borderless ? s->h : s->h - bt - bb),
        WA_Title, (IPTR)(w->title[0] ? w->title : NULL), WA_DragBar, (IPTR)!borderless, WA_DepthGadget, (IPTR)!borderless,
        WA_CloseGadget, (IPTR)((flags & WFLG_CLOSEGADGET) != 0), WA_Borderless, (IPTR)borderless,
        WA_Activate, (IPTR)TRUE, WA_RMBTrap, (IPTR)((flags & 0x10000) != 0), WA_ReportMouse, (IPTR)((idcmp & IDCMP_MOUSEMOVE) != 0),
        WA_IDCMP, idcmp, WA_SmartRefresh, (IPTR)TRUE, TAG_DONE);
    s->dirty = 1;
    if (!w->nw) qa_log(q, "native window for \"%s\" did not open", w->title);
}
static void native_close(gwin_t *w)
{
    if (w->nw) {
        struct IntuiMessage *im;
        while ((im = (struct IntuiMessage *)GetMsg(w->nw->UserPort))) ReplyMsg(&im->ExecMessage);
        CloseWindow(w->nw);
        w->nw = NULL;
    }
}
/* the surface's inner part (the guest's own frame stays out) into the native window */
static void native_flush(qa_ctx *q, gwin_t *w)
{
    gui_t *g = G(q);
    surf_t *s = &g->s[w->surf];
    int bl, bt, iw, ih;
    if (!w->nw || !s->dirty) return;
    bl = qa_rd8(q, w->win + L->Window_BorderLeft);
    bt = qa_rd8(q, w->win + L->Window_BorderTop);
    iw = w->nw->Width - w->nw->BorderLeft - w->nw->BorderRight;
    ih = w->nw->Height - w->nw->BorderTop - w->nw->BorderBottom;
    if (iw > s->w - bl) iw = s->w - bl;
    if (ih > s->h - bt) ih = s->h - bt;
    if (q->trace) qa_log(q, "flush window %d: %dx%d of %dx%d", (int)(w - g->w), iw, ih, s->w, s->h);
    write_shots(q);                          /* QRX_AROS86_SHOT: the windows' pictures here too */
    if (iw > 0 && ih > 0)                    /* 0x00RRGGBB in big-endian memory: ARGB */
        WritePixelArray(s->px, (UWORD)bl, (UWORD)bt, (UWORD)(s->w * 4), w->nw->RPort,
                        w->nw->BorderLeft, w->nw->BorderTop, (UWORD)iw, (UWORD)ih, RECTFMT_ARGB);
    s->dirty = 0;
}
static int native_msgs(qa_ctx *q)
{
    gui_t *g = G(q);
    int i, got = 0;
    got |= cx_native_msgs(q);
    got |= qa_rexx_msgs(q);
    for (i = 0; i < MAXWIN; i++) {
        gwin_t *w = &g->w[i];
        struct IntuiMessage *im;
        if (!w->used || !w->nw) continue;
        while (w->nw && (im = (struct IntuiMessage *)GetMsg(w->nw->UserPort))) {
            ULONG cls = im->Class;
            UWORD code = im->Code, qual = im->Qualifier;
            int mx = im->MouseX - w->nw->BorderLeft + qa_rd8(q, w->win + L->Window_BorderLeft);
            int my = im->MouseY - w->nw->BorderTop + qa_rd8(q, w->win + L->Window_BorderTop);
            uint32_t want = qa_rd32(q, w->win + L->Window_IDCMPFlags);
            char key[8];
            int nk = 0;
            if (cls == IDCMP_RAWKEY && ((want & IDCMP_VANILLAKEY) || gt_active) && !(code & 0x80)) {
                struct InputEvent ie;
                memset(&ie, 0, sizeof(ie));
                ie.ie_Class = IECLASS_RAWKEY;
                ie.ie_Code = code;
                ie.ie_Qualifier = qual;
                ie.ie_EventAddress = (APTR *)*((ULONG *)im->IAddress);
                nk = MapRawKey(&ie, (STRPTR)key, sizeof(key), NULL);
            }
            ReplyMsg(&im->ExecMessage);
            if (cls == IDCMP_RAWKEY && gt_active && gt_key(q, w, nk == 1 ? (uint8_t)key[0] : 0, code)) { got = 1; continue; }
            if (cls == IDCMP_MOUSEBUTTONS && gt_mouse(q, w, code, qual, mx, my)) { got = 1; continue; }
            if (cls == IDCMP_MOUSEMOVE && gt_move(q, w, mx, my) && !(want & IDCMP_MOUSEMOVE)) { got = 1; continue; }
            if (cls == IDCMP_MOUSEMOVE && !(want & IDCMP_MOUSEMOVE)) continue;
            switch (cls) {
            case IDCMP_RAWKEY:
                if (nk == 1) { post_msg(q, w, IDCMP_VANILLAKEY, (uint8_t)key[0], qual, 0, mx, my); got = 1; }
                else if (want & IDCMP_RAWKEY) { post_msg(q, w, IDCMP_RAWKEY, code, qual, 0, mx, my); got = 1; }
                break;
            case IDCMP_MOUSEMOVE:
                qa_wr16(q, w->win + L->Window_MouseX, (uint16_t)mx);
                qa_wr16(q, w->win + L->Window_MouseY, (uint16_t)my);
                post_msg(q, w, cls, code, qual, 0, mx, my); got = 1;
                break;
            default:
                post_msg(q, w, cls, code, qual, 0, mx, my); got = 1;
                break;
            }
        }
    }
    return got;
}
/* waits for native input: timeout_ms < 0 blocks, 0 only looks */
static int native_poll(qa_ctx *q, int timeout_ms)
{
    gui_t *g = G(q);
    int i, waited = 0;
    ULONG sigs = 0;
    if (native_msgs(q)) return 1;
    if (!timeout_ms) return 0;
    for (i = 0; i < MAXWIN; i++) if (g->w[i].used && g->w[i].nw) sigs |= 1UL << g->w[i].nw->UserPort->mp_SigBit;
    sigs |= qa_mui_hostmask(q);                 /* a MUI application's Zune signals */
    sigs |= cx_sigmask();                       /* commodity messages */
    sigs |= qa_rexx_sigmask();                  /* ARexx commands at the program's public ports */
    if (!sigs) return 0;
    if (timeout_ms < 0) {
        ULONG got = Wait(sigs | SIGBREAKF_CTRL_C);
        qa_mui_got(q, (uint32_t)got);
        if (got & SIGBREAKF_CTRL_C) { q->sig_recvd |= SIGBREAKF_CTRL_C; native_msgs(q); return 1; }
        return native_msgs(q) | ((got & qa_mui_hostmask(q)) != 0);
    }
    while (waited < timeout_ms) {               /* the timer requests are on the host clock */
        ULONG now = SetSignal(0, 0);
        if (now & qa_mui_hostmask(q)) {
            SetSignal(0, now & qa_mui_hostmask(q));
            qa_mui_got(q, (uint32_t)now);
            native_msgs(q);
            return 1;
        }
        if (now & sigs) return native_msgs(q);
        Delay(1);
        waited += 20;
    }
    return native_msgs(q);
}
#endif
