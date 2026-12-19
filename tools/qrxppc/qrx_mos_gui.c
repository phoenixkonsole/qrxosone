/*
 * QRXMorphOS: intuition, graphics and cybergraphics on real AROS windows.
 *
 * In QRX OS One a MorphOS window is a real window on the Workbench screen,
 * next to the native ones.  The guest sees its own 32-bit structures
 * (struct Window, RastPort, Screen, TextFont, DrawInfo, IntuiMessage) in
 * guest memory; a registry maps each of them to the AROS object behind it.
 * Strings, pixel arrays and WORD arrays are passed to AROS in place: guest
 * memory is ordinary host memory, and the 68100EC64 is big endian like the
 * PowerPC.
 *
 * IDCMP: AROS messages are replied at once and copied into guest
 * IntuiMessages on the window's guest UserPort, which signals the guest
 * task.  When every guest task waits, the host task waits for its windows
 * (and CTRL-C) instead of reporting a dead lock.
 *
 * On other hosts (Linux, macOS) there is no display: windows fail cleanly
 * and requesters are written to the console.
 */
#include "qrx_mos.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define RD16(a) qrx_mos_rd16(m, (a))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define WR8(a, v) qrx_mos_wr8(m, (a), (uint8_t)(v))
#define MEMF_CLEAR (1u << 16)

#ifdef __AROS__
#define QRX_MOS_HAVE_GUI 1
#include <proto/exec.h>
#include <dos/dos.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/cybergraphics.h>
#include <proto/gadtools.h>
#include <libraries/gadtools.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#include <intuition/gadgetclass.h>
#include <intuition/extensions.h>
#include <intuition/sghooks.h>
#include <exec/lists.h>
#include <proto/diskfont.h>
#include <diskfont/diskfont.h>
#include <graphics/rpattr.h>
#include <graphics/text.h>
#include <cybergraphx/cybergraphics.h>
#include <proto/layers.h>
#include <graphics/regions.h>
#include <graphics/scale.h>
#else
#define QRX_MOS_HAVE_GUI 0
#endif

static uint32_t any_nop(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

/* GetAPen/GetBPen/GetOutlinePen/GetDrMd(rp A0): the guest RastPort's own fields (FgPen 25,
 * BgPen 26, AOlPen 27, DrawMode 28), which SetAPen/SetBPen/SetDrMd keep up to date */
static uint32_t g_getapen(qrx_mos_t *m) { return QRX_A(0) ? qrx_mos_rd8(m, QRX_A(0) + 25) : 0; }
static uint32_t g_getbpen(qrx_mos_t *m) { return QRX_A(0) ? qrx_mos_rd8(m, QRX_A(0) + 26) : 0; }
static uint32_t g_getolpen(qrx_mos_t *m) { return QRX_A(0) ? qrx_mos_rd8(m, QRX_A(0) + 27) : 0; }
static uint32_t g_getdrmd(qrx_mos_t *m) { return QRX_A(0) ? qrx_mos_rd8(m, QRX_A(0) + 28) : 0; }

/* "Workbench" names the system's main screen. In QRX OS One 64 that role is QRXDesktop's own
 * public screen ("QRX"), which it makes the default; AROS' Workbench screen lies behind it.
 * A program asking for "Workbench" (LumiGram's PUBSCREEN default) gets the default public
 * screen instead (NULL), as long as that is not the Workbench screen itself. */
const char *qrx_mos_pubscreen_name(const char *name)
{
#ifdef __AROS__
    char def[MAXPUBSCREENNAME + 1];
    const char *w = "workbench";
    int i;
    if (!name)
        return NULL;
    for (i = 0; w[i] && name[i] && (name[i] | 0x20) == w[i]; i++)
        ;
    if (w[i] || name[i])
        return name;
    def[0] = 0;
    GetDefaultPubScreen((UBYTE *)def);
    for (i = 0; w[i] && def[i] && (def[i] | 0x20) == w[i]; i++)
        ;
    return (w[i] || def[i]) ? NULL : name;
#else
    return name;
#endif
}

/* ------------------------------------------------------------- registry */

enum { K_WIN = 1, K_SCR, K_FONT, K_CM, K_BM, K_DRI, K_MENU, K_ITEM, K_VI, K_GAD, K_RP, K_LOCK,
       K_REG, K_LAYER, K_LI, K_SB };

/* host memory that lives as long as one registry entry (labels, lists) */
struct keep {
    struct keep *next;
    char data[];
};

typedef struct {
    int kind;
    uint32_t guest;
    void *host;
    uint32_t a, b, c;   /* WIN: rp, port, screen;  SCR: rp, cm, locks;
                           GAD: StringInfo, guest list, guest string copy */
    uint32_t flags;     /* OF_* */
    struct keep *keep;
} gobj_t;

#define OF_OWN 1u       /* opened by the guest: close it on cleanup */
#define OF_FOREIGN 2u   /* someone else's (a Zune window): never touch its port */
#define OF_CONTEXT 4u   /* a GadTools context gadget: FreeGadgets on cleanup */
#define OF_PLANAR 8u    /* a guest planar BitMap wrapped for the host */
#define OF_USERPORT 16u
#define OF_GALLOC 64u   /* BM: a planar BitMap AllocBitMap made in guest memory (struct and planes, one block) */
#define OF_IMPORT 32u   /* GAD: the program's own struct Gadget, rebuilt on the host (it keeps its memory) */ /* WIN: the IDCMP port is the program's (WA_UserPort), shared */

#define MAX_OBJ 2048

typedef struct {
    gobj_t obj[MAX_OBJ];
    uint32_t reply_port;   /* where replied guest IntuiMessages go */
    uint32_t windows;
    int warned_rp;
    uint32_t top;          /* obj[] slots in use lie below this (searches stop here) */
    uint32_t pumps;        /* qrx_mos_gui_pump calls: the windows' state is copied every 64th */
    int force;             /* the next pump empties the ports whatever the signals say */
    uint32_t req_w, req_h, req_d;   /* the size and depth the program asked for its last screen (SAGA) */
    uint32_t best_id, best_w, best_h, best_d;   /* the last BestCModeIDTagList: what was asked, what came */
    uint8_t best_cgx;      /* best_id came from cybergraphics' BestCModeIDTagList: an RTG (chunky) mode */
    int queried;           /* the program asked cybergraphics for a mode's or bitmap's real format */
    /* QRXOS3's planar screens (see planar_open): the guest's own bitplanes of a screen, shown
     * on the host screen whenever the program changed them */
    struct planar {
        uint32_t scr, gbm, shown;   /* the guest Screen, its BitMap, the BitMap shown now */
        uint16_t bpr, rows, w, h;
        uint8_t depth;
        uint8_t *snap;              /* the planes as last shown */
        struct RastPort *rp;        /* the host drawing into the shown planes (planar_rp) */
    } planar[4];
} gui_t;

/* QRXOS4's windows shown scaled down (qrx_os4_gfx.c, scaled_open): a mouse position in window
 * coordinates as the program sees it; NULL until such a window exists */
void (*qrx_mos_mouse_map)(qrx_mos_t *m, uint32_t gwin, int *x, int *y);
/* and its size (Width, Height) as the program sees it */
void (*qrx_mos_size_map)(qrx_mos_t *m, uint32_t gwin, int *w, int *h);

#if QRX_MOS_HAVE_GUI
static gui_t *gui(qrx_mos_t *m)
{
    if (!m->gui) {
        gui_t *g = (gui_t *)calloc(1, sizeof(gui_t));
        if (!g)
            return NULL;
        m->gui = g;
        g->reply_port = qrx_mos_perm(m, 34, 4);
        WR8(g->reply_port + 8, 4);
        WR8(g->reply_port + 14, 2);  /* PA_IGNORE */
        WR32(g->reply_port + 20, g->reply_port + 24);
        WR32(g->reply_port + 28, g->reply_port + 20);
    }
    return (gui_t *)m->gui;
}

static gobj_t *find_guest(qrx_mos_t *m, int kind, uint32_t guest)
{
    gui_t *g = gui(m);
    uint32_t i;
    if (!g || !guest)
        return NULL;
    for (i = 0; i < g->top; i++)
        if (g->obj[i].kind == kind && g->obj[i].guest == guest)
            return &g->obj[i];
    return NULL;
}

static gobj_t *find_host(qrx_mos_t *m, int kind, void *host)
{
    gui_t *g = gui(m);
    uint32_t i;
    if (!g || !host)
        return NULL;
    for (i = 0; i < g->top; i++)
        if (g->obj[i].kind == kind && g->obj[i].host == host)
            return &g->obj[i];
    return NULL;
}

static void *keep_alloc(gobj_t *o, size_t size)
{
    struct keep *k = (struct keep *)calloc(1, sizeof(*k) + size);
    if (!k)
        return NULL;
    k->next = o->keep;
    o->keep = k;
    return k->data;
}

static void drop_obj(gobj_t *o)
{
    while (o->keep) {
        struct keep *n = o->keep->next;
        free(o->keep);
        o->keep = n;
    }
    o->kind = 0;
}

static gobj_t *add_obj(qrx_mos_t *m, int kind, uint32_t guest, void *host)
{
    gui_t *g = gui(m);
    uint32_t i;
    if (!g)
        return NULL;
    for (i = 0; i < MAX_OBJ; i++) {
        if (!g->obj[i].kind) {
            memset(&g->obj[i], 0, sizeof(g->obj[i]));
            if (i >= g->top)
                g->top = i + 1u;
            g->obj[i].kind = kind;
            g->obj[i].guest = guest;
            g->obj[i].host = host;
            return &g->obj[i];
        }
    }
    return NULL;
}

static void guest_add_tail(qrx_mos_t *m, uint32_t list, uint32_t node)
{
    uint32_t pred = RD32(list + 8);
    WR32(node, list + 4);
    WR32(node + 4, pred);
    WR32(pred, node);
    WR32(list + 8, node);
}

static uint32_t guest_rem_head(qrx_mos_t *m, uint32_t list)
{
    uint32_t head = RD32(list), succ;
    if (!head || !(succ = RD32(head)))
        return 0;
    WR32(list, succ);
    WR32(succ + 4, list);
    return head;
}

/* A guest message port for a window: signal from the guest task. */
static uint32_t new_guest_port(qrx_mos_t *m)
{
    uint32_t port = qrx_mos_alloc(m, 34, MEMF_CLEAR), i;
    int sig = -1;
    if (!port)
        return 0;
    for (i = 31; i >= 16; i--) {
        if (!(m->sig_alloc & (1u << i))) {
            sig = (int)i;
            break;
        }
    }
    if (sig < 0) {
        qrx_mos_dealloc(m, port);
        return 0;
    }
    m->sig_alloc |= 1u << sig;
    WR32(m->process + 18, m->sig_alloc);
    WR8(port + 8, 4);
    WR8(port + 15, sig);
    WR32(port + 16, m->process);
    WR32(port + 20, port + 24);
    WR32(port + 28, port + 20);
    WR8(port + 32, 5);
    return port;
}

#endif

int qrx_mos_gui_reply(qrx_mos_t *m, uint32_t msg)
{
    gui_t *g = (gui_t *)m->gui;
    if (!g || RD32(msg + 14) != g->reply_port)
        return 0;
    qrx_mos_dealloc(m, msg);
    return 1;
}

int qrx_mos_gui_active(qrx_mos_t *m)
{
    gui_t *g = (gui_t *)m->gui;
    return (g && g->windows) || qrx_mos_mui_active(m);
}

#if QRX_MOS_HAVE_GUI

#define G(p) ((p) ? (void *)(m->mem + (p)) : NULL)

/* Opened on first use, not by AROS' autoinit: QRXMorphOS also runs on a
 * system without graphics, where these libraries are missing. */
struct IntuitionBase *IntuitionBase;
struct GfxBase *GfxBase;
struct Library *CyberGfxBase;
struct Library *GadToolsBase;
struct Library *DiskfontBase;
struct Library *LayersBase;

static int libs_ok(qrx_mos_t *m)
{
    static int tried;
    if (!tried) {
        tried = 1;
        IntuitionBase = (struct IntuitionBase *)OpenLibrary((CONST_STRPTR)"intuition.library", 39);
        GfxBase = (struct GfxBase *)OpenLibrary((CONST_STRPTR)"graphics.library", 39);
        CyberGfxBase = OpenLibrary((CONST_STRPTR)"cybergraphics.library", 40);
        GadToolsBase = OpenLibrary((CONST_STRPTR)"gadtools.library", 39);
        DiskfontBase = OpenLibrary((CONST_STRPTR)"diskfont.library", 39);
        LayersBase = OpenLibrary((CONST_STRPTR)"layers.library", 39);
        if ((!IntuitionBase || !GfxBase) && m->trace)
            qrx_mos_log(m, "no intuition/graphics in this system: no windows");
    }
    return IntuitionBase && GfxBase;
}

/* ------------------------------------------------------------- mirrors */

static uint32_t font_mirror(qrx_mos_t *m, struct TextFont *tf)
{
    gobj_t *o;
    uint32_t f;
    const char *name;
    if (!tf)
        return 0;
    if ((o = find_host(m, K_FONT, tf)) != NULL)
        return o->guest;
    f = qrx_mos_alloc(m, 64, MEMF_CLEAR);
    if (!f)
        return 0;
    name = tf->tf_Message.mn_Node.ln_Name;
    WR8(f + 8, 12); /* NT_FONT */
    if (name) {
        uint32_t n = qrx_mos_alloc(m, (uint32_t)strlen(name) + 1u, MEMF_CLEAR);
        qrx_mos_put(m, n, name, (uint32_t)strlen(name));
        WR32(f + 10, n);
    }
    WR16(f + 20, tf->tf_YSize);
    WR8(f + 22, tf->tf_Style);
    WR8(f + 23, tf->tf_Flags);
    WR16(f + 24, tf->tf_XSize);
    WR16(f + 26, tf->tf_Baseline);
    WR16(f + 28, tf->tf_BoldSmear);
    WR8(f + 32, tf->tf_LoChar);
    WR8(f + 33, tf->tf_HiChar);
    add_obj(m, K_FONT, f, tf);
    return f;
}

static uint32_t token(qrx_mos_t *m, int kind, void *host, uint32_t size)
{
    gobj_t *o = find_host(m, kind, host);
    uint32_t t;
    if (!host)
        return 0;
    if (o)
        return o->guest;
    t = qrx_mos_alloc(m, size, MEMF_CLEAR);
    if (t)
        add_obj(m, kind, t, host);
    return t;
}

static uint32_t planar_bm_of_host(qrx_mos_t *m, struct BitMap *bm);

static void sync_rp(qrx_mos_t *m, uint32_t grp, struct RastPort *rp)
{
    uint32_t pbm;
    if (!grp || !rp)
        return;
    /* on a planar screen the RastPort's BitMap is the planes shown: programs that write
     * rp->BitMap->Planes[] themselves (Xtracker 2) draw where the picture comes from */
    if ((pbm = planar_bm_of_host(m, rp->BitMap)) != 0)
        WR32(grp + 4, pbm);
    else
        WR32(grp + 4, token(m, K_BM, rp->BitMap, 40));
    WR8(grp + 25, GetAPen(rp));
    WR8(grp + 26, GetBPen(rp));
    WR8(grp + 28, GetDrMd(rp));
    WR16(grp + 36, rp->cp_x);
    WR16(grp + 38, rp->cp_y);
    WR32(grp + 52, font_mirror(m, rp->Font));
    WR16(grp + 58, rp->TxHeight);
    WR16(grp + 60, rp->TxWidth);
    WR16(grp + 62, rp->TxBaseline);
}

/* the visible fields of a guest struct BitMap (40 bytes) */
static void sync_bm(qrx_mos_t *m, uint32_t gbm, struct BitMap *bm)
{
    ULONG w = GetBitMapAttr(bm, BMA_WIDTH), d = GetBitMapAttr(bm, BMA_DEPTH);
    WR16(gbm + 0, ((w + 15) >> 4) * 2);
    WR16(gbm + 2, GetBitMapAttr(bm, BMA_HEIGHT));
    WR8(gbm + 4, GetBitMapAttr(bm, BMA_FLAGS));
    WR8(gbm + 5, d > 8 ? 8 : d);
}

static uint32_t screen_mirror(qrx_mos_t *m, struct Screen *s)
{
    gobj_t *o = find_host(m, K_SCR, s);
    uint32_t g, ta, cm;
    if (!s)
        return 0;
    if (o)
        return o->guest;
    g = qrx_mos_alloc(m, 400, MEMF_CLEAR);
    if (!g)
        return 0;
    WR16(g + 8, s->LeftEdge);
    WR16(g + 10, s->TopEdge);
    WR16(g + 12, s->Width);
    WR16(g + 14, s->Height);
    WR16(g + 16, s->MouseY);
    WR16(g + 18, s->MouseX);
    WR16(g + 20, s->Flags);
    WR8(g + 30, s->BarHeight);
    WR8(g + 31, s->BarVBorder);
    WR8(g + 32, s->BarHBorder);
    WR8(g + 33, s->MenuVBorder);
    WR8(g + 34, s->MenuHBorder);
    WR8(g + 35, s->WBorTop);
    WR8(g + 36, s->WBorLeft);
    WR8(g + 37, s->WBorRight);
    WR8(g + 38, s->WBorBottom);
    if (s->Font) { /* struct TextAttr */
        ta = qrx_mos_alloc(m, 8 + 64, MEMF_CLEAR);
        if (ta && s->Font->ta_Name) {
            qrx_mos_put(m, ta + 8, s->Font->ta_Name, (uint32_t)strnlen((const char *)s->Font->ta_Name, 63));
            WR32(ta, ta + 8);
        }
        WR16(ta + 4, s->Font->ta_YSize);
        WR8(ta + 6, s->Font->ta_Style);
        WR8(ta + 7, s->Font->ta_Flags);
        WR32(g + 40, ta);
    }
    cm = token(m, K_CM, s->ViewPort.ColorMap, 64);
    WR32(g + 44 + 4, cm);             /* ViewPort.ColorMap */
    if (s->RastPort.BitMap && !find_host(m, K_BM, s->RastPort.BitMap)) {
        /* struct BitMap embedded at 184: the screen's bitmap for the guest */
        add_obj(m, K_BM, g + 184, s->RastPort.BitMap);
        sync_bm(m, g + 184, s->RastPort.BitMap);
    }
    sync_rp(m, g + 84, &s->RastPort);  /* Screen.RastPort */
    {
        /* Screen.FirstGadget (326): the screen's depth gadget, as a copy of the real one (its
         * size); DTView2 walks this list for it to know the title bar's gadget size and looped
         * forever on an empty list */
        uint32_t gg = qrx_mos_alloc(m, 44, MEMF_CLEAR);
        struct Gadget *hg;
        UWORD gw = 0, gh = 0;
        for (hg = s->FirstGadget; hg; hg = hg->NextGadget)
            if ((hg->GadgetType & GTYP_SYSTYPEMASK) == GTYP_SDEPTH) {
                gw = (UWORD)hg->Width;
                gh = (UWORD)hg->Height;
                break;
            }
        if (gg) {
            WR16(gg + 4, s->Width - (gw ? gw : 23));        /* LeftEdge */
            WR16(gg + 8, gw ? gw : 23);
            WR16(gg + 10, gh ? gh : s->BarHeight + 1);
            WR16(gg + 12, 0x0010);                          /* GFLG_RELRIGHT */
            WR16(gg + 14, 0x0001);                          /* GACT_RELVERIFY */
            WR16(gg + 16, 0x8000 | 0x4000 | 0x0040);        /* GTYP_SYSGADGET | SCRGADGET | SDEPTH */
            WR32(g + 326, gg);
        }
    }
    o = add_obj(m, K_SCR, g, s);
    if (o) {
        o->a = g + 84;
        o->b = cm;
    }
    return g;
}

static void sync_window(qrx_mos_t *m, uint32_t gw, struct Window *w)
{
    int mx = w->MouseX, my = w->MouseY, gx = w->GZZMouseX, gy = w->GZZMouseY;
    int ww = w->Width, wh = w->Height, gzw = w->GZZWidth, gzh = w->GZZHeight;
    if (qrx_mos_mouse_map) {
        qrx_mos_mouse_map(m, gw, &mx, &my);
        gx = mx - w->BorderLeft;
        gy = my - w->BorderTop;
    }
    if (qrx_mos_size_map) {
        qrx_mos_size_map(m, gw, &ww, &wh);
        gzw = ww - w->BorderLeft - w->BorderRight;
        gzh = wh - w->BorderTop - w->BorderBottom;
    }
    WR16(gw + 4, w->LeftEdge);
    WR16(gw + 6, w->TopEdge);
    WR16(gw + 8, ww);
    WR16(gw + 10, wh);
    WR16(gw + 12, my);
    WR16(gw + 14, mx);
    WR16(gw + 16, w->MinWidth);
    WR16(gw + 18, w->MinHeight);
    WR16(gw + 20, w->MaxWidth);
    WR16(gw + 22, w->MaxHeight);
    WR32(gw + 24, (uint32_t)w->Flags);
    WR8(gw + 54, w->BorderLeft);
    WR8(gw + 55, w->BorderTop);
    WR8(gw + 56, w->BorderRight);
    WR8(gw + 57, w->BorderBottom);
    WR32(gw + 82, (uint32_t)w->IDCMPFlags);
    WR16(gw + 108, gx);
    WR16(gw + 110, gy);
    WR16(gw + 112, gzw);
    WR16(gw + 114, gzh);
}

/* A plane pointer of a guest planar bitmap: NULL is a plane of 0 bits and -1 one of 1 bits, as
 * the blitter takes them (DOpus 5 gives its images of few colours 8 planes so) */
static UBYTE *gp_zeros, *gp_ones;   /* the planes of 0 and of 1 bits: never written */

static PLANEPTR guest_plane(qrx_mos_t *m, uint32_t p, uint32_t size)
{
#define zeros gp_zeros
#define ones gp_ones
    static uint32_t have;
    if (p && p != 0xFFFFFFFFu)
        return (PLANEPTR)G(p);
    if (size > have) {
        UBYTE *z = (UBYTE *)realloc(zeros, size), *o;
        if (!z)
            return NULL;
        zeros = z;
        if (!(o = (UBYTE *)realloc(ones, size)))
            return NULL;
        ones = o;
        memset(zeros, 0, size);
        memset(ones, 0xFF, size);
        have = size;
    }
    return (PLANEPTR)(p ? ones : zeros);
#undef zeros
#undef ones
}

/* A guest struct BitMap the host does not know: a planar bitmap the
 * program built itself (InitBitMap, AllocRaster).  The host gets a struct
 * BitMap whose planes point into guest memory. */
static struct BitMap *wrap_planar(qrx_mos_t *m, uint32_t gbm)
{
    UWORD bpr, rows;
    UBYTE depth;
    struct BitMap *bm;
    gobj_t *o;
    int i;
    if (!gbm || !qrx_mos_valid(m, gbm, 40))
        return NULL;
    bpr = RD16(gbm);
    rows = RD16(gbm + 2);
    depth = qrx_mos_rd8(m, gbm + 5);
    if (!bpr || !rows || !depth || depth > 8)
        return NULL;
    for (i = 0; i < depth; i++) {
        uint32_t p = RD32(gbm + 8 + i * 4);
        if (p && p != 0xFFFFFFFFu && !qrx_mos_valid(m, p, (uint32_t)bpr * rows))
            return NULL;
    }
    o = add_obj(m, K_BM, gbm, NULL);
    if (!o)
        return NULL;
    bm = (struct BitMap *)keep_alloc(o, sizeof(*bm));
    if (!bm) {
        drop_obj(o);
        return NULL;
    }
    InitBitMap(bm, depth, bpr * 8, rows);
    o->host = bm;
    o->flags |= OF_PLANAR;
    return bm;
}

/* the pens of the last WriteChunkyPixels (g_readpixel); gfx_ops counts the uses of its BitMap
 * since, through a RastPort or directly: the copy holds only while nothing else drew there */
static struct { uint32_t gbm, stamp; int32_t x0, y0, w, h; uint8_t *pen; } wcp;
static uint32_t gfx_ops;

static struct BitMap *host_bm(qrx_mos_t *m, uint32_t gbm)
{
    if (gbm && gbm == wcp.gbm)
        gfx_ops++;
    gobj_t *o = find_guest(m, K_BM, gbm);
    if (o && (o->flags & OF_PLANAR)) {
        /* the program may swap or allocate its planes at any time */
        struct BitMap *bm = (struct BitMap *)o->host;
        int i;
        bm->BytesPerRow = RD16(gbm);
        bm->Rows = RD16(gbm + 2);
        if (qrx_mos_rd8(m, gbm + 5) && qrx_mos_rd8(m, gbm + 5) <= 8)
            bm->Depth = qrx_mos_rd8(m, gbm + 5);   /* InitBitMap() again on the same struct */
        for (i = 0; i < bm->Depth && i < 8; i++)
            bm->Planes[i] = guest_plane(m, RD32(gbm + 8 + i * 4), (uint32_t)bm->BytesPerRow * bm->Rows);
        return bm;
    }
    if (o)
        return (struct BitMap *)o->host;
    if (wrap_planar(m, gbm))
        return host_bm(m, gbm);
    return NULL;
}

/* The pens, mode and font of a guest RastPort the host draws through. */
static void rp_from_guest(qrx_mos_t *m, uint32_t grp, struct RastPort *rp)
{
    gobj_t *f = find_guest(m, K_FONT, RD32(grp + 52));
    SetABPenDrMd(rp, qrx_mos_rd8(m, grp + 25), qrx_mos_rd8(m, grp + 26), qrx_mos_rd8(m, grp + 28));
    if (f)
        SetFont(rp, (struct TextFont *)f->host);
    Move(rp, (WORD)RD16(grp + 36), (WORD)RD16(grp + 38));
}

static struct Layer *host_layer(qrx_mos_t *m, uint32_t gl);

static struct planar *planar_of_bm(qrx_mos_t *m, uint32_t gbm);

/* The RastPort the host draws with for a window's or screen's RastPort (grp) on a planar screen:
 * one on the planes shown (so Text, RectFill and the program's own plane writes end up in the
 * same picture), its pens and font taken from the host's (hrp) when made. NULL: not planar, or
 * a window not at the screen's corner (a RastPort without a layer has no offset). */
static struct RastPort *planar_rp(qrx_mos_t *m, uint32_t grp, struct RastPort *hrp)
{
    uint32_t gbm = RD32(grp + 4);
    struct planar *p = planar_of_bm(m, gbm);
    struct BitMap *bm;
    if (!p || !hrp || (hrp->Layer && (hrp->Layer->bounds.MinX || hrp->Layer->bounds.MinY)))
        return NULL;
    bm = host_bm(m, gbm);
    if (!bm)
        return NULL;
    if (!p->rp) {
        p->rp = (struct RastPort *)calloc(1, sizeof(*p->rp));
        if (!p->rp)
            return NULL;
        InitRastPort(p->rp);
        if (hrp->Font)
            SetFont(p->rp, hrp->Font);
        SetABPenDrMd(p->rp, GetAPen(hrp), GetBPen(hrp), GetDrMd(hrp));
    }
    p->rp->BitMap = bm;
    return p->rp;
}

/* nobm: a RastPort without a bitmap will do (InitRastPort() and SetFont() only: the text
 * functions measure with it, as AmigaOS 3 programs do) */
static struct RastPort *host_rp_ex(qrx_mos_t *m, uint32_t grp, int nobm)
{
    gui_t *g = gui(m);
    if (!nobm && grp && wcp.gbm && qrx_mos_valid(m, grp, 8) && RD32(grp + 4) == wcp.gbm)
        gfx_ops++;
    uint32_t i;
    struct BitMap *bm;
    struct RastPort *rp;
    gobj_t *o;
    if (!g || !grp)
        return NULL;
    for (i = 0; i < g->top; i++) {
        o = &g->obj[i];
        if (o->kind == K_WIN && o->a == grp) {
            rp = planar_rp(m, grp, ((struct Window *)o->host)->RPort);
            return rp ? rp : ((struct Window *)o->host)->RPort;
        }
        if (o->kind == K_SCR && o->a == grp) {
            rp = planar_rp(m, grp, &((struct Screen *)o->host)->RastPort);
            return rp ? rp : &((struct Screen *)o->host)->RastPort;
        }
        if (o->kind == K_RP && o->guest == grp) {
            rp = (struct RastPort *)o->host;
            if (o->flags & OF_OWN) {
                /* a RastPort in guest memory on a guest bitmap: it may have
                 * been pointed at another bitmap since */
                bm = host_bm(m, RD32(grp + 4));
                if (!bm && !(nobm && !RD32(grp + 4)))
                    return NULL;
                rp->BitMap = bm;
                rp->Layer = host_layer(m, RD32(grp));
            }
            return rp;
        }
    }
    /* InitRastPort(&rp); rp.BitMap = AllocBitMap(...) */
    bm = host_bm(m, RD32(grp + 4));
    if ((bm || (nobm && !RD32(grp + 4))) && (o = add_obj(m, K_RP, grp, NULL)) != NULL &&
        (rp = (struct RastPort *)keep_alloc(o, sizeof(*rp))) != NULL) {
        InitRastPort(rp);
        rp->BitMap = bm;
        /* a copy of a window's RastPort (DOpus 5's listers draw through one): its rp_Layer is
         * the window's WLayer token, and the drawing goes into that window's layer */
        rp->Layer = host_layer(m, RD32(grp));
        rp_from_guest(m, grp, rp);
        o->host = rp;
        o->flags |= OF_OWN;
        return rp;
    }
    if (!g->warned_rp) {
        g->warned_rp = 1;
        uint32_t gb = RD32(grp + 4);
        qrx_mos_log(m, "graphics on an unknown RastPort (0x%08x, bitmap 0x%08x: %u bytes x %u rows, depth %u, planes %08x %08x)",
                    grp, gb, gb && qrx_mos_valid(m, gb, 16) ? RD16(gb) : 0u, gb && qrx_mos_valid(m, gb, 16) ? RD16(gb + 2) : 0u,
                    gb && qrx_mos_valid(m, gb, 16) ? (unsigned)qrx_mos_rd8(m, gb + 5) : 0u,
                    gb && qrx_mos_valid(m, gb, 16) ? RD32(gb + 8) : 0u, gb && qrx_mos_valid(m, gb, 16) ? RD32(gb + 12) : 0u);
    }
    return NULL;
}

static struct RastPort *host_rp(qrx_mos_t *m, uint32_t grp)
{
    return host_rp_ex(m, grp, 0);
}

static struct Window *host_win(qrx_mos_t *m, uint32_t gw)
{
    gobj_t *o = find_guest(m, K_WIN, gw);
    return o ? (struct Window *)o->host : NULL;
}

/* the AROS window of a guest window (QRXOS4's mesa.library presents its frames there) */
void *qrx_mos_gui_host_window(qrx_mos_t *m, uint32_t gw)
{
    return host_win(m, gw);
}

/* the AROS TextFont of a guest one (QRXOS4 draws Text() into its own bitmaps with it) */
void *qrx_mos_gui_host_font(qrx_mos_t *m, uint32_t gtf)
{
    gobj_t *o = gtf ? find_guest(m, K_FONT, gtf) : NULL;
    return o ? o->host : NULL;
}

static struct Screen *host_scr(qrx_mos_t *m, uint32_t gs)
{
    gobj_t *o = find_guest(m, K_SCR, gs);
    return o ? (struct Screen *)o->host : NULL;
}

/* a screen in the public screen list (AROS' OpenWindow checks that for WA_PubScreen) */
static int is_public_screen(struct Screen *scr)
{
    struct List *l = LockPubScreenList();
    struct Node *nd;
    int found = 0;
    for (nd = l ? l->lh_Head : NULL; nd && nd->ln_Succ; nd = nd->ln_Succ)
        if (((struct PubScreenNode *)nd)->psn_Screen == scr) {
            found = 1;
            break;
        }
    UnlockPubScreenList();
    return found;
}

static void sync_menus(qrx_mos_t *m, struct Menu *h);
static struct Gadget *host_gad(qrx_mos_t *m, uint32_t g);
static void sync_gadget(qrx_mos_t *m, gobj_t *o);
static struct Gadget *host_chain(qrx_mos_t *m, uint32_t g, int32_t count);
static struct TextAttr *host_textattr(qrx_mos_t *m, gobj_t *o, uint32_t gta);

/* ---------------------------------------------------------------- IDCMP */

static void deliver(qrx_mos_t *m, gobj_t *o, struct IntuiMessage *im)
{
    gui_t *g = gui(m);
    uint32_t port = o->b, msg;
    if (!port)
        return;
    msg = qrx_mos_alloc(m, 52, MEMF_CLEAR);
    if (!msg)
        return;
    WR8(msg + 8, 5);                 /* NT_MESSAGE */
    WR32(msg + 14, g->reply_port);
    WR16(msg + 18, 52);
    WR32(msg + 20, (uint32_t)im->Class);
    WR16(msg + 24, im->Code);
    WR16(msg + 26, im->Qualifier);
    {   /* IAddress: a gadget's mirror */
        gobj_t *ga = (im->Class & (IDCMP_GADGETUP | IDCMP_GADGETDOWN | IDCMP_MOUSEMOVE))
                         ? find_host(m, K_GAD, im->IAddress) : NULL;
        if (ga)
            sync_gadget(m, ga);
        WR32(msg + 28, ga ? ga->guest : 0);
    }
    {
        int mx = im->MouseX, my = im->MouseY;
        /* relative mouse moves (DELTAMOVE) stay as they are */
        if (qrx_mos_mouse_map && !(im->Class == IDCMP_MOUSEMOVE && im->IDCMPWindow && (im->IDCMPWindow->IDCMPFlags & IDCMP_DELTAMOVE)))
            qrx_mos_mouse_map(m, o->guest, &mx, &my);
        WR16(msg + 32, mx);
        WR16(msg + 34, my);
    }
    WR32(msg + 36, (uint32_t)im->Seconds);
    WR32(msg + 40, (uint32_t)im->Micros);
    WR32(msg + 44, o->guest);
    if (m->trace)
        qrx_mos_log(m, "IDCMP 0x%08x code %u at %d,%d to window 0x%08x", (unsigned)im->Class, im->Code,
                    im->MouseX, im->MouseY, o->guest);
    guest_add_tail(m, port + 20, msg);
    qrx_mos_signal(m, RD32(port + 16), 1u << (qrx_mos_rd8(m, port + 15) & 31u));
}

/* A message intuition did not send, to a guest window's port: IDCMP_IDCMPUPDATE of a datatype
 * object (QRXOS3's AddDTObject: DTA_Sync when the picture is laid out). IAddress is a copy of
 * tags (n tag/value pairs plus TAG_DONE) in the message's own memory. */
int qrx_mos_gui_post(qrx_mos_t *m, uint32_t gwin, uint32_t cls, uint16_t code, const uint32_t *tags, unsigned n)
{
    gui_t *g = gui(m);
    gobj_t *o = g ? find_guest(m, K_WIN, gwin) : NULL;
    uint32_t port, msg, i;
    if (!o || !(port = o->b))
        return 0;
    msg = qrx_mos_alloc(m, 52 + 8 * (n + 1), MEMF_CLEAR);
    if (!msg)
        return 0;
    WR8(msg + 8, 5);                 /* NT_MESSAGE */
    WR32(msg + 14, g->reply_port);
    WR16(msg + 18, 52);
    WR32(msg + 20, cls);
    WR16(msg + 24, code);
    for (i = 0; i < 2 * n; i++)
        WR32(msg + 52 + 4 * i, tags[i]);
    WR32(msg + 28, n ? msg + 52 : 0);
    WR32(msg + 44, gwin);
    if (m->trace)
        qrx_mos_log(m, "IDCMP 0x%08x (posted) to window 0x%08x", (unsigned)cls, gwin);
    guest_add_tail(m, port + 20, msg);
    qrx_mos_signal(m, RD32(port + 16), 1u << (qrx_mos_rd8(m, port + 15) & 31u));
    return 1;
}

/* QRX_MOS_GUIDEBUG: the windows' host messages and state in the log (read once: getenv goes through
 * dos.library on AROS) */
static int gui_debug = -1;

static void chip_key_push(qrx_mos_t *m, unsigned code);   /* (the chips' keyboard, below) */
static void chip_button(unsigned code);
static int chip_dx, chip_dy;                /* (tentative: defined with the chips' input below) */

/* Intuition's rules for a program that is slow to take its messages: no new INTUITICKS while
 * one still waits at the port, and no more than WA_MouseQueue (5) MOUSEMOVEs. The host's
 * Intuition keeps them for its own port, which is answered at once, so they are kept here for
 * the guest's port (Wesnoth drew its title screen slower than the ticks came, and a click
 * waited behind thousands of them). */
static int guest_port_full(qrx_mos_t *m, uint32_t port, uint32_t gwin, uint32_t cls)
{
    uint32_t nd, k = 0, same = 0;
    if (cls != IDCMP_INTUITICKS && cls != IDCMP_MOUSEMOVE)
        return 0;
    if (!port)
        return 0;
    for (nd = RD32(port + 20); nd && RD32(nd) && k < 100000; nd = RD32(nd), k++)
        if (RD32(nd + 20) == cls && RD32(nd + 44) == gwin)
            same++;
    return cls == IDCMP_INTUITICKS ? same >= 1 : same >= 5;
}

int qrx_mos_gui_pump(qrx_mos_t *m)
{
    gui_t *g = (gui_t *)m->gui;
    uint32_t i, n = 0, msg;
    ULONG mask = 0;
    int sync;
    if (!g)
        return 0;
    while ((msg = guest_rem_head(m, g->reply_port + 20)) != 0)
        qrx_mos_dealloc(m, msg);
    /* GetMsg, WaitPort and the scheduler come here very often: only when a
     * window's port has signalled is there something to take (the signal
     * is cleared before the ports are emptied, so nothing that arrives in
     * between is missed); the windows' state is copied every 64th call */
    sync = (++g->pumps & 63u) == 0;
    if (sync) {
        /* QRX_MOS_TESTKEYS="seconds:rawkey,...": a key pressed and let go at those times since
         * the first window opened, as IDCMP_RAWKEY to the newest window that takes RAWKEY (tests
         * of programs on their own screens, where no one types) */
        static const char *tk;
        static int tk_read;
        static uint64_t tk_t0;
        if (!tk_read) {
            tk_read = 1;
            tk = getenv("QRX_MOS_TESTKEYS");
        }
        while (tk && *tk) {
            char *e;
            double at = strtod(tk, &e);
            gobj_t *w = NULL;
            uint32_t k;
            for (k = 0; k < g->top; k++)
                if (g->obj[k].kind == K_WIN && g->obj[k].host &&
                    (((struct Window *)g->obj[k].host)->IDCMPFlags & IDCMP_RAWKEY))
                    w = &g->obj[k];
            if (!w || *e != ':')
                break;
            if (!tk_t0)
                tk_t0 = qrx_mos_now_ms();
            if ((uint64_t)(at * 1000.0) > qrx_mos_now_ms() - tk_t0)
                break;
            {
                struct IntuiMessage im;
                memset(&im, 0, sizeof(im));
                im.Class = IDCMP_RAWKEY;
                im.Code = (UWORD)(strtoul(e + 1, &e, 0) & 0x7F);
                deliver(m, w, &im);
                im.Code |= 0x80;
                deliver(m, w, &im);
            }
            tk = *e == ',' ? e + 1 : e;
        }
    }
    if (gui_debug < 0)
        gui_debug = getenv("QRX_MOS_GUIDEBUG") != NULL;
    if ((g->pumps & 0xFFu) == 0 && gui_debug) {
        /* who has the input: the window under the pointer and the active one, per screen */
        struct Window *aw = IntuitionBase ? ((struct IntuitionBase *)IntuitionBase)->ActiveWindow : NULL;
        struct Screen *fs = IntuitionBase ? ((struct IntuitionBase *)IntuitionBase)->FirstScreen : NULL;
        for (; fs; fs = fs->NextScreen) {
            struct Layer *l = WhichLayer(&fs->LayerInfo, fs->MouseX, fs->MouseY);
            struct Window *uw = l ? (struct Window *)l->Window : NULL;
            qrx_mos_log(m, "gui: screen \"%s\": pointer %d,%d over \"%s\", active \"%s\"",
                        fs->Title ? (const char *)fs->Title : "", fs->MouseX, fs->MouseY,
                        uw && uw->Title ? (const char *)uw->Title : uw ? "(untitled)" : "-",
                        aw && aw->Title ? (const char *)aw->Title : aw ? "(untitled)" : "-");
        }
    }
    if ((g->pumps & 0xFFFu) == 0 && gui_debug)
        for (i = 0; i < g->top; i++) {
            gobj_t *o = &g->obj[i];
            if (o->kind == K_WIN && o->host) {
                struct Window *w = (struct Window *)o->host;
                qrx_mos_log(m, "gui: window \"%s\" at %d,%d %dx%d IDCMP 0x%08lx flags 0x%08lx port %p sig %d req %p",
                            w->Title ? (const char *)w->Title : "", w->LeftEdge, w->TopEdge, w->Width, w->Height,
                            (unsigned long)w->IDCMPFlags, (unsigned long)w->Flags, (void *)w->UserPort,
                            w->UserPort ? w->UserPort->mp_SigBit : -1, (void *)w->FirstRequest);
            }
        }
    for (i = 0; i < g->top; i++) {
        gobj_t *o = &g->obj[i];
        if (o->kind == K_WIN && !(o->flags & OF_FOREIGN) && ((struct Window *)o->host)->UserPort)
            mask |= 1UL << ((struct Window *)o->host)->UserPort->mp_SigBit;
    }
    if (!mask)
        return 0;
    /* (a plain read first: SetSignal disables interrupts, which costs on two cores) */
    static struct Task *self;
    if (!self)
        self = FindTask(NULL);                      /* (QRXMorphOS is one AROS task) */
    if (!(self->tc_SigRecvd & mask) && !sync && !g->force)
        return 0;
    SetSignal(0, mask);
    g->force = 0;
    for (i = 0; i < g->top; i++) {
        gobj_t *o = &g->obj[i];
        struct Window *w;
        struct IntuiMessage *im;
        if (o->kind != K_WIN)
            continue;
        w = (struct Window *)o->host;
        if (!w->UserPort)
            continue;
        if (o->flags & OF_FOREIGN)
            continue;
        if (m->n_in_handlers && (w->IDCMPFlags & (IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE)) != (IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE)) {
            /* input.device's handlers hear the mouse: the window reports it (to them only, unless
             * the program asked for it) */
            ModifyIDCMP(w, w->IDCMPFlags | IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE);
            ReportMouse(TRUE, w);
        }
        /* GT_GetIMsg: GadTools turns gadget clicks into proper messages */
        while ((im = GadToolsBase ? GT_GetIMsg(w->UserPort)
                                  : (struct IntuiMessage *)GetMsg(w->UserPort)) != NULL) {
            if (gui_debug)
                qrx_mos_log(m, "gui: host IDCMP 0x%08lx code %u at %d,%d for window 0x%08x (\"%s\")",
                            (unsigned long)im->Class, (unsigned)im->Code, im->MouseX, im->MouseY, o->guest,
                            w->Title ? (const char *)w->Title : "");
            if (im->Class == IDCMP_MENUPICK && w->MenuStrip)
                sync_menus(m, w->MenuStrip);   /* CHECKED and NextSelect */
            if (im->Class == IDCMP_MOUSEBUTTONS)
                chip_button(im->Code);          /* (input.device's handlers hear them too) */
            if (im->Class == IDCMP_MOUSEMOVE) { /* and the movement, from where the pointer was */
                static int lx = -1, ly;
                int ax = im->MouseX + w->LeftEdge, ay = im->MouseY + w->TopEdge;
                if (lx >= 0)
                    chip_dx += ax - lx, chip_dy += ay - ly;
                lx = ax, ly = ay;
            }
            if (im->Class == IDCMP_RAWKEY && im->Code < 0xE0) {
                chip_key_push(m, im->Code);
                m->key_qual = im->Qualifier;
                m->last_key = im->Code;
            }
            if (((im->Class != IDCMP_RAWKEY && im->Class != IDCMP_MOUSEBUTTONS && im->Class != IDCMP_MOUSEMOVE) ||
                 (RD32(o->guest + 82) & im->Class)) && !guest_port_full(m, o->b, o->guest, im->Class)) {
                deliver(m, o, im);
                if (gui_debug && im->Class == IDCMP_MOUSEBUTTONS) {
                    /* whether the program takes its messages: how many wait at its port */
                    uint32_t port = RD32(o->guest + 86), nd = port ? RD32(port + 20) : 0, k = 0;
                    while (nd && RD32(nd) && k < 100000)
                        nd = RD32(nd), k++;
                    qrx_mos_log(m, "gui: %u messages wait at the port of window 0x%08x", (unsigned)k, o->guest);
                }
            }
            if (GadToolsBase)
                GT_ReplyIMsg(im);
            else
                ReplyMsg((struct Message *)im);
            n++;
            sync = 1;
        }
        if (sync) {
            sync_window(m, o->guest, w);
            if (gui_debug && qrx_mos_mouse_map) {     /* a scaled window (QRXOS4): when it moved */
                static int lmx = -32768, lmy;
                if (w->MouseX != lmx || w->MouseY != lmy)
                    qrx_mos_log(m, "gui: window mouse %d,%d, the program's %d,%d", w->MouseX, w->MouseY,
                                (int16_t)RD16(o->guest + 14), (int16_t)RD16(o->guest + 12));
                lmx = w->MouseX;
                lmy = w->MouseY;
            }
        }
    }
    return (int)n;
}

/* debugging (QRX_MOS_MUISIGLOG): the messages waiting at the ports of windows the program did
 * not open itself (Zune's), without taking them */
void qrx_mos_gui_peek_foreign(qrx_mos_t *m)
{
    gui_t *g = (gui_t *)m->gui;
    uint32_t i;
    {
        struct IntuitionBase *ib = (struct IntuitionBase *)IntuitionBase;
        static int last_x = -1, last_y = -1;
        if (ib && (ib->MouseX != last_x || ib->MouseY != last_y)) {
            last_x = ib->MouseX;
            last_y = ib->MouseY;
            qrx_mos_log(m, "gui: pointer %d,%d, active window \"%s\"", last_x, last_y,
                        ib->ActiveWindow && ib->ActiveWindow->Title ? (const char *)ib->ActiveWindow->Title : "");
        }
    }
    for (i = 0; g && i < g->top; i++) {
        gobj_t *o = &g->obj[i];
        struct Window *w = (struct Window *)o->host;
        struct Node *n;
        if (o->kind != K_WIN || !(o->flags & OF_FOREIGN) || !w || !w->UserPort)
            continue;
        Forbid();
        for (n = w->UserPort->mp_MsgList.lh_Head; n && n->ln_Succ; n = n->ln_Succ) {
            struct IntuiMessage *im = (struct IntuiMessage *)n;
            if (im->Class != IDCMP_INTUITICKS)
                qrx_mos_log(m, "gui: Zune's port: IDCMP 0x%08lx code %u at %d,%d window \"%s\"",
                            (unsigned long)im->Class, (unsigned)im->Code, im->MouseX, im->MouseY,
                            im->IDCMPWindow && im->IDCMPWindow->Title ? (const char *)im->IDCMPWindow->Title : "");
        }
        Permit();
    }
}

int qrx_mos_gui_wait(qrx_mos_t *m)
{
    gui_t *g = (gui_t *)m->gui;
    ULONG mask = qrx_mos_mui_sigmask(m), got;
    uint32_t i;
    for (i = 0; g && i < MAX_OBJ; i++) {
        gobj_t *o = &g->obj[i];
        if (o->kind == K_WIN && !(o->flags & OF_FOREIGN) && ((struct Window *)o->host)->UserPort)
            mask |= 1UL << ((struct Window *)o->host)->UserPort->mp_SigBit;
    }
    if (!mask)
        return 0;
    fflush(stdout);
    {   /* a MUI timer input handler: wait at most until it is due, then wake the program */
        int64_t ms = qrx_mos_mui_timer_ms(m);
        if (ms >= 0) {
            uint64_t until = qrx_mos_now_ms() + (uint64_t)ms;
            while (!(SetSignal(0, 0) & (mask | SIGBREAKF_CTRL_C)) && qrx_mos_now_ms() < until)
                WaitTOF();
            if (!(SetSignal(0, 0) & (mask | SIGBREAKF_CTRL_C))) {
                qrx_mos_mui_timer_wake(m);
                return 1;
            }
        }
    }
    if (m->deadline_ms) {   /* QRXMorphOS --seconds: the wait ends with the program's time */
        while (!(SetSignal(0, 0) & (mask | SIGBREAKF_CTRL_C)) && qrx_mos_now_ms() < m->deadline_ms)
            WaitTOF();
        if (!(SetSignal(0, 0) & (mask | SIGBREAKF_CTRL_C))) {
            m->deadline_ms = 0;
            qrx_mos_stop(m, "time limit (--seconds)");
            return 1;
        }
    }
    got = Wait(mask | SIGBREAKF_CTRL_C);
    if (got & SIGBREAKF_CTRL_C)
        qrx_mos_signal(m, m->tasks[0].process, 0x1000u);
    qrx_mos_mui_got(m, got);
    g->force = 1;                       /* (Wait took the ports' signals) */
    qrx_mos_gui_pump(m);
    return 1;
}

static struct Screen *saga_screen;   /* opened for a program that shows SAGA's picture without a screen */
static struct Window *chip_win;      /* on it: the keyboard and mouse of a program that reads the chips */
static uint8_t chip_keyq[64];
static unsigned chip_kh, chip_kt, chip_buttons;
static int chip_dx, chip_dy;                /* the mouse's movement since the last look */
static void chip_button(unsigned code)
{
    switch (code) {
    case SELECTDOWN: chip_buttons |= 1u; break;
    case SELECTUP: chip_buttons &= ~1u; break;
    case MENUDOWN: chip_buttons |= 2u; break;
    case MENUUP: chip_buttons &= ~2u; break;
    }
}
static void chip_key_push(qrx_mos_t *m, unsigned code)
{
    m->keys[code & 0x7Fu] = !(code & 0x80u);
    if (((chip_kt + 1u) & 63u) != chip_kh) {
        chip_keyq[chip_kt] = (uint8_t)code;
        chip_kt = (chip_kt + 1u) & 63u;
    }
}
static void shadows_drop(qrx_mos_t *m, struct BitMap *bm);
static void shadows_flush(qrx_mos_t *m);

void qrx_mos_gui_cleanup(qrx_mos_t *m)
{
    gui_t *g = (gui_t *)m->gui;
    uint32_t i;
    if (chip_win) {
        CloseWindow(chip_win);
        chip_win = NULL;
    }
    if (saga_screen) {
        CloseScreen(saga_screen);
        saga_screen = NULL;
    }
    shadows_drop(m, NULL);
    if (!g)
        return;
    /* windows first, then what they use: gadgets, screens, fonts */
    for (i = 0; i < g->top; i++) {
        gobj_t *o = &g->obj[i];
        if (o->kind == K_WIN && !(o->flags & OF_FOREIGN))
            CloseWindow((struct Window *)o->host);
    }
    for (i = 0; i < g->top; i++) {
        gobj_t *o = &g->obj[i];
        if (o->kind == K_GAD && (o->flags & OF_CONTEXT))
            FreeGadgets((struct Gadget *)o->host);
        else if (o->kind == K_DRI && !(o->flags & OF_FOREIGN))
            FreeScreenDrawInfo(NULL, (struct DrawInfo *)o->host);
        else if (o->kind == K_BM && (o->flags & OF_OWN))
            FreeBitMap((struct BitMap *)o->host);
    }
    for (i = 0; i < g->top; i++) {
        gobj_t *o = &g->obj[i];
        if (o->kind == K_SCR && o->c)
            UnlockPubScreen(NULL, (struct Screen *)o->host);
        else if (o->kind == K_SCR && (o->flags & OF_OWN))
            CloseScreen((struct Screen *)o->host);
        else if (o->kind == K_FONT && o->c)
            CloseFont((struct TextFont *)o->host);
    }
    for (i = 0; i < g->top; i++)
        drop_obj(&g->obj[i]);
    free(g);
    m->gui = NULL;
}

/* -------------------------------------------------------------- windows */

#define WA_FIRST 0x80000064u
#define WA_LAST 0x8000009Cu

static int tag_passes(uint32_t t)
{
    switch (t) {
    case 0x8000006Du: /* WA_Checkmark */
    case 0x80000071u: /* WA_SuperBitMap */
    case 0x8000007Bu: /* WA_WindowName */
    case 0x8000007Cu: /* WA_Colors */
    case 0x8000007Fu: /* WA_BackFill */
    case 0x8000008Bu: /* WA_WBenchWindow */
    case 0x80000097u: /* WA_Pointer */
    case 0x8000009Bu: /* WA_HelpGroup */
    case 0x8000009Cu: /* WA_HelpGroupWindow */
        return 0;
    }
    return t >= WA_FIRST && t <= WA_LAST;
}

static uint32_t open_window(qrx_mos_t *m, uint32_t nw, uint32_t tags)
{
    struct TagItem ht[80];
    unsigned n = 0;
    uint32_t list = tags, guard = 0, gw, grp, gport = 0, idcmp = 0, user_port = 0;
    struct Window *w;
    gobj_t *o;
    char title[96] = "";

    if (!libs_ok(m))
        return 0;
    if (nw) { /* struct NewWindow */
        uint32_t t = RD32(nw + 26), scr = RD32(nw + 30);
        ht[n].ti_Tag = WA_Left; ht[n++].ti_Data = (IPTR)(int16_t)RD16(nw + 0);
        ht[n].ti_Tag = WA_Top; ht[n++].ti_Data = (IPTR)(int16_t)RD16(nw + 2);
        ht[n].ti_Tag = WA_Width; ht[n++].ti_Data = (IPTR)(int16_t)RD16(nw + 4);
        ht[n].ti_Tag = WA_Height; ht[n++].ti_Data = (IPTR)(int16_t)RD16(nw + 6);
        ht[n].ti_Tag = WA_IDCMP; ht[n++].ti_Data = idcmp = RD32(nw + 10);
        ht[n].ti_Tag = WA_Flags; ht[n++].ti_Data = RD32(nw + 14);
        if (t) {
            ht[n].ti_Tag = WA_Title;
            ht[n++].ti_Data = (IPTR)G(t);
        }
        if ((RD16(nw + 46) & 0xF) == 0xF && host_scr(m, scr)) {
            ht[n].ti_Tag = WA_CustomScreen;
            ht[n++].ti_Data = (IPTR)host_scr(m, scr);
        }
        if (host_chain(m, RD32(nw + 18), -1)) {
            ht[n].ti_Tag = WA_Gadgets;
            ht[n++].ti_Data = (IPTR)host_gad(m, RD32(nw + 18));
        }
        ht[n].ti_Tag = WA_MinWidth; ht[n++].ti_Data = RD16(nw + 38);
        ht[n].ti_Tag = WA_MinHeight; ht[n++].ti_Data = RD16(nw + 40);
        ht[n].ti_Tag = WA_MaxWidth; ht[n++].ti_Data = RD16(nw + 42);
        ht[n].ti_Tag = WA_MaxHeight; ht[n++].ti_Data = RD16(nw + 44);
    }
    while (list && guard++ < 512 && n + 2 < sizeof(ht) / sizeof(ht[0])) {
        uint32_t t = RD32(list), d = RD32(list + 4);
        if (t == 0)
            break;
        if (t == 1) { list += 8; continue; }                 /* TAG_IGNORE */
        if (t == 2) { list = d; continue; }                  /* TAG_MORE */
        if (t == 3) { list += 8 * (d + 1); continue; }       /* TAG_SKIP */
        list += 8;
        if (m->trace)
            qrx_mos_log(m, "  window tag 0x%08x = 0x%08x", t, d);
        if (t == 0x80000105u) {   /* WA_UserPort (WA_Dummy + 162; MorphOS, OS4): the program's own port */
            user_port = d;
            continue;
        }
        if (t == 0x8000007Fu && n < 78) {
            /* WA_BackFill: a hook in guest code cannot run here; LAYERS_NOBACKFILL (1) stays,
             * anything else becomes layers' plain backfill (colour 0, the window grey) instead
             * of the system's default, which on QRX OS One's screen is its accent colour */
            ht[n].ti_Tag = t;
            ht[n++].ti_Data = d == 1 ? (IPTR)1 : (IPTR)0;
            continue;
        }
        if (!tag_passes(t))
            continue;
        switch (t) {
        case 0x80000078u: /* WA_PubScreenName: "Workbench" is the default public screen here */
            if (qrx_mos_pubscreen_name((const char *)G(d))) {
                ht[n].ti_Tag = t;
                ht[n++].ti_Data = (IPTR)G(d);
            }
            break;
        case 0x8000006Eu: /* WA_Title */
        case 0x8000006Fu: /* WA_ScreenTitle */
            ht[n].ti_Tag = t;
            ht[n++].ti_Data = (IPTR)G(d);
            if (t == 0x8000006Eu)
                qrx_mos_str(m, d, title, sizeof(title));
            break;
        case 0x80000070u: /* WA_CustomScreen */
        case 0x80000079u: /* WA_PubScreen */
            if (host_scr(m, d)) {
                /* AROS opens a WA_PubScreen window only on a screen in the public screen list
                 * ("Not a PublicScreen"); a program's own screen (SDL's full screen, Wesnoth's)
                 * is given as WA_CustomScreen then, which is what the program means */
                ht[n].ti_Tag = t == 0x80000079u && !is_public_screen(host_scr(m, d)) ? WA_CustomScreen : t;
                ht[n++].ti_Data = (IPTR)host_scr(m, d);
            }
            break;
        case 0x8000006Cu: /* WA_Gadgets */
            if (host_chain(m, d, -1)) {
                ht[n].ti_Tag = t;
                ht[n++].ti_Data = (IPTR)host_gad(m, d);
            }
            break;
        case 0x8000007Du: /* WA_Zoom: WORD[4] */
            ht[n].ti_Tag = t;
            ht[n++].ti_Data = (IPTR)G(d);
            break;
        case 0x8000006Au: /* WA_IDCMP */
            idcmp = d;
            ht[n].ti_Tag = t;
            ht[n++].ti_Data = (IPTR)(int32_t)d;
            break;
        default:
            ht[n].ti_Tag = t;
            ht[n++].ti_Data = (IPTR)(int32_t)d;
            break;
        }
    }
    {   /* the host window always reports keys (the key state of lowlevel.library's GetKey and
         * ReadJoyPort); the program gets RAWKEY only if it asked for it (see qrx_mos_gui_pump) */
        uint32_t k;
        for (k = 0; k < n && ht[k].ti_Tag != WA_IDCMP; k++)
            ;
        if (k == n) { ht[n].ti_Tag = WA_IDCMP; ht[n++].ti_Data = 0; }
        ht[k].ti_Data |= IDCMP_RAWKEY;
    }
    ht[n].ti_Tag = TAG_DONE;
    ht[n].ti_Data = 0;
    w = OpenWindowTagList(NULL, ht);
    if (!w) {
        uint32_t k;
        struct Screen *ps = NULL;
        for (k = 0; k < n; k++)
            if (ht[k].ti_Tag == WA_PubScreen || ht[k].ti_Tag == WA_CustomScreen)
                ps = (struct Screen *)ht[k].ti_Data;
        qrx_mos_log(m, "OpenWindowTagList(\"%s\") failed on the AROS side%s; its tags:", title,
                    ps ? "" : " (default public screen)");
        if (ps)
            qrx_mos_log(m, "   screen %dx%d, bar %d", ps->Width, ps->Height, ps->BarHeight);
        for (k = 0; k < n; k++)
            qrx_mos_log(m, "   %08lx = %08lx", (unsigned long)ht[k].ti_Tag, (unsigned long)ht[k].ti_Data);
        return 0;
    }
    gw = qrx_mos_alloc(m, 136 + 100 + 64 + 40, MEMF_CLEAR);
    if (!gw) {
        CloseWindow(w);
        return 0;
    }
    grp = gw + 136;
    if (user_port)
        gport = user_port;
    else if (idcmp)
        gport = new_guest_port(m);
    sync_window(m, gw, w);
    WR32(gw + 32, w->Title ? (uint32_t)((const UBYTE *)w->Title - m->mem) : 0);
    WR32(gw + 46, screen_mirror(m, w->WScreen));
    WR32(gw + 50, grp);
    WR32(gw + 86, gport);
    WR32(gw + 124, gw + 236);          /* WLayer: a token */
    WR32(gw + 128, font_mirror(m, w->IFont));
    WR32(grp + 0, gw + 236);
    /* the layer's fields programs read (Xtracker 2 draws through WLayer->rp->BitMap) */
    WR32(gw + 236 + 12, grp);                                  /* Layer.rp */
    WR16(gw + 236 + 16, (uint16_t)w->LeftEdge);                /* Layer.bounds */
    WR16(gw + 236 + 18, (uint16_t)w->TopEdge);
    WR16(gw + 236 + 20, (uint16_t)(w->LeftEdge + w->Width - 1));
    WR16(gw + 236 + 22, (uint16_t)(w->TopEdge + w->Height - 1));
    WR32(gw + 236 + 40, gw);                                   /* Layer.Window */
    /* one ClipRect, nothing in front (Next and lobs 0): the layer is not obscured, so programs
     * that check before drawing into the BitMap themselves (Xtracker 2) draw */
    WR32(gw + 236 + 8, gw + 300);                              /* Layer.ClipRect */
    WR16(gw + 300 + 16, (uint16_t)w->LeftEdge);                /* ClipRect.bounds */
    WR16(gw + 300 + 18, (uint16_t)w->TopEdge);
    WR16(gw + 300 + 20, (uint16_t)(w->LeftEdge + w->Width - 1));
    WR16(gw + 300 + 22, (uint16_t)(w->TopEdge + w->Height - 1));
    sync_rp(m, grp, w->RPort);
    o = add_obj(m, K_WIN, gw, w);
    if (!o) {
        CloseWindow(w);
        return 0;
    }
    o->a = grp;
    o->b = gport;
    o->c = RD32(gw + 46);
    if (user_port)
        o->flags |= OF_USERPORT;
    gui(m)->windows++;
    if (m->trace)
        qrx_mos_log(m, "window \"%s\" open: guest 0x%08x, IDCMP 0x%08x, host UserPort %p, guest port 0x%08x",
                    title, gw, idcmp, (void *)w->UserPort, gport);
    return gw;
}

static uint32_t i_openwindowtaglist(qrx_mos_t *m)
{
    return open_window(m, QRX_A(0), QRX_A(1));
}

static uint32_t i_openwindow(qrx_mos_t *m)
{
    return open_window(m, QRX_A(0), 0);
}

static uint32_t i_closewindow(qrx_mos_t *m)
{
    uint32_t gw = QRX_A(0), port, msg;
    gobj_t *o = find_guest(m, K_WIN, gw);
    if (!o)
        return 0;
    CloseWindow((struct Window *)o->host);
    port = o->b;
    if (port && (o->flags & OF_USERPORT)) {
        /* a shared port stays the program's: only this window's messages go */
        uint32_t node = RD32(port + 20), next;
        while (node && (next = RD32(node)) != 0) {
            if (RD32(node + 44) == gw) {
                WR32(RD32(node + 4), next);       /* pred->succ = next */
                WR32(next + 4, RD32(node + 4));   /* next->pred = pred */
                qrx_mos_dealloc(m, node);
            }
            node = next;
        }
    } else if (port) {
        while ((msg = guest_rem_head(m, port + 20)) != 0)
            qrx_mos_dealloc(m, msg);
        m->sig_alloc &= ~(1u << (qrx_mos_rd8(m, port + 15) & 31u));
        qrx_mos_dealloc(m, port);
    }
    drop_obj(o);
    gui(m)->windows--;
    qrx_mos_dealloc(m, gw);
    return 0;
}

/* for a library of QRXOS3's own (minigl.library, qrx_os3_minigl.c): a window from a guest tag list,
 * and closing it again as CloseWindow does */
uint32_t qrx_mos_gui_open_window(qrx_mos_t *m, uint32_t tags)
{
    return open_window(m, 0, tags);
}

void qrx_mos_gui_close_window(qrx_mos_t *m, uint32_t gw)
{
    uint32_t a0 = QRX_A(0);
    qrx_mos_setreg(m, QRX_MOS_EH_A(0), gw);
    i_closewindow(m);
    qrx_mos_setreg(m, QRX_MOS_EH_A(0), a0);
}

static uint32_t i_modifyidcmp(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_WIN, QRX_A(0));
    if (!o)
        return 0;
    if (QRX_D(0) && !o->b) {
        /* the shared-port idiom: the window opened without IDCMP, the program put its own port
         * into wd_UserPort and then calls ModifyIDCMP, which keeps that port (CrylicEdit checks
         * that wd_UserPort is still its port and gives up otherwise) */
        uint32_t up = RD32(o->guest + 86);
        if (up) {
            o->b = up;
            o->flags |= OF_USERPORT;
        } else {
            o->b = new_guest_port(m);
            WR32(o->guest + 86, o->b);
        }
    }
    ModifyIDCMP((struct Window *)o->host, QRX_D(0) | IDCMP_RAWKEY);
    WR32(o->guest + 82, QRX_D(0));
    return 1;
}

static const UBYTE *title_arg(qrx_mos_t *m, uint32_t g)
{
    if (g == 0xFFFFFFFFu)
        return (const UBYTE *)~(IPTR)0;
    return (const UBYTE *)G(g);
}

/* SetWindowTitles: Intuition keeps the pointers and draws from them whenever the border is
 * redrawn (in input.device's task), so a copy of each title that stays: the program's string may
 * be freed or rewritten, and a pointer outside guest memory took the whole system down
 * (Amelinium on a page that sets document.title: a bus fault in WDM_DRAW_WINBORDER) */
static const UBYTE *title_copy(qrx_mos_t *m, struct Window *w, int scr, uint32_t g)
{
    static struct { struct Window *w; UBYTE t[2][200]; } keep[64];
    unsigned i, k, free_i = 64;
    if (g == 0xFFFFFFFFu || !g)
        return title_arg(m, g);
    for (i = 0; i < 64; i++) {
        if (keep[i].w == w)
            break;
        if (!keep[i].w && free_i == 64)
            free_i = i;
    }
    if (i == 64) {
        if (free_i == 64)
            free_i = (unsigned)((IPTR)w >> 4) % 64u;   /* full: reuse one (its window is likely gone) */
        i = free_i;
        keep[i].w = w;
    }
    for (k = 0; k + 1 < sizeof(keep[i].t[0]); k++) {
        if (!qrx_mos_valid(m, g + k, 1))
            break;
        if (!(keep[i].t[scr][k] = qrx_mos_rd8(m, g + k)))
            break;
    }
    keep[i].t[scr][k] = 0;
    return keep[i].t[scr];
}

static uint32_t i_setwindowtitles(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    if (w)
        SetWindowTitles(w, (CONST_STRPTR)title_copy(m, w, 0, QRX_A(1)),
                        (CONST_STRPTR)title_copy(m, w, 1, QRX_A(2)));
    return 0;
}

/* WindowAction(window A0, action D0, tags A1) (V50): AROS has the same
 * WAC_ numbers; the tags carry numbers (positions, sizes) */
static uint32_t i_windowaction(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    struct TagItem ht[17];
    uint32_t list = QRX_A(1), n = 0, guard = 0;
    if (!w)
        return 0;
    while (list && guard++ < 64 && n < 16) {
        uint32_t t = RD32(list), d = RD32(list + 4);
        if (t == 0)
            break;
        list += 8;
        if (t == 1)
            continue;
        if (t == 2) {
            list = d;
            continue;
        }
        ht[n].ti_Tag = t;
        ht[n++].ti_Data = (IPTR)(int32_t)d;
    }
    ht[n].ti_Tag = TAG_DONE;
    ht[n].ti_Data = 0;
    if (QRX_D(0) == 10)                /* WAC_MOVEWINDOWINFRONTOF: a window in the tags */
        return 0;
    WindowAction(w, QRX_D(0), n ? ht : NULL);
    return 0;
}

static uint32_t i_doubleclick(qrx_mos_t *m)
{
    return DoubleClick(QRX_D(0), QRX_D(1), QRX_D(2), QRX_D(3)) ? 1u : 0u;
}

static uint32_t i_activatewindow(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    if (w)
        ActivateWindow(w);
    return 0;
}

static uint32_t i_windowtofront(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    if (w)
        WindowToFront(w);
    return 0;
}

static uint32_t i_windowtoback(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    if (w)
        WindowToBack(w);
    return 0;
}

static uint32_t i_movewindow(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    if (w)
        MoveWindow(w, (WORD)QRX_D(0), (WORD)QRX_D(1));
    return 0;
}

static uint32_t i_sizewindow(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    if (w)
        SizeWindow(w, (WORD)QRX_D(0), (WORD)QRX_D(1));
    return 0;
}

static uint32_t i_changewindowbox(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    if (w)
        ChangeWindowBox(w, (WORD)QRX_D(0), (WORD)QRX_D(1), (WORD)QRX_D(2), (WORD)QRX_D(3));
    return 0;
}

static uint32_t i_windowlimits(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    return w ? (uint32_t)WindowLimits(w, (WORD)QRX_D(0), (WORD)QRX_D(1),
                                      (UWORD)QRX_D(2), (UWORD)QRX_D(3)) : 0;
}

static uint32_t i_beginrefresh(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    if (w)
        BeginRefresh(w);
    return 0;
}

static uint32_t i_endrefresh(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    if (w)
        EndRefresh(w, QRX_D(0) ? TRUE : FALSE);
    return 0;
}

static uint32_t i_refreshwindowframe(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    if (w)
        RefreshWindowFrame(w);
    return 0;
}

/* -------------------------------------------------------------- screens */

/* LockPubScreenList: a guest List with one PubScreenNode per AROS public screen
 * (ln_Name, psn_Screen at 14, psn_Flags at 18, psn_Size at 20), built anew each time. */
static uint32_t i_lockpubscreenlist(qrx_mos_t *m)
{
    struct List *l;
    struct Node *n;
    uint32_t gl;
    if (!libs_ok(m))
        return 0;
    gl = qrx_mos_alloc(m, 14, MEMF_CLEAR);
    if (!gl)
        return 0;
    WR32(gl, gl + 4);
    WR32(gl + 8, gl);
    l = LockPubScreenList();
    if (l) {
        for (n = l->lh_Head; n->ln_Succ; n = n->ln_Succ) {
            struct PubScreenNode *psn = (struct PubScreenNode *)n;
            uint32_t g = qrx_mos_alloc(m, 32, MEMF_CLEAR), name;
            const char *nm = n->ln_Name ? n->ln_Name : "";
            if (!g)
                break;
            name = qrx_mos_alloc(m, (uint32_t)strlen(nm) + 1u, MEMF_CLEAR);
            if (name)
                qrx_mos_put(m, name, nm, (uint32_t)strlen(nm));
            WR8(g + 8, n->ln_Type);
            WR8(g + 9, n->ln_Pri);
            WR32(g + 10, name);
            WR32(g + 14, screen_mirror(m, psn->psn_Screen));
            WR16(g + 18, psn->psn_Flags);
            WR16(g + 20, 32);
            WR16(g + 22, psn->psn_VisitorCount);
            guest_add_tail(m, gl, g);
        }
        UnlockPubScreenList();
    }
    return gl;
}

/* InitRastPort(rp A1): the defaults of a fresh struct RastPort (100 bytes), all in guest
 * memory: Mask 0xFF, FgPen and AOlPen 1, JAM2, a solid line pattern. */
static uint32_t g_initrastport(qrx_mos_t *m)
{
    uint32_t rp = QRX_A(1);
    if (!rp || !qrx_mos_valid(m, rp, 100))
        return 0;
    memset(m->mem + rp, 0, 100);
    WR8(rp + 24, 0xFF);      /* Mask */
    WR8(rp + 25, 1);         /* FgPen */
    WR8(rp + 27, 1);         /* AOlPen */
    WR8(rp + 28, 1);         /* DrawMode JAM2 */
    WR16(rp + 34, 0xFFFF);   /* LinePtrn */
    {
        gobj_t *o = find_guest(m, K_RP, rp);
        if (o && (o->flags & OF_OWN))
            InitRastPort((struct RastPort *)o->host);   /* the bitmap follows on use */
    }
    return 0;
}

/* LockIBase: programs read IntuitionBase's ActiveScreen (56) and FirstScreen (60) under the
 * lock; the guest IntuitionBase gets the mirrors of AROS' screens (the Workbench). */
static uint32_t i_lockibase(qrx_mos_t *m)
{
    uint32_t ib = QRX_A(6);
    struct Screen *as, *fs;
    if (!libs_ok(m) || !ib || !qrx_mos_valid(m, ib, 64))
        return 0;
    as = IntuitionBase->ActiveScreen;
    fs = IntuitionBase->FirstScreen;
    if (!as && !fs) {
        /* no screen open yet (a shell boot): the Workbench opens on demand */
        struct Screen *wb = LockPubScreen(NULL);
        if (wb) {
            as = fs = wb;
            UnlockPubScreen(NULL, wb);
        }
    }
    WR32(ib + 56, screen_mirror(m, as ? as : fs));
    WR32(ib + 60, screen_mirror(m, fs ? fs : as));
    {   /* each mirrored screen's FirstWindow (4) / NextWindow (0) chain: the program's own windows
         * on it (other programs' windows are not in this program's memory) */
        gui_t *g = gui(m);
        uint32_t i, j, scr[2] = { RD32(ib + 56), RD32(ib + 60) };
        for (j = 0; j < 2; j++) {
            uint32_t prev = 0;
            if (!scr[j] || (j == 1 && scr[1] == scr[0]))
                continue;
            WR32(scr[j] + 4, 0);
            for (i = 0; g && i < g->top; i++)
                if (g->obj[i].kind == K_WIN && g->obj[i].guest && g->obj[i].c == scr[j]) {
                    WR32(g->obj[i].guest, 0);
                    WR32(prev ? prev : scr[j] + 4, g->obj[i].guest);
                    prev = g->obj[i].guest;
                }
        }
    }
    WR16(ib + 68, (uint16_t)IntuitionBase->MouseY);    /* the pointer, in the Workbench's coordinates */
    WR16(ib + 70, (uint16_t)IntuitionBase->MouseX);
    if (m->trace)
        qrx_mos_log(m, "LockIBase: base %08x, screens %p/%p -> %08x", ib, (void *)as, (void *)fs, RD32(ib + 56));
    return 0;
}

static uint32_t i_lockpubscreen(qrx_mos_t *m)
{
    struct Screen *s;
    uint32_t g;
    gobj_t *o;
    if (!libs_ok(m))
        return 0;
    s = LockPubScreen((CONST_STRPTR)qrx_mos_pubscreen_name((const char *)G(QRX_A(0))));
    if (!s)
        return 0;
    g = screen_mirror(m, s);
    o = find_guest(m, K_SCR, g);
    if (o)
        o->c++;
    else
        UnlockPubScreen(NULL, s);
    return g;
}

static uint32_t i_unlockpubscreen(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_SCR, QRX_A(1));
    if (o && o->c) {
        o->c--;
        UnlockPubScreen(NULL, (struct Screen *)o->host);
    }
    return 0;
}

static uint32_t i_getscreendrawinfo(qrx_mos_t *m)
{
    struct Screen *s = host_scr(m, QRX_A(0));
    struct DrawInfo *d;
    uint32_t g, pens, i, n;
    if (!s || !(d = GetScreenDrawInfo(s)))
        return 0;
    n = d->dri_NumPens;
    /* AmigaOS 3.2 and MorphOS have a 13th pen, BARCONTOURPEN (12), and programs check
     * dri_NumPens > 12 (TinyDev): AROS' 12 pens get it, as BARTRIMPEN's */
    g = qrx_mos_alloc(m, 64 + ((n < 13 ? 13 : n) + 1) * 2, MEMF_CLEAR);
    if (!g) {
        FreeScreenDrawInfo(s, d);
        return 0;
    }
    pens = g + 64;
    for (i = 0; i < n; i++)
        WR16(pens + i * 2, d->dri_Pens[i]);
    for (; n < 13; n++)
        WR16(pens + n * 2, n > 11 ? d->dri_Pens[11] : d->dri_Pens[1]);
    WR16(pens + n * 2, 0xFFFF);
    WR16(g + 0, d->dri_Version);
    WR16(g + 2, n);
    WR32(g + 4, pens);
    WR32(g + 8, font_mirror(m, d->dri_Font));
    WR16(g + 12, d->dri_Depth);
    WR16(g + 14, d->dri_Resolution.X);
    WR16(g + 16, d->dri_Resolution.Y);
    WR32(g + 18, (uint32_t)d->dri_Flags);
    {
        gobj_t *o = add_obj(m, K_DRI, g, d);
        if (o)
            o->a = QRX_A(0);   /* the guest screen, for GetDrawInfoAttr's colours */
    }
    return g;
}

/* GetDrawInfoAttr(drawinfo A0, attr D0, error A1) (V50): GDIA_* in the high
 * 16 bits, a pen index in the low ones */
static uint32_t i_getdrawinfoattr(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_DRI, QRX_A(0));
    struct DrawInfo *d = o ? (struct DrawInfo *)o->host : NULL;
    struct Screen *s = o ? host_scr(m, o->a) : NULL;
    uint32_t what = QRX_D(0) & 0xFFFF0000u, idx = QRX_D(0) & 0xFFFFu, r = 0;
    int ok = d != NULL;
    if (ok) {
        switch (what) {
        case 0x00100000u: {            /* GDIA_Color: 0x00RRGGBB of the pen */
            ULONG rgb[3] = { 0, 0, 0 };
            if (idx >= d->dri_NumPens || !s || !s->ViewPort.ColorMap) {
                ok = 0;
                break;
            }
            GetRGB32(s->ViewPort.ColorMap, d->dri_Pens[idx], 1, rgb);
            r = ((rgb[0] >> 24) << 16) | ((rgb[1] >> 24) << 8) | (rgb[2] >> 24);
            break;
        }
        case 0x00200000u:              /* GDIA_Pen */
            if (idx >= d->dri_NumPens)
                ok = 0;
            else
                r = d->dri_Pens[idx];
            break;
        case 0x00300000u: r = d->dri_Version; break;
        case 0x00400000u: r = d->dri_Depth > 8; break;          /* GDIA_DirectColor */
        case 0x00500000u: r = d->dri_NumPens; break;
        case 0x00600000u: r = font_mirror(m, d->dri_Font); break;
        case 0x00700000u: r = d->dri_Depth; break;
        case 0x00800000u: r = d->dri_Resolution.X; break;
        case 0x00900000u: r = d->dri_Resolution.Y; break;
        default: ok = 0; break;        /* CheckMark/MenuKey images: none here */
        }
    }
    if (QRX_A(1))
        WR32(QRX_A(1), ok ? 0 : 1);
    return ok ? r : 0;
}

static uint32_t i_freescreendrawinfo(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_DRI, QRX_A(1));
    if (!o)
        return 0;
    FreeScreenDrawInfo(host_scr(m, QRX_A(0)), (struct DrawInfo *)o->host);
    drop_obj(o);
    qrx_mos_dealloc(m, QRX_A(1));
    return 0;
}

static uint32_t i_displaybeep(qrx_mos_t *m)
{
    if (libs_ok(m))
        DisplayBeep(host_scr(m, QRX_A(0)));
    return 0;
}

struct con_out {
    FILE *fp;
};

static void con_putc(void *ctx, char c)
{
    fputc(c, ((struct con_out *)ctx)->fp);
}

static uint32_t console_request(qrx_mos_t *m)
{
    uint32_t es = QRX_A(1), args = QRX_A(3);
    char title[128];
    struct con_out o;
    o.fp = stderr;
    qrx_mos_str(m, RD32(es + 8), title, sizeof(title));
    fprintf(stderr, "\n[%s]\n", title[0] ? title : "Request");
    args = qrx_mos_rawfmt(m, RD32(es + 12), args, con_putc, &o);
    fputs("\n[ ", stderr);
    qrx_mos_rawfmt(m, RD32(es + 16), args, con_putc, &o);
    fputs(" ]\n", stderr);
    fflush(stderr);
    return 0;
}

/* Formats the texts with the guest's RawDoFmt semantics, then shows a real
 * requester. */
struct sbuf {
    char *p;
    size_t n, cap;
};

static void sb_putc(void *ctx, char c)
{
    struct sbuf *b = (struct sbuf *)ctx;
    if (b->n + 2 < b->cap) {
        b->p[b->n++] = c;
        if (c == '%')
            b->p[b->n++] = '%';  /* AROS formats the text again */
    }
}

static uint32_t i_easyrequestargs(qrx_mos_t *m)
{
    uint32_t es = QRX_A(1), args = QRX_A(3);
    char title[128], text[1024], gads[256];
    struct sbuf b;
    struct EasyStruct hes;
    if (!libs_ok(m))
        return console_request(m);
    qrx_mos_str(m, RD32(es + 8), title, sizeof(title));
    b.p = text; b.n = 0; b.cap = sizeof(text);
    args = qrx_mos_rawfmt(m, RD32(es + 12), args, sb_putc, &b);
    text[b.n] = 0;
    b.p = gads; b.n = 0; b.cap = sizeof(gads);
    qrx_mos_rawfmt(m, RD32(es + 16), args, sb_putc, &b);
    gads[b.n] = 0;
    memset(&hes, 0, sizeof(hes));
    hes.es_StructSize = sizeof(hes);
    hes.es_Title = (CONST_STRPTR)(title[0] ? title : "Request");
    hes.es_TextFormat = (CONST_STRPTR)text;
    hes.es_GadgetFormat = (CONST_STRPTR)(gads[0] ? gads : "Ok");
    {   /* QRX_MOS_REQANSWER=n: tests answer every requester with gadget n (1 = the leftmost,
         * 0 = the rightmost), without showing it */
        const char *ra = getenv("QRX_MOS_REQANSWER");
        if (ra && *ra) {
            qrx_mos_log(m, "requester \"%s\" [%s]: answered %s (QRX_MOS_REQANSWER)", title, gads, ra);
            return (uint32_t)atoi(ra);
        }
    }
    if (m->time_over) {
        /* QRXOS3 with --seconds: the requester waits only while the program's time lasts */
        struct Window *rw = BuildEasyRequestArgs(host_win(m, QRX_A(0)), &hes, 0, NULL);
        LONG r = 0;
        if (!rw || rw == (struct Window *)1)
            return rw ? 1u : 0u;
        while ((r = SysReqHandler(rw, NULL, FALSE)) == -2) {
            if (m->time_over(m)) {
                r = 0;
                break;
            }
            WaitTOF();
        }
        FreeSysRequest(rw);
        return (uint32_t)r;
    }
    return (uint32_t)EasyRequestArgs(host_win(m, QRX_A(0)), &hes, NULL, NULL);
}


/* ---------------------------------------------------------------- menus */

/* Guest layouts: struct Menu is 30 bytes, struct MenuItem 34; GadTools keeps
 * its user data in the APTR right after either. */
#define GMENU_SIZE 30u
#define GITEM_SIZE 34u

static uint32_t guest_of_host_ptr(qrx_mos_t *m, const void *p)
{
    const uint8_t *b = (const uint8_t *)p;
    if (!b || b < m->mem || b >= m->mem + m->mem_size)
        return 0;
    return (uint32_t)(b - m->mem);
}

static uint32_t mirror_items(qrx_mos_t *m, struct MenuItem *h);

static void sync_item(qrx_mos_t *m, uint32_t g, struct MenuItem *h)
{
    WR16(g + 4, h->LeftEdge);
    WR16(g + 6, h->TopEdge);
    WR16(g + 8, h->Width);
    WR16(g + 10, h->Height);
    WR16(g + 12, h->Flags);
    WR32(g + 14, (uint32_t)h->MutualExclude);
    WR8(g + 26, h->Command);
    WR16(g + 32, h->NextSelect);  /* a menu number (UWORD), not a pointer */
}

static void sync_items(qrx_mos_t *m, struct MenuItem *h)
{
    for (; h; h = h->NextItem) {
        gobj_t *o = find_host(m, K_ITEM, h);
        if (o)
            sync_item(m, o->guest, h);
        sync_items(m, h->SubItem);
    }
}

static void sync_menus(qrx_mos_t *m, struct Menu *h)
{
    for (; h; h = h->NextMenu) {
        gobj_t *o = find_host(m, K_MENU, h);
        if (o) {
            WR16(o->guest + 4, h->LeftEdge);
            WR16(o->guest + 6, h->TopEdge);
            WR16(o->guest + 8, h->Width);
            WR16(o->guest + 10, h->Height);
            WR16(o->guest + 12, h->Flags);
        }
        sync_items(m, h->FirstItem);
    }
}

static uint32_t mirror_items(qrx_mos_t *m, struct MenuItem *h)
{
    uint32_t first = 0, prev = 0;
    for (; h; h = h->NextItem) {
        uint32_t g = qrx_mos_alloc(m, 48, MEMF_CLEAR);
        if (!g)
            break;
        add_obj(m, K_ITEM, g, h);
        sync_item(m, g, h);
        WR32(g + 28, mirror_items(m, h->SubItem));
        WR32(g + GITEM_SIZE, (uint32_t)(IPTR)GTMENUITEM_USERDATA(h));
        if (prev)
            WR32(prev, g);
        else
            first = g;
        prev = g;
    }
    return first;
}

static uint32_t mirror_menus(qrx_mos_t *m, struct Menu *h)
{
    uint32_t first = 0, prev = 0;
    for (; h; h = h->NextMenu) {
        uint32_t g = qrx_mos_alloc(m, 48, MEMF_CLEAR);
        if (!g)
            break;
        add_obj(m, K_MENU, g, h);
        WR32(g + 14, guest_of_host_ptr(m, h->MenuName));
        WR32(g + 18, mirror_items(m, h->FirstItem));
        WR32(g + GMENU_SIZE, (uint32_t)(IPTR)GTMENU_USERDATA(h));
        if (prev)
            WR32(prev, g);
        else
            first = g;
        prev = g;
    }
    sync_menus(m, h);
    return first;
}

static void unmirror_items(qrx_mos_t *m, struct MenuItem *h)
{
    for (; h; h = h->NextItem) {
        gobj_t *o = find_host(m, K_ITEM, h);
        unmirror_items(m, h->SubItem);
        if (o) {
            qrx_mos_dealloc(m, o->guest);
            drop_obj(o);
        }
    }
}

static struct Menu *host_menu(qrx_mos_t *m, uint32_t g)
{
    gobj_t *o = find_guest(m, K_MENU, g);
    return o ? (struct Menu *)o->host : NULL;
}

static uint32_t gt_createmenus(qrx_mos_t *m)
{
    uint32_t nm = QRX_A(0), n = 0, i;
    struct NewMenu *hm;
    struct Menu *menu;
    if (!libs_ok(m) || !GadToolsBase || !nm)
        return 0;
    while (qrx_mos_rd8(m, nm + n * 20u) != NM_END && n < 4096)
        n++;
    hm = (struct NewMenu *)calloc(n + 1, sizeof(*hm));
    if (!hm)
        return 0;
    for (i = 0; i < n; i++) {
        uint32_t e = nm + i * 20u, label = RD32(e + 2), key = RD32(e + 6);
        hm[i].nm_Type = qrx_mos_rd8(m, e);
        hm[i].nm_Label = label == 0xFFFFFFFFu ? NM_BARLABEL : (CONST_STRPTR)G(label);
        hm[i].nm_CommKey = (CONST_STRPTR)G(key);
        hm[i].nm_Flags = RD16(e + 10);
        hm[i].nm_MutualExclude = (LONG)RD32(e + 12);
        hm[i].nm_UserData = (APTR)(IPTR)RD32(e + 16);
    }
    hm[n].nm_Type = NM_END;
    menu = CreateMenusA(hm, NULL);
    free(hm);
    if (!menu)
        return 0;
    return mirror_menus(m, menu);
}

static uint32_t gt_freemenus(qrx_mos_t *m)
{
    struct Menu *h = host_menu(m, QRX_A(0)), *x;
    if (!h)
        return 0;
    for (x = h; x; x = x->NextMenu) {
        gobj_t *o = find_host(m, K_MENU, x);
        unmirror_items(m, x->FirstItem);
        if (o) {
            qrx_mos_dealloc(m, o->guest);
            drop_obj(o);
        }
    }
    FreeMenus(h);
    return 0;
}

static uint32_t gt_getvisualinfo(qrx_mos_t *m)
{
    struct Screen *s = host_scr(m, QRX_A(0));
    APTR vi;
    if (!libs_ok(m) || !GadToolsBase || !s)
        return 0;
    vi = GetVisualInfoA(s, NULL);
    return vi ? token(m, K_VI, vi, 16) : 0;
}

static uint32_t gt_freevisualinfo(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_VI, QRX_A(0));
    if (!o)
        return 0;
    FreeVisualInfo(o->host);
    drop_obj(o);
    qrx_mos_dealloc(m, QRX_A(0));
    return 0;
}

static uint32_t gt_layoutmenus(qrx_mos_t *m)
{
    struct Menu *h = host_menu(m, QRX_A(0));
    gobj_t *vi = find_guest(m, K_VI, QRX_A(1));
    struct TagItem t[2];
    BOOL ok;
    if (!h || !vi)
        return 0;
    t[0].ti_Tag = GTMN_NewLookMenus;
    t[0].ti_Data = TRUE;
    t[1].ti_Tag = TAG_DONE;
    ok = LayoutMenusA(h, vi->host, t);
    sync_menus(m, h);
    return ok ? 1 : 0;
}

static uint32_t gt_getimsg(qrx_mos_t *m)
{
    qrx_mos_gui_pump(m);
    return guest_rem_head(m, QRX_A(0) + 20);
}

static uint32_t gt_replyimsg(qrx_mos_t *m)
{
    if (QRX_A(1) && !qrx_mos_gui_reply(m, QRX_A(1)))
        qrx_mos_dealloc(m, QRX_A(1));
    return 0;
}

/* ------------------------------------------------------ GadTools gadgets
 *
 * The gadgets are AROS' own (CreateGadgetA on the host); the guest sees a
 * 32-bit struct Gadget mirror of each (44 bytes, a StringInfo mirror for
 * string and integer gadgets), linked like the host list.  IDCMP messages
 * carry the mirror in IAddress. */

#define GADG_SIZE 48u
#define GT_KIND(o) (((o)->flags >> 8) & 0xFFu)
#define SINFO_SIZE 36u

static struct Gadget *host_gad(qrx_mos_t *m, uint32_t g)
{
    gobj_t *o = find_guest(m, K_GAD, g);
    return o ? (struct Gadget *)o->host : NULL;
}

static void sync_gadget(qrx_mos_t *m, gobj_t *o)
{
    struct Gadget *h = (struct Gadget *)o->host;
    uint32_t g = o->guest;
    WR16(g + 4, h->LeftEdge);
    WR16(g + 6, h->TopEdge);
    WR16(g + 8, h->Width);
    WR16(g + 10, h->Height);
    WR16(g + 12, h->Flags);
    WR16(g + 14, h->Activation);
    WR16(g + 16, h->GadgetType);
    WR16(g + 38, h->GadgetID);
    WR32(g + 40, (uint32_t)(IPTR)h->UserData);
    if (o->a && GadToolsBase && (GT_KIND(o) == STRING_KIND || GT_KIND(o) == INTEGER_KIND)) {
        /* GadTools' string gadgets are BOOPSI ones: ask GadTools */
        uint32_t gs = o->a, buf = RD32(gs), max = RD16(gs + 10);
        IPTR v = 0;
        struct TagItem t[2];
        t[0].ti_Tag = GT_KIND(o) == STRING_KIND ? GTST_String : GTIN_Number;
        t[0].ti_Data = (IPTR)&v;
        t[1].ti_Tag = TAG_DONE;
        if (GT_GetGadgetAttrsA(h, NULL, NULL, t) == 1) {
            if (GT_KIND(o) == STRING_KIND && v && buf && max) {
                size_t n = strnlen((const char *)v, max - 1);
                qrx_mos_put(m, buf, (const void *)v, (uint32_t)n);
                WR8(buf + (uint32_t)n, 0);
                WR16(gs + 16, (uint32_t)n);
            } else if (GT_KIND(o) == INTEGER_KIND) {
                WR32(gs + 28, (uint32_t)v);
            }
        }
    } else if (o->a && h->SpecialInfo) {   /* StringInfo: Buffer, ..., NumChars, LongInt */
        struct StringInfo *si = (struct StringInfo *)h->SpecialInfo;
        uint32_t gs = o->a, buf = RD32(gs), max = RD16(gs + 10);
        if (buf && si->Buffer && max) {
            size_t n = strnlen((const char *)si->Buffer, max - 1);
            qrx_mos_put(m, buf, si->Buffer, (uint32_t)n);
            WR8(buf + (uint32_t)n, 0);
        }
        WR16(gs + 8, si->BufferPos);
        WR16(gs + 12, si->DispPos);
        WR16(gs + 16, si->NumChars);
        WR32(gs + 28, (uint32_t)si->LongInt);
    }
}

/* a guest StringInfo (36 bytes and the buffer) for a string gadget mirror */
static void attach_sinfo(qrx_mos_t *m, gobj_t *o, uint32_t max)
{
    uint32_t gs;
    if (o->a)
        return;
    if (!max)
        max = 1;
    gs = qrx_mos_alloc(m, SINFO_SIZE + max + 1, MEMF_CLEAR);
    if (!gs)
        return;
    WR32(gs, gs + SINFO_SIZE);
    WR16(gs + 10, max);
    WR32(o->guest + 34, gs);
    o->a = gs;
}

static uint32_t mirror_gadget(qrx_mos_t *m, struct Gadget *h)
{
    gobj_t *o = find_host(m, K_GAD, h);
    uint32_t g;
    if (o)
        return o->guest;
    g = qrx_mos_alloc(m, GADG_SIZE, MEMF_CLEAR);
    if (!g || !(o = add_obj(m, K_GAD, g, h)))
        return 0;
    if ((h->GadgetType & GTYP_GTYPEMASK) == GTYP_STRGADGET && h->SpecialInfo)
        attach_sinfo(m, o, ((struct StringInfo *)h->SpecialInfo)->MaxChars);
    sync_gadget(m, o);
    return g;
}

/* mirrors for every host gadget from h on, linked like the host list */
static void mirror_chain(qrx_mos_t *m, struct Gadget *h)
{
    uint32_t prev = 0;
    for (; h; h = h->NextGadget) {
        uint32_t g = mirror_gadget(m, h);
        if (prev)
            WR32(prev, g);
        prev = g;
    }
}

/* The program's own gadgets (struct Gadget it filled in itself, linked behind a GadTools context
 * as BitSkim does with its image buttons): a host copy with its Images, Borders and IntuiTexts.
 * Boolean gadgets without SpecialInfo only; NextGadget is set by host_chain. */
static struct Image *imp_image(qrx_mos_t *m, gobj_t *o, uint32_t gi)
{
    struct Image *first = NULL, **link = &first;
    int n = 0;
    while (gi && qrx_mos_valid(m, gi, 20) && n++ < 16) {
        struct Image *im = (struct Image *)keep_alloc(o, sizeof(*im));
        uint32_t w = RD16(gi + 4), h = RD16(gi + 6), d = RD16(gi + 8), data = RD32(gi + 10);
        uint32_t bytes = (w + 15u) / 16u * 2u * h * d;
        if (!im)
            break;
        im->LeftEdge = (WORD)RD16(gi);
        im->TopEdge = (WORD)RD16(gi + 2);
        im->Width = (WORD)w;
        im->Height = (WORD)h;
        im->Depth = (WORD)d;
        im->PlanePick = qrx_mos_rd8(m, gi + 14);
        im->PlaneOnOff = qrx_mos_rd8(m, gi + 15);
        if (data && bytes && bytes <= (1u << 22) && qrx_mos_valid(m, data, bytes)) {
            UWORD *pd = (UWORD *)keep_alloc(o, bytes);
            uint32_t k;
            if (pd)
                for (k = 0; k < bytes / 2u; k++)
                    pd[k] = (UWORD)RD16(data + k * 2u);
            im->ImageData = pd;
        }
        *link = im;
        link = &im->NextImage;
        gi = RD32(gi + 16);
    }
    return first;
}

static struct Border *imp_border(qrx_mos_t *m, gobj_t *o, uint32_t gb)
{
    struct Border *first = NULL, **link = &first;
    int n = 0;
    while (gb && qrx_mos_valid(m, gb, 16) && n++ < 16) {
        struct Border *b = (struct Border *)keep_alloc(o, sizeof(*b));
        uint32_t cnt = qrx_mos_rd8(m, gb + 7), xy = RD32(gb + 8), k;
        if (!b)
            break;
        b->LeftEdge = (WORD)RD16(gb);
        b->TopEdge = (WORD)RD16(gb + 2);
        b->FrontPen = qrx_mos_rd8(m, gb + 4);
        b->BackPen = qrx_mos_rd8(m, gb + 5);
        b->DrawMode = qrx_mos_rd8(m, gb + 6);
        if (xy && cnt && qrx_mos_valid(m, xy, cnt * 4u)) {
            WORD *p = (WORD *)keep_alloc(o, cnt * 2u * sizeof(WORD));
            if (p) {
                for (k = 0; k < cnt * 2u; k++)
                    p[k] = (WORD)RD16(xy + k * 2u);
                b->XY = p;
                b->Count = (BYTE)cnt;
            }
        }
        *link = b;
        link = &b->NextBorder;
        gb = RD32(gb + 12);
    }
    return first;
}

static struct IntuiText *imp_itext(qrx_mos_t *m, gobj_t *o, uint32_t gt)
{
    struct IntuiText *first = NULL, **link = &first;
    int n = 0;
    while (gt && qrx_mos_valid(m, gt, 20) && n++ < 16) {
        struct IntuiText *it = (struct IntuiText *)keep_alloc(o, sizeof(*it));
        if (!it)
            break;
        it->FrontPen = qrx_mos_rd8(m, gt);
        it->BackPen = qrx_mos_rd8(m, gt + 1);
        it->DrawMode = qrx_mos_rd8(m, gt + 2);
        it->LeftEdge = (WORD)RD16(gt + 4);
        it->TopEdge = (WORD)RD16(gt + 6);
        it->ITextFont = host_textattr(m, o, RD32(gt + 8));
        it->IText = (STRPTR)G(RD32(gt + 12));
        *link = it;
        link = &it->NextText;
        gt = RD32(gt + 16);
    }
    return first;
}

/* an imported string gadget: the guest's buffer (and positions) into the host StringInfo, as the
 * program may have changed it before a refresh */
static void pull_string(qrx_mos_t *m, gobj_t *o)
{
    struct Gadget *h;
    struct StringInfo *si;
    uint32_t gs, buf;
    size_t n = 0;
    if (!o || !(o->flags & OF_IMPORT) || !o->a || !(h = (struct Gadget *)o->host) || !h->SpecialInfo)
        return;
    si = (struct StringInfo *)h->SpecialInfo;
    gs = o->a;
    buf = RD32(gs);
    if (buf && si->Buffer && si->MaxChars > 0) {
        while ((LONG)n < si->MaxChars - 1 && qrx_mos_valid(m, buf + (uint32_t)n, 1) &&
               qrx_mos_rd8(m, buf + (uint32_t)n))
            n++;
        if (n)
            qrx_mos_get(m, buf, si->Buffer, (uint32_t)n);
        si->Buffer[n] = 0;
    }
    si->NumChars = (WORD)n;
    si->BufferPos = (WORD)RD16(gs + 8);
    if (si->BufferPos > si->NumChars)
        si->BufferPos = si->NumChars;
    si->DispPos = (WORD)RD16(gs + 12);
    if (si->DispPos > si->NumChars)
        si->DispPos = 0;
    si->LongInt = (LONG)RD32(gs + 28);
}

static struct Gadget *import_gadget(qrx_mos_t *m, uint32_t g)
{
    struct Gadget *h = host_gad(m, g);
    gobj_t *o;
    uint16_t flags, type;
    int is_str;
    if (h) {
        pull_string(m, find_guest(m, K_GAD, g));
        return h;
    }
    if (!g || !qrx_mos_valid(m, g, 44))
        return h;
    flags = RD16(g + 12);
    type = RD16(g + 16);
    is_str = (type & GTYP_GTYPEMASK) == GTYP_STRGADGET && RD32(g + 34) && qrx_mos_valid(m, RD32(g + 34), 36);
    if (qrx_mos_env_on("QRX_MOS_GADLOG"))
        qrx_mos_log(m, "gadget %08x type %04x flags %04x act %04x at %d,%d %dx%d special %08x", g, type, flags,
                    RD16(g + 14), (int16_t)RD16(g + 4), (int16_t)RD16(g + 6), (int16_t)RD16(g + 8),
                    (int16_t)RD16(g + 10), RD32(g + 34));
    if (!is_str && ((type & GTYP_GTYPEMASK) != GTYP_BOOLGADGET || RD32(g + 34))) {
        if (m->trace)
            qrx_mos_log(m, "gadget %08x of type %04x is the program's own: not rebuilt", g, type);
        return NULL;
    }
    if (!(o = add_obj(m, K_GAD, g, NULL)))
        return NULL;
    h = (struct Gadget *)keep_alloc(o, sizeof(*h));
    if (!h) {
        drop_obj(o);
        return NULL;
    }
    o->host = h;
    o->flags |= OF_IMPORT;
    h->LeftEdge = (WORD)RD16(g + 4);
    h->TopEdge = (WORD)RD16(g + 6);
    h->Width = (WORD)RD16(g + 8);
    h->Height = (WORD)RD16(g + 10);
    h->Flags = flags;
    h->Activation = RD16(g + 14);
    h->GadgetType = type & ~GTYP_SYSTYPEMASK;
    if (flags & GFLG_GADGIMAGE) {
        h->GadgetRender = imp_image(m, o, RD32(g + 18));
        if ((flags & GFLG_GADGHIGHBITS) == GFLG_GADGHIMAGE)
            h->SelectRender = imp_image(m, o, RD32(g + 22));
    } else {
        h->GadgetRender = imp_border(m, o, RD32(g + 18));
        if ((flags & GFLG_GADGHIGHBITS) == GFLG_GADGHIMAGE)
            h->SelectRender = imp_border(m, o, RD32(g + 22));
    }
    h->GadgetText = imp_itext(m, o, RD32(g + 26));
    if (is_str) {
        /* a string gadget (DOpus' path fields): a host StringInfo with its own buffers, the
         * guest's text copied in (pull_string) and back with every message (sync_gadget) */
        uint32_t gs = RD32(g + 34), max = RD16(gs + 10);
        struct StringInfo *si = (struct StringInfo *)keep_alloc(o, sizeof(*si));
        if (!max)
            max = 1;
        if (si) {
            memset(si, 0, sizeof(*si));
            si->Buffer = (STRPTR)keep_alloc(o, max + 1);
            si->UndoBuffer = (STRPTR)keep_alloc(o, max + 1);
            si->MaxChars = (WORD)max;
        }
        if (si && si->Buffer && si->UndoBuffer) {
            memset(si->Buffer, 0, max + 1);
            memset(si->UndoBuffer, 0, max + 1);
            uint32_t ext = RD32(gs + 24);
            h->SpecialInfo = si;
            o->a = gs;
            /* GFLG_STRINGEXTEND: the program's pens (DOpus' path fields draw light on dark);
             * the font stays the window's */
            if ((flags & GFLG_STRINGEXTEND) && ext && qrx_mos_valid(m, ext, 12)) {
                struct StringExtend *se = (struct StringExtend *)keep_alloc(o, sizeof(*se));
                if (se) {
                    memset(se, 0, sizeof(*se));
                    se->Pens[0] = qrx_mos_rd8(m, ext + 4);
                    se->Pens[1] = qrx_mos_rd8(m, ext + 5);
                    se->ActivePens[0] = qrx_mos_rd8(m, ext + 6);
                    se->ActivePens[1] = qrx_mos_rd8(m, ext + 7);
                    se->InitialModes = RD32(ext + 8);
                    si->Extension = se;
                }
            }
            if (!si->Extension)
                h->Flags &= ~GFLG_STRINGEXTEND;
            pull_string(m, o);
        } else {
            h->GadgetType = (h->GadgetType & ~GTYP_GTYPEMASK) | GTYP_BOOLGADGET;
        }
    }
    h->MutualExclude = (LONG)RD32(g + 30);
    h->GadgetID = RD16(g + 38);
    h->UserData = (APTR)(IPTR)RD32(g + 40);
    return h;
}

/* the host list from guest gadget g on, linked like the guest's (count gadgets, -1 all); the
 * program's own gadgets are rebuilt on the way. Returns the host gadget of g. */
static struct Gadget *host_chain(qrx_mos_t *m, uint32_t g, int32_t count)
{
    struct Gadget *first = NULL, *prev = NULL, *h;
    uint32_t guard = 0;
    for (; g && count != 0 && guard++ < 1024; g = RD32(g), count--) {
        if (!(h = import_gadget(m, g)))
            break;
        if (!first)
            first = h;
        if (prev && prev->NextGadget != h)
            prev->NextGadget = h;
        prev = h;
    }
    return first;
}

static void unmirror_gadget(qrx_mos_t *m, gobj_t *o)
{
    if (o->a && !(o->flags & OF_IMPORT))     /* (an imported string gadget's is the program's) */
        qrx_mos_dealloc(m, o->a);
    if (o->c)
        qrx_mos_dealloc(m, o->c);
    if (!(o->flags & OF_IMPORT))
        qrx_mos_dealloc(m, o->guest);
    drop_obj(o);
}

static struct TextAttr *host_textattr(qrx_mos_t *m, gobj_t *o, uint32_t gta)
{
    struct TextAttr *ta;
    if (!gta || !(ta = (struct TextAttr *)keep_alloc(o, sizeof(*ta))))
        return NULL;
    ta->ta_Name = (STRPTR)G(RD32(gta));
    ta->ta_YSize = RD16(gta + 4);
    ta->ta_Style = qrx_mos_rd8(m, gta + 6);
    ta->ta_Flags = qrx_mos_rd8(m, gta + 7);
    return ta;
}

/* a guest struct List of named nodes (listview labels) as a host List */
static struct List *host_labels(qrx_mos_t *m, gobj_t *o, uint32_t gl)
{
    uint32_t n = 0, node;
    struct List *l;
    struct Node *nodes;
    for (node = RD32(gl); node && RD32(node) && n < 65536; node = RD32(node))
        n++;
    l = (struct List *)keep_alloc(o, sizeof(*l) + (n + 1) * sizeof(struct Node));
    if (!l)
        return NULL;
    nodes = (struct Node *)(l + 1);
    NEWLIST(l);
    n = 0;
    for (node = RD32(gl); node && RD32(node) && n < 65536; node = RD32(node), n++) {
        nodes[n].ln_Type = qrx_mos_rd8(m, node + 8);
        nodes[n].ln_Pri = (BYTE)qrx_mos_rd8(m, node + 9);
        nodes[n].ln_Name = (char *)G(RD32(node + 10));
        AddTail(l, &nodes[n]);
    }
    return l;
}

static STRPTR *host_strarray(qrx_mos_t *m, gobj_t *o, uint32_t ga)
{
    uint32_t n = 0, i;
    STRPTR *a;
    while (n < 1024 && RD32(ga + n * 4))
        n++;
    a = (STRPTR *)keep_alloc(o, (n + 1) * sizeof(STRPTR));
    if (!a)
        return NULL;
    for (i = 0; i < n; i++)
        a[i] = (STRPTR)G(RD32(ga + i * 4));
    return a;
}

/* guest GadTools tags -> host (calloc'ed); data the gadget keeps lives in o */
static struct TagItem *gt_tags(qrx_mos_t *m, gobj_t *o, uint32_t list)
{
    struct TagItem *t;
    uint32_t n = 0, guard = 0;
    t = (struct TagItem *)calloc(130, sizeof(*t));
    while (t && list && guard++ < 512 && n < 128) {
        uint32_t tag = RD32(list), d = RD32(list + 4);
        IPTR v;
        if (tag == TAG_DONE)
            break;
        if (tag == TAG_IGNORE) { list += 8; continue; }
        if (tag == TAG_MORE) { list = d; continue; }
        if (tag == TAG_SKIP) { list += 8 * (d + 1); continue; }
        list += 8;
        switch (tag) {
        case GTST_String: case GTTX_Text: case GTNM_Format: case GTSL_LevelFormat:
        case GTPA_ColorTable: case GA_Text:
            v = (IPTR)G(d);
            break;
        case GTCY_Labels: case GTMX_Labels:
            v = d ? (IPTR)host_strarray(m, o, d) : 0;
            break;
        case GTLV_Labels:
            if (d == 0xFFFFFFFFu)
                v = (IPTR)~0;
            else
                v = d ? (IPTR)host_labels(m, o, d) : 0;
            o->b = d;
            break;
        case GT_VisualInfo: {
            gobj_t *vi = find_guest(m, K_VI, d);
            v = vi ? (IPTR)vi->host : 0;
            break;
        }
        case GA_TextAttr: case GTMN_TextAttr:
            v = (IPTR)host_textattr(m, o, d);
            break;
        case GTSL_DispFunc: case GTST_EditHook: case GTLV_CallBack:
            if (m->trace)
                qrx_mos_log(m, "GadTools: hook tag 0x%08x is not passed on", tag);
            continue;
        default:
            v = (IPTR)(SIPTR)(int32_t)d;
            break;
        }
        t[n].ti_Tag = tag;
        t[n].ti_Data = v;
        n++;
    }
    if (t)
        t[n].ti_Tag = TAG_DONE;
    return t;
}

static uint32_t gt_createcontext(qrx_mos_t *m)
{
    struct Gadget *h = NULL, *ctx;
    uint32_t g;
    gobj_t *o;
    if (!libs_ok(m) || !GadToolsBase)
        return 0;
    ctx = CreateContext(&h);
    if (!ctx)
        return 0;
    g = mirror_gadget(m, ctx);
    o = find_guest(m, K_GAD, g);
    if (o)
        o->flags |= OF_CONTEXT;
    if (QRX_A(0))
        WR32(QRX_A(0), g);
    return g;
}

static uint32_t gt_creategadget(qrx_mos_t *m)
{
    uint32_t ng = QRX_A(1), prevg = QRX_A(0);
    struct Gadget *prev = host_gad(m, prevg) ? host_gad(m, prevg) : import_gadget(m, prevg), *h;
    struct NewGadget hng;
    struct TagItem *t;
    gobj_t tmp, *vi, *o;
    if (prevg && !prev && m->trace) {
        uint32_t k;
        char hex[200];
        for (k = 0; k < 44; k += 4)
            snprintf(hex + k / 4 * 9, 10, "%08x ", RD32(prevg + k));
        qrx_mos_log(m, "CreateGadgetA: previous %08x is not a gadget of GadTools: %s", prevg, hex);
    }
    if (!libs_ok(m) || !GadToolsBase || !ng || (prevg && !prev))
        return 0;
    memset(&tmp, 0, sizeof(tmp));   /* collects what the gadget keeps */
    memset(&hng, 0, sizeof(hng));
    hng.ng_LeftEdge = (WORD)RD16(ng + 0);
    hng.ng_TopEdge = (WORD)RD16(ng + 2);
    hng.ng_Width = (WORD)RD16(ng + 4);
    hng.ng_Height = (WORD)RD16(ng + 6);
    hng.ng_GadgetText = (CONST_STRPTR)G(RD32(ng + 8));
    hng.ng_TextAttr = host_textattr(m, &tmp, RD32(ng + 12));
    hng.ng_GadgetID = RD16(ng + 16);
    hng.ng_Flags = RD32(ng + 18);
    vi = find_guest(m, K_VI, RD32(ng + 22));
    hng.ng_VisualInfo = vi ? vi->host : NULL;
    hng.ng_UserData = (APTR)(IPTR)RD32(ng + 26);
    t = gt_tags(m, &tmp, QRX_A(2));
    h = CreateGadgetA(QRX_D(0), prev, &hng, t);
    free(t);
    if (!h) {
        drop_obj(&tmp);
        if (m->trace)
            qrx_mos_log(m, "CreateGadgetA(kind %u) failed", QRX_D(0));
        return 0;
    }
    /* GadTools may add helper gadgets (labels, arrows) in front of h */
    mirror_chain(m, prev ? prev : h);
    o = find_host(m, K_GAD, h);
    if (!o) {
        drop_obj(&tmp);
        return 0;
    }
    if (tmp.keep) {   /* labels and TextAttrs live as long as the gadget */
        struct keep *k = tmp.keep;
        while (k->next)
            k = k->next;
        k->next = o->keep;
        o->keep = tmp.keep;
    }
    o->b = tmp.b;
    o->flags |= (QRX_D(0) & 0xFFu) << 8;   /* the GadTools kind */
    if (QRX_D(0) == STRING_KIND || QRX_D(0) == INTEGER_KIND) {
        uint32_t list = QRX_A(2), guard = 0, max = QRX_D(0) == STRING_KIND ? 64 : 10;
        while (list && guard++ < 128 && RD32(list)) {   /* GTST_MaxChars, GTIN_MaxChars */
            if (RD32(list) == GTST_MaxChars || RD32(list) == GTIN_MaxChars)
                max = RD32(list + 4);
            list += 8;
        }
        attach_sinfo(m, o, max);
        sync_gadget(m, o);
    }
    return o->guest;
}

static uint32_t gt_freegadgets(qrx_mos_t *m)
{
    struct Gadget *h = host_gad(m, QRX_A(0)), *x;
    if (!h)
        return 0;
    gui_t *g = gui(m);
    uint32_t i;
    LONG n = 0;
    for (x = h; x; x = x->NextGadget) {
        gobj_t *o = find_host(m, K_GAD, x);
        n++;
        if (o)
            unmirror_gadget(m, o);
    }
    /* still in a window (QRXOS4 answers RemoveGList itself, and a program may free first): out
     * of it before the memory goes, or the window's list runs on into whatever is allocated
     * there next (Amelinium's text masks in a window's gadget list) */
    for (i = 0; g && i < g->top; i++) {
        struct Window *w;
        struct Gadget *k;
        if (g->obj[i].kind != K_WIN || !(w = (struct Window *)g->obj[i].host))
            continue;
        for (k = w->FirstGadget; k && k != h; k = k->NextGadget)
            ;
        if (k)
            RemoveGList(w, h, n);
    }
    FreeGadgets(h);
    return 0;
}

static uint32_t gt_setgadgetattrs(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_GAD, QRX_A(0));
    struct TagItem *t;
    if (!o)
        return 0;
    t = gt_tags(m, o, QRX_A(3));
    if (t)
        GT_SetGadgetAttrsA((struct Gadget *)o->host, host_win(m, QRX_A(1)), NULL, t);
    free(t);
    sync_gadget(m, o);
    return 0;
}

static uint32_t gt_getgadgetattrs(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_GAD, QRX_A(0));
    uint32_t list = QRX_A(3), guard = 0, count = 0;
    if (!o)
        return 0;
    while (list && guard++ < 64) {
        uint32_t tag = RD32(list), store = RD32(list + 4);
        struct TagItem one[2];
        IPTR v = 0;
        uint32_t gv;
        if (tag == TAG_DONE)
            break;
        list += 8;
        if (tag < TAG_USER)
            continue;
        one[0].ti_Tag = tag;
        one[0].ti_Data = (IPTR)&v;
        one[1].ti_Tag = TAG_DONE;
        if (GT_GetGadgetAttrsA((struct Gadget *)o->host, host_win(m, QRX_A(1)), NULL, one) != 1)
            continue;
        count++;
        switch (tag) {
        case GTST_String: case GTTX_Text: case GTNM_Format: {
            const char *str = (const char *)v;
            gv = guest_of_host_ptr(m, str);
            if (!gv && str) {   /* the gadget's own buffer: a guest copy */
                size_t n = strlen(str);
                if (o->c)
                    qrx_mos_dealloc(m, o->c);
                o->c = qrx_mos_alloc(m, (uint32_t)n + 1u, MEMF_CLEAR);
                if (o->c)
                    qrx_mos_put(m, o->c, str, (uint32_t)n);
                gv = o->c;
            }
            break;
        }
        case GTLV_Labels:
            gv = v == (IPTR)~0 ? 0xFFFFFFFFu : o->b;
            break;
        case GTCY_Labels: case GTMX_Labels: case GT_VisualInfo:
            gv = 0;
            break;
        default:
            gv = (uint32_t)v;
            break;
        }
        if (store)
            WR32(store, gv);
    }
    sync_gadget(m, o);
    return count;
}

static uint32_t gt_refreshwindow(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    if (w && GadToolsBase)
        GT_RefreshWindow(w, NULL);
    return 0;
}

static uint32_t gt_drawbevelbox(qrx_mos_t *m)
{
    struct RastPort *rp = host_rp(m, QRX_A(0));
    gobj_t tmp;
    struct TagItem *t;
    if (!rp || !GadToolsBase)
        return 0;
    memset(&tmp, 0, sizeof(tmp));
    t = gt_tags(m, &tmp, QRX_A(1));
    if (t)
        DrawBevelBoxA(rp, (WORD)QRX_D(0), (WORD)QRX_D(1), (WORD)QRX_D(2), (WORD)QRX_D(3), t);
    free(t);
    drop_obj(&tmp);
    return 0;
}

static uint32_t i_addglist(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    struct Gadget *g = host_chain(m, QRX_A(1), (int32_t)QRX_D(1));
    if (!w || !g)
        return (uint32_t)-1;
    return AddGList(w, g, QRX_D(0), (LONG)QRX_D(1), NULL);
}

static uint32_t i_removeglist(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    struct Gadget *g = host_gad(m, QRX_A(1));
    if (!w || !g)
        return (uint32_t)-1;
    return RemoveGList(w, g, (LONG)QRX_D(0));
}

/* the program's string gadgets from guest gadget g on (count, -1 all): their text to the host */
static void pull_chain(qrx_mos_t *m, uint32_t g, int32_t count)
{
    uint32_t guard = 0;
    for (; g && count != 0 && guard++ < 1024 && qrx_mos_valid(m, g, 44); g = RD32(g), count--)
        pull_string(m, find_guest(m, K_GAD, g));
}

static uint32_t i_refreshglist(qrx_mos_t *m)
{
    struct Gadget *g;
    pull_chain(m, QRX_A(0), (int32_t)QRX_D(0));
    g = host_gad(m, QRX_A(0));
    struct Window *w = host_win(m, QRX_A(1));
    if (g && w)
        RefreshGList(g, w, NULL, (LONG)QRX_D(0));
    return 0;
}

static uint32_t i_refreshgadgets(qrx_mos_t *m)
{
    struct Gadget *g;
    pull_chain(m, QRX_A(0), -1);
    g = host_gad(m, QRX_A(0));
    struct Window *w = host_win(m, QRX_A(1));
    if (g && w)
        RefreshGadgets(g, w, NULL);
    return 0;
}

static uint32_t i_ongadget(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_GAD, QRX_A(0));
    struct Window *w = host_win(m, QRX_A(1));
    if (o && w) {
        OnGadget((struct Gadget *)o->host, w, NULL);
        sync_gadget(m, o);
    }
    return 0;
}

static uint32_t i_offgadget(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_GAD, QRX_A(0));
    struct Window *w = host_win(m, QRX_A(1));
    if (o && w) {
        OffGadget((struct Gadget *)o->host, w, NULL);
        sync_gadget(m, o);
    }
    return 0;
}

static uint32_t i_activategadget(qrx_mos_t *m)
{
    struct Gadget *g = host_gad(m, QRX_A(0));
    struct Window *w = host_win(m, QRX_A(1));
    return (g && w) ? (ActivateGadget(g, w, NULL) ? 1 : 0) : 0;
}

static uint32_t gt_beginrefresh(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    if (w)
        BeginRefresh(w);
    return 0;
}

static uint32_t gt_endrefresh(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    if (w)
        EndRefresh(w, QRX_D(0) ? TRUE : FALSE);
    return 0;
}

static uint32_t i_setmenustrip(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    struct Menu *h = host_menu(m, QRX_A(1));
    if (!w || !h)
        return 0;
    return SetMenuStrip(w, h) ? 1 : 0;
}

static uint32_t i_resetmenustrip(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    struct Menu *h = host_menu(m, QRX_A(1));
    if (!w || !h)
        return 0;
    return ResetMenuStrip(w, h) ? 1 : 0;
}

static uint32_t i_clearmenustrip(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    if (w)
        ClearMenuStrip(w);
    return 0;
}

static uint32_t i_itemaddress(qrx_mos_t *m)
{
    struct Menu *h = host_menu(m, QRX_A(0));
    struct MenuItem *it;
    gobj_t *o;
    if (!h)
        return 0;
    it = ItemAddress(h, (UWORD)QRX_D(0));
    o = it ? find_host(m, K_ITEM, it) : NULL;
    if (!o)
        return 0;
    sync_item(m, o->guest, it);
    return o->guest;
}

static uint32_t i_onoffmenu(qrx_mos_t *m, int on)
{
    struct Window *w = host_win(m, QRX_A(0));
    if (!w)
        return 0;
    if (on)
        OnMenu(w, (UWORD)QRX_D(0));
    else
        OffMenu(w, (UWORD)QRX_D(0));
    if (w->MenuStrip)
        sync_menus(m, w->MenuStrip);
    return 0;
}

static uint32_t i_onmenu(qrx_mos_t *m) { return i_onoffmenu(m, 1); }
static uint32_t i_offmenu(qrx_mos_t *m) { return i_onoffmenu(m, 0); }

/* ------------------------------------------------------------- graphics */

#define RP_OR_RET(rp) struct RastPort *rp = host_rp(m, QRX_A(1)); if (!rp) return 0
/* the text functions: a RastPort without a bitmap measures too */
#define RP_TEXT_OR_RET(rp) struct RastPort *rp = host_rp_ex(m, QRX_A(1), 1); if (!rp) return 0

static uint32_t g_setapen(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    SetAPen(rp, QRX_D(0));
    WR8(QRX_A(1) + 25, QRX_D(0));
    return 0;
}

static uint32_t g_setbpen(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    SetBPen(rp, QRX_D(0));
    WR8(QRX_A(1) + 26, QRX_D(0));
    return 0;
}

static uint32_t g_setdrmd(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    SetDrMd(rp, QRX_D(0));
    WR8(QRX_A(1) + 28, QRX_D(0));
    return 0;
}

static uint32_t g_setabpendrmd(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    SetABPenDrMd(rp, QRX_D(0), QRX_D(1), QRX_D(2));
    sync_rp(m, QRX_A(1), rp);
    return 0;
}

static uint32_t g_move(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    Move(rp, (WORD)QRX_D(0), (WORD)QRX_D(1));
    WR16(QRX_A(1) + 36, rp->cp_x);
    WR16(QRX_A(1) + 38, rp->cp_y);
    return 0;
}

static uint32_t g_draw(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    Draw(rp, (WORD)QRX_D(0), (WORD)QRX_D(1));
    WR16(QRX_A(1) + 36, rp->cp_x);
    WR16(QRX_A(1) + 38, rp->cp_y);
    return 0;
}

static uint32_t g_rectfill(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    RectFill(rp, (WORD)QRX_D(0), (WORD)QRX_D(1), (WORD)QRX_D(2), (WORD)QRX_D(3));
    return 0;
}

static uint32_t g_eraserect(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    EraseRect(rp, (WORD)QRX_D(0), (WORD)QRX_D(1), (WORD)QRX_D(2), (WORD)QRX_D(3));
    return 0;
}

static uint32_t g_setrast(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    SetRast(rp, QRX_D(0));
    return 0;
}

static uint32_t g_writepixel(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    return (uint32_t)WritePixel(rp, (WORD)QRX_D(0), (WORD)QRX_D(1));
}

/* The pens of the last WriteChunkyPixels. On an 8-bit screen the host's bitmaps hold colours,
 * and ReadPixel gives back the first pen of that colour; a palette with the same colour twice
 * then reads another pen than was written (FireFront reads samples back after
 * p96WritePixelArray, and set each picture pixel by pixel when they differed). Until anything
 * else draws, ReadPixel answers from this copy. */

static uint32_t g_readpixel(qrx_mos_t *m)
{
    uint32_t before = gfx_ops;
    int32_t x = (int16_t)QRX_D(0), y = (int16_t)QRX_D(1);
    RP_OR_RET(rp);
    if (m->trace)
        qrx_mos_log(m, "ReadPixel: bm %08x copy %08x %s, %ux%u at %d,%d", QRX_A(1) ? RD32(QRX_A(1) + 4) : 0, wcp.gbm,
                    before == wcp.stamp ? "unchanged" : "drawn on", wcp.w, wcp.h, wcp.x0, wcp.y0);
    if (wcp.pen && before == wcp.stamp && QRX_A(1) && RD32(QRX_A(1) + 4) == wcp.gbm &&
        x >= wcp.x0 && y >= wcp.y0 && x < wcp.x0 + wcp.w && y < wcp.y0 + wcp.h) {
        wcp.stamp = gfx_ops;
        return wcp.pen[(uint32_t)(y - wcp.y0) * (uint32_t)wcp.w + (uint32_t)(x - wcp.x0)];
    }
    return (uint32_t)ReadPixel(rp, (WORD)x, (WORD)y);
}

/* ReadPixelArray8(A0 rp, D0 xstart, D1 ystart, D2 xstop, D3 ystop, A1 array, A2 temprp) and
 * ReadPixelLine8(A0 rp, D0 x, D1 y, D2 width, A2 array, A1 temprp): pen numbers, one byte each, rows of
 * the width rounded up to 16 (the autodocs); WritePixelArray8/WritePixelLine8 the other way. Pixel by
 * pixel on the host RastPort (the temporary RastPort is not needed for that). Aveterna reads its
 * pictures with them. */
static uint32_t pixel8(qrx_mos_t *m, int write, int line)
{
    struct RastPort *rp = host_rp(m, QRX_A(0));   /* (A0 here, not A1) */
    int32_t x0 = (int16_t)QRX_D(0), y0 = (int16_t)QRX_D(1), x1, y1, x, y;
    uint32_t arr = QRX_A(2), mod, n = 0;      /* (array A2, temprp A1: graphics_lib.fd) */
    UBYTE pen;
    if (!rp)
        return 0;
    if (qrx_mos_tracefn(write ? "WritePixelLine8" : "ReadPixelLine8")) {
        uint32_t gb = RD32(QRX_A(0) + 4);
        qrx_mos_log(m, "pixel8 rp %08x bm %08x: bpr %u rows %u flags %02x depth %u planes %08x %08x %08x; host depth %lu w %lu",
                    QRX_A(0), gb, gb ? RD16(gb) : 0, gb ? RD16(gb + 2) : 0, gb ? qrx_mos_rd8(m, gb + 4) : 0,
                    gb ? qrx_mos_rd8(m, gb + 5) : 0, gb ? RD32(gb + 8) : 0, gb ? RD32(gb + 12) : 0, gb ? RD32(gb + 16) : 0,
                    rp->BitMap ? (unsigned long)GetBitMapAttr(rp->BitMap, BMA_DEPTH) : 0,
                    rp->BitMap ? (unsigned long)GetBitMapAttr(rp->BitMap, BMA_WIDTH) : 0);
    }
    pen = GetAPen(rp);
    if (line) {
        x1 = x0 + (int32_t)(QRX_D(2) & 0xFFFFu) - 1;
        y1 = y0;
    } else {
        x1 = (int16_t)QRX_D(2);
        y1 = (int16_t)QRX_D(3);
    }
    if (!arr || x1 < x0 || y1 < y0)
        return 0;
    mod = line ? (uint32_t)(x1 - x0 + 1) : ((uint32_t)(x1 - x0 + 1) + 15u) & ~15u;
    if (!qrx_mos_valid(m, arr, mod * (uint32_t)(y1 - y0 + 1)))
        return 0;
    for (y = y0; y <= y1; y++)
        for (x = x0; x <= x1; x++) {
            uint32_t a = arr + (uint32_t)(y - y0) * mod + (uint32_t)(x - x0);
            if (write) {
                SetAPen(rp, qrx_mos_rd8(m, a));
                WritePixel(rp, (WORD)x, (WORD)y);
            } else {
                LONG c = ReadPixel(rp, (WORD)x, (WORD)y);
                qrx_mos_wr8(m, a, (uint8_t)(c < 0 ? 0 : c));
            }
            n++;
        }
    if (write)
        SetAPen(rp, pen);
    if (qrx_mos_tracefn(write ? "WritePixelLine8" : "ReadPixelLine8")) {
        char hx[200];
        uint32_t k, c = mod > 32 ? 32 : mod;
        for (k = 0; k < c; k++)
            snprintf(hx + 2 * k, 3, "%02x", qrx_mos_rd8(m, arr + k));
        qrx_mos_log(m, "pixel8 %s y %d: %s", write ? "W" : "R", (int)y0, hx);
    }
    return n;
}
/* BltTemplate(A0 source, D0 srcX, D1 srcMod, A1 destRP, D2 destX, D3 destY, D4 sizeX, D5 sizeY): the
 * one-bit template lies in guest memory, which the host addresses directly (Aveterna's text) */
static uint32_t g_blttemplate(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    uint32_t src = QRX_A(0), mod = QRX_D(1) & 0xFFFFu, h = QRX_D(5) & 0xFFFFu;
    if (!src || !qrx_mos_valid(m, src, mod * (h ? h : 1u)))
        return 0;
    BltTemplate((PLANEPTR)(m->mem + src), (WORD)QRX_D(0), (WORD)mod, rp, (WORD)QRX_D(2), (WORD)QRX_D(3),
                (WORD)QRX_D(4), (WORD)h);
    return 0;
}
static uint32_t g_readpixelarray8(qrx_mos_t *m) { return pixel8(m, 0, 0); }
static uint32_t g_readpixelline8(qrx_mos_t *m) { return pixel8(m, 0, 1); }
static uint32_t g_writepixelarray8(qrx_mos_t *m) { return pixel8(m, 1, 0); }
static uint32_t g_writepixelline8(qrx_mos_t *m) { return pixel8(m, 1, 1); }

static uint32_t g_drawellipse(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    DrawEllipse(rp, (WORD)QRX_D(0), (WORD)QRX_D(1), (WORD)QRX_D(2), (WORD)QRX_D(3));
    return 0;
}

static uint32_t g_polydraw(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    if (QRX_D(0) && qrx_mos_valid(m, QRX_A(0), QRX_D(0) * 4))
        PolyDraw(rp, (WORD)QRX_D(0), (WORD *)G(QRX_A(0)));
    WR16(QRX_A(1) + 36, rp->cp_x);
    WR16(QRX_A(1) + 38, rp->cp_y);
    return 0;
}

static uint32_t g_scrollraster(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    ScrollRaster(rp, (WORD)QRX_D(0), (WORD)QRX_D(1), (WORD)QRX_D(2), (WORD)QRX_D(3),
                 (WORD)QRX_D(4), (WORD)QRX_D(5));
    return 0;
}

/* Text() for the programs' strings. AROS' own builds the glyphs into a raster sized by
 * TextExtent() without bounds: an italic line's last rows reach before it, a glyph wider than a
 * fixed font's XSize past its end, and either overwrote the memory next to it (Amelinium's pages
 * broke a window's gadget list). Here the same glyphs, every bit checked against the raster, which
 * BltTemplate() then puts in the RastPort (clipped there to its layer or bitmap). Colour and
 * anti-aliased fonts still go through Text(). */
void qrx_mos_safe_text(struct RastPort *rp, CONST_STRPTR s, ULONG n)
{
    struct TextFont *tf = rp ? rp->Font : NULL;
    LONG x, minx = 0x7fffffff, maxx = -0x7fffffff, w, h, bpr, base, len, row, gx, smear;
    ULONG i, pass;
    int bold, italic;
    UBYTE *ras = NULL;
    if (!tf || !n)
        return;
    if ((tf->tf_Style & FSF_COLORFONT) || !tf->tf_CharLoc || !tf->tf_CharData) {
        Text(rp, s, n);
        return;
    }
    bold = (rp->AlgoStyle & FSF_BOLD) != 0;
    italic = (rp->AlgoStyle & FSF_ITALIC) != 0;
    h = tf->tf_YSize;
    base = tf->tf_Baseline;
    smear = bold ? tf->tf_BoldSmear : 0;
    len = TextLength(rp, s, n);
    bpr = 0;
    w = 0;
    for (pass = 0; pass < 2; pass++) {
        x = 0;
        for (i = 0; i < n; i++) {
            UBYTE c = s[i];
            ULONG idx = (c < tf->tf_LoChar || c > tf->tf_HiChar) ? (ULONG)(tf->tf_HiChar - tf->tf_LoChar + 1)
                                                                  : (ULONG)(c - tf->tf_LoChar);
            ULONG loc = ((ULONG *)tf->tf_CharLoc)[idx];
            LONG gw = loc & 0xffff, gp = loc >> 16, b;
            if (tf->tf_CharKern)
                x += ((WORD *)tf->tf_CharKern)[idx];
            if (!pass) {
                LONG l = x - (italic ? h / 2 + 1 : 0), r = x + gw - 1 + smear + (italic ? base / 2 + 1 : 0);
                if (gw && l < minx)
                    minx = l;
                if (gw && r > maxx)
                    maxx = r;
            } else
                for (b = 0; b <= smear; b += smear ? smear : 1)
                    for (row = 0; row < h; row++) {
                        const UBYTE *gd = (const UBYTE *)tf->tf_CharData + row * tf->tf_Modulo;
                        LONG at = x + b + (italic ? (base - row) >> 1 : 0) - minx;
                        for (gx = 0; gx < gw; gx++) {
                            LONG bit = gp + gx, col = at + gx;
                            if (!(gd[bit >> 3] & (0x80 >> (bit & 7))) || col < 0 || col >= w)
                                continue;
                            ras[row * bpr + (col >> 3)] |= (UBYTE)(0x80 >> (col & 7));
                        }
                    }
            x += (tf->tf_CharSpace ? ((WORD *)tf->tf_CharSpace)[idx] : tf->tf_XSize) + rp->TxSpacing;
        }
        if (!pass) {
            if (maxx < minx || maxx - minx > 16384 || h <= 0)
                break;
            if (rp->AlgoStyle & FSF_UNDERLINED) {
                if (minx > 0)
                    minx = 0;
                if (maxx < len - 1)
                    maxx = len - 1;
            }
            w = maxx - minx + 1;
            bpr = ((w + 15) & ~15) / 8;
            if (!(ras = AllocRaster(w, h)))
                break;
            memset(ras, 0, (size_t)bpr * (size_t)h);
        }
    }
    if (ras) {
        if (rp->AlgoStyle & FSF_UNDERLINED) {
            LONG u = base + 1;
            if (u < h - 1)
                u++;
            if (u < h)
                for (gx = -minx; gx < len - minx && gx < w; gx++)
                    if (gx >= 0)
                        ras[u * bpr + (gx >> 3)] |= (UBYTE)(0x80 >> (gx & 7));
        }
        BltTemplate((PLANEPTR)ras, 0, bpr, rp, rp->cp_x + minx, rp->cp_y - base, w, h);
        FreeRaster(ras, w, h);
    }
    Move(rp, rp->cp_x + len, rp->cp_y);
}

static uint32_t g_text(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    if (qrx_mos_valid(m, QRX_A(0), (QRX_D(0) & 0xffffu)))
        qrx_mos_safe_text(rp, (CONST_STRPTR)G(QRX_A(0)), (QRX_D(0) & 0xffffu));
    WR16(QRX_A(1) + 36, rp->cp_x);
    WR16(QRX_A(1) + 38, rp->cp_y);
    return 0;
}

/* intuition PrintIText(rp A0, itext A1, left D0, top D1): struct IntuiText FrontPen 0, BackPen 1,
 * DrawMode 2, LeftEdge 4, TopEdge 6, ITextFont 8, IText 12, NextText 16; in the RastPort's font */
static uint32_t i_printitext(qrx_mos_t *m)
{
    struct RastPort *rp = host_rp(m, QRX_A(0));
    uint32_t it = QRX_A(1), n = 0;
    int32_t left = (int16_t)QRX_D(0), top = (int16_t)QRX_D(1);
    if (!rp)
        return 0;
    while (it && qrx_mos_valid(m, it, 20) && n++ < 64) {
        uint32_t str = RD32(it + 12);
        char buf[256];
        qrx_mos_str(m, str, buf, sizeof(buf));
        SetAPen(rp, qrx_mos_rd8(m, it));
        SetBPen(rp, qrx_mos_rd8(m, it + 1));
        SetDrMd(rp, qrx_mos_rd8(m, it + 2));
        Move(rp, left + (int16_t)RD16(it + 4), top + (int16_t)RD16(it + 6) + rp->TxBaseline);
        qrx_mos_safe_text(rp, (CONST_STRPTR)buf, strlen(buf));
        it = RD32(it + 16);
    }
    return 0;
}

/* intuition IntuiTextLength(itext A0): the width of it_IText (12) in it_ITextFont (8, a TextAttr),
 * or in the system's default font */
static uint32_t i_intuitextlength(qrx_mos_t *m)
{
    uint32_t it = QRX_A(0), ta, len;
    struct RastPort rp;
    struct TextFont *tf = NULL;
    char buf[256];
    if (!libs_ok(m) || !it || !qrx_mos_valid(m, it, 20))
        return 0;
    qrx_mos_str(m, RD32(it + 12), buf, sizeof(buf));
    ta = RD32(it + 8);
    if (ta && qrx_mos_valid(m, ta, 8) && RD32(ta)) {
        struct TextAttr hta;
        hta.ta_Name = (STRPTR)G(RD32(ta));
        hta.ta_YSize = RD16(ta + 4);
        hta.ta_Style = qrx_mos_rd8(m, ta + 6);
        hta.ta_Flags = qrx_mos_rd8(m, ta + 7);
        tf = OpenFont(&hta);
    }
    InitRastPort(&rp);
    if (tf)
        SetFont(&rp, tf);
    len = (uint32_t)TextLength(&rp, (CONST_STRPTR)buf, strlen(buf));
    if (tf)
        CloseFont(tf);
    return len;
}

/* intuition DrawImage(rp A0, image A1, left D0, top D1): struct Image LeftEdge 0, TopEdge 2,
 * Width 4, Height 6, Depth 8, ImageData 10 (planar words, one plane after the other),
 * PlanePick 14, PlaneOnOff 15, NextImage 16. Planes not picked take their bit from PlaneOnOff;
 * the pens go to the RastPort with WriteChunkyPixels. */
static uint32_t i_drawimage(qrx_mos_t *m)
{
    struct RastPort *rp = host_rp(m, QRX_A(0));
    uint32_t im = QRX_A(1), n = 0;
    int32_t left = (int16_t)QRX_D(0), top = (int16_t)QRX_D(1);
    if (!rp)
        return 0;
    while (im && qrx_mos_valid(m, im, 20) && n++ < 64) {
        int32_t w = (int16_t)RD16(im + 4), h = (int16_t)RD16(im + 6), d = (int16_t)RD16(im + 8);
        uint32_t data = RD32(im + 10), wpr = ((uint32_t)w + 15u) / 16u, plane = 0;
        uint8_t pick = qrx_mos_rd8(m, im + 14), onoff = qrx_mos_rd8(m, im + 15);
        if (w > 0 && h > 0 && w <= 4096 && h <= 4096 && d >= 0 && d <= 8 &&
            (!data || qrx_mos_valid(m, data, wpr * 2u * (uint32_t)h * (uint32_t)d))) {
            UBYTE *pix = calloc((size_t)w * (size_t)h, 1);
            int b, x, y;
            if (pix) {
                for (b = 0; b < 8; b++) {
                    if (pick & (1u << b)) {
                        if ((int)plane < d && data) {
                            uint32_t pa = data + plane * wpr * 2u * (uint32_t)h;
                            for (y = 0; y < h; y++)
                                for (x = 0; x < w; x++)
                                    if (qrx_mos_rd8(m, pa + (uint32_t)y * wpr * 2u + (uint32_t)x / 8u) & (0x80u >> (x & 7)))
                                        pix[y * w + x] |= (UBYTE)(1u << b);
                        }
                        plane++;
                    } else if (onoff & (1u << b))
                        for (x = 0; x < w * h; x++)
                            pix[x] |= (UBYTE)(1u << b);
                }
                WriteChunkyPixels(rp, left + (int16_t)RD16(im), top + (int16_t)RD16(im + 2),
                                  left + (int16_t)RD16(im) + w - 1, top + (int16_t)RD16(im + 2) + h - 1,
                                  pix, w);
                free(pix);
            }
        }
        im = RD32(im + 16);
    }
    return 0;
}

/* AddGadget(window A0, gadget A1, position D0): AddGList with one gadget */
static uint32_t i_addgadget(qrx_mos_t *m)
{
    struct Window *w = host_win(m, QRX_A(0));
    struct Gadget *g = import_gadget(m, QRX_A(1));
    if (!w || !g)
        return (uint32_t)-1;
    return AddGList(w, g, QRX_D(0), 1, NULL);
}

/* Text, TextLength, TextExtent: the count is a UWORD (D0's upper half may hold anything) */
static uint32_t g_textlength(qrx_mos_t *m)
{
    RP_TEXT_OR_RET(rp);
    if (!qrx_mos_valid(m, QRX_A(0), (QRX_D(0) & 0xffffu)))
        return 0;
    return (uint32_t)TextLength(rp, (CONST_STRPTR)G(QRX_A(0)), (QRX_D(0) & 0xffffu));
}

/* TextExtent(rp A1, string A0, count D0, textExtent A2): struct TextExtent is te_Width,
 * te_Height and te_Extent (MinX, MinY, MaxX, MaxY), all WORDs. */
static uint32_t g_textextent(qrx_mos_t *m)
{
    struct TextExtent te;
    uint32_t t = QRX_A(2);
    RP_TEXT_OR_RET(rp);
    if (!t || !qrx_mos_valid(m, QRX_A(0), (QRX_D(0) & 0xffffu)) || !qrx_mos_valid(m, t, 12))
        return 0;
    TextExtent(rp, (CONST_STRPTR)G(QRX_A(0)), (QRX_D(0) & 0xffffu), &te);
    WR16(t, te.te_Width);
    WR16(t + 2, te.te_Height);
    WR16(t + 4, te.te_Extent.MinX);
    WR16(t + 6, te.te_Extent.MinY);
    WR16(t + 8, te.te_Extent.MaxX);
    WR16(t + 10, te.te_Extent.MaxY);
    return 0;
}

static uint32_t g_openfont(qrx_mos_t *m)
{
    uint32_t ta = QRX_A(0), f;
    struct TextAttr hta;
    struct TextFont *tf;
    gobj_t *o;
    if (!libs_ok(m))
        return 0;
    hta.ta_Name = (STRPTR)G(RD32(ta));
    hta.ta_YSize = RD16(ta + 4);
    hta.ta_Style = qrx_mos_rd8(m, ta + 6);
    hta.ta_Flags = qrx_mos_rd8(m, ta + 7);
    tf = OpenFont(&hta);
    if (!tf)
        return 0;
    f = font_mirror(m, tf);
    o = find_guest(m, K_FONT, f);
    if (o && o->c++) /* already open: AROS counted this OpenFont */
        ;
    return f;
}

static uint32_t g_closefont(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_FONT, QRX_A(1));
    if (o && o->c) {
        o->c--;
        CloseFont((struct TextFont *)o->host);
    }
    return 0;
}

/* ------------------------------------------------------------ diskfont */

static uint32_t df_opendiskfont(qrx_mos_t *m)
{
    uint32_t ta = QRX_A(0), f;
    struct TextAttr hta;
    struct TextFont *tf;
    gobj_t *o;
    if (!libs_ok(m) || !DiskfontBase || !ta)
        return 0;
    hta.ta_Name = (STRPTR)G(RD32(ta));
    hta.ta_YSize = RD16(ta + 4);
    hta.ta_Style = qrx_mos_rd8(m, ta + 6) & ~FSF_TAGGED;
    hta.ta_Flags = qrx_mos_rd8(m, ta + 7);
    /* a size or style the font was not designed in is made by diskfont's scaling, which
     * crashed in QRX OS One 64 (PuTTY's 11 point topaz): the designed one first, else the
     * nearest font in memory (graphics' OpenFont) */
    {
        UBYTE fl = hta.ta_Flags;
        qrx_mos_log(m, "OpenDiskFont %s/%u style %u flags 0x%x", hta.ta_Name ? (const char *)hta.ta_Name : "?",
                    hta.ta_YSize, hta.ta_Style, fl);
        hta.ta_Flags = fl | FPF_DESIGNED;
        tf = OpenDiskFont(&hta);
        if (!tf) {
            hta.ta_Flags = fl;
            tf = OpenFont(&hta);
        }
    }
    if (!tf)
        return 0;
    f = font_mirror(m, tf);
    o = find_guest(m, K_FONT, f);
    if (o)
        o->c++;
    else
        CloseFont(tf);
    return o ? f : 0;
}

/* AvailFonts(buffer, bytes, flags): the host list, rewritten for the guest:
 * UWORD count, then 10-byte AvailFonts (14-byte TAvailFonts with
 * AFF_TAGGED), then the names. */
static uint32_t df_availfonts(qrx_mos_t *m)
{
    uint32_t gbuf = QRX_A(0), gsize = QRX_D(0), flags = QRX_D(1);
    int tagged = (flags & AFF_TAGGED) != 0;
    uint32_t esize = tagged ? 14 : 10, need, i, n, names, pos;
    LONG hsize = 8192, more;
    UBYTE *hbuf = NULL;
    struct AvailFontsHeader *afh;
    if (!libs_ok(m) || !DiskfontBase)
        return gsize + 1;
    for (;;) {
        free(hbuf);
        hbuf = (UBYTE *)calloc(1, (size_t)hsize);
        if (!hbuf)
            return gsize + 1;
        more = AvailFonts((STRPTR)hbuf, hsize, (LONG)flags);
        if (more <= 0)
            break;
        hsize += more + 1024;
    }
    afh = (struct AvailFontsHeader *)hbuf;
    n = afh->afh_NumEntries;
    names = 0;
    for (i = 0; i < n; i++) {
        const char *nm = tagged ? (const char *)((struct TAvailFonts *)&afh[1])[i].taf_Attr.tta_Name
                                : (const char *)((struct AvailFonts *)&afh[1])[i].af_Attr.ta_Name;
        names += (uint32_t)strlen(nm ? nm : "") + 1;
    }
    need = 2 + n * esize + names;
    if (need > gsize || !qrx_mos_valid(m, gbuf, need)) {
        free(hbuf);
        return need - (need > gsize ? gsize : 0);
    }
    WR16(gbuf, n);
    pos = 2 + n * esize;
    for (i = 0; i < n; i++) {
        uint32_t e = gbuf + 2 + i * esize;
        UWORD type;
        struct TextAttr *a;
        const char *nm;
        if (tagged) {
            struct TAvailFonts *t = &((struct TAvailFonts *)&afh[1])[i];
            type = t->taf_Type;
            a = (struct TextAttr *)&t->taf_Attr;
        } else {
            struct AvailFonts *t = &((struct AvailFonts *)&afh[1])[i];
            type = t->af_Type;
            a = &t->af_Attr;
        }
        nm = a->ta_Name ? (const char *)a->ta_Name : "";
        qrx_mos_put(m, gbuf + pos, nm, (uint32_t)strlen(nm) + 1u);
        WR16(e, type);
        WR32(e + 2, gbuf + pos);
        WR16(e + 6, a->ta_YSize);
        WR8(e + 8, a->ta_Style & ~FSF_TAGGED);   /* no tag lists for the guest */
        WR8(e + 9, a->ta_Flags);
        if (tagged)
            WR32(e + 10, 0);
        pos += (uint32_t)strlen(nm) + 1u;
    }
    free(hbuf);
    return 0;
}

static uint32_t g_setfont(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_FONT, QRX_A(0));
    RP_TEXT_OR_RET(rp);
    if (o) {
        SetFont(rp, (struct TextFont *)o->host);
        sync_rp(m, QRX_A(1), rp);
    }
    return 0;
}

static uint32_t g_waittof(qrx_mos_t *m)
{
    qrx_mos_gui_planar(m);
    shadows_flush(m);
    /* with other tasks: they run until the next frame (a task in a loop of WaitTOF, SDL's
     * thread, uses few instructions and would keep its time slice, while the host WaitTOF
     * holds every task of the program) */
    if (qrx_mos_can_block(m)) {
        uint64_t now = qrx_mos_now_ms();
        m->block = QRX_MOS_BLOCK_SLEEP;
        m->block_until = now + 20u - now % 20u;
        return 0;
    }
    if (libs_ok(m))
        WaitTOF();
    return 0;
}

static uint32_t g_nop(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

/* WaitBOVP: no beam to wait for; a frame point for what was written into locked bitmaps */
static uint32_t g_waitbovp(qrx_mos_t *m)
{
    shadows_flush(m);
    return 0;
}

static uint32_t g_obtainbestpen(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_CM, QRX_A(0));
    if (!o)
        return (uint32_t)-1;
    return (uint32_t)ObtainBestPenA((struct ColorMap *)o->host, QRX_D(1), QRX_D(2),
                                    QRX_D(3), NULL);
}

/* FindColor(cm A3, r D1, g D2, b D3, maxpen D4): the nearest pen of the colour map */
static uint32_t g_findcolor(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_CM, QRX_A(3));
    if (!o)
        return 1;
    return (uint32_t)FindColor((struct ColorMap *)o->host, QRX_D(1), QRX_D(2), QRX_D(3), (LONG)QRX_D(4));
}

static uint32_t g_releasepen(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_CM, QRX_A(0));
    if (o)
        ReleasePen((struct ColorMap *)o->host, QRX_D(0));
    return 0;
}

static uint32_t g_setrpattrs(qrx_mos_t *m)
{
    struct RastPort *rp = host_rp(m, QRX_A(0));
    uint32_t list = QRX_A(1), guard = 0;
    if (!rp)
        return 0;
    while (list && guard++ < 64) {
        uint32_t t = RD32(list), d = RD32(list + 4);
        struct TagItem one[2];
        if (t == 0)
            break;
        list += 8;
        one[0].ti_Tag = t;
        one[0].ti_Data = (IPTR)d;
        one[1].ti_Tag = TAG_DONE;
        if (t == RPTAG_Font) {
            gobj_t *o = find_guest(m, K_FONT, d);
            if (!o)
                continue;
            one[0].ti_Data = (IPTR)o->host;
        } else if (t == RPTAG_DrawBounds || t == RPTAG_ClipRectangle) {
            continue;
        } else if (t == 0x80000009u || t == 0x8000000Au) {
            /* AmigaOS 4's RPTAG_APenColor/BPenColor (0xAARRGGBB): AROS' RPTAG_FgColor/BgColor
             * with RPTAG_PenMode FALSE (its next SetAPen goes back to pens) */
            struct TagItem two[3];
            two[0].ti_Tag = RPTAG_PenMode;
            two[0].ti_Data = FALSE;
            two[1].ti_Tag = t == 0x80000009u ? RPTAG_FgColor : RPTAG_BgColor;
            two[1].ti_Data = (IPTR)d;
            two[2].ti_Tag = TAG_DONE;
            SetRPAttrsA(rp, two);
            continue;
        } else if (t == 0x8000000Bu) {
            continue;                       /* RPTAG_OPenColor: no AROS counterpart */
        }
        SetRPAttrsA(rp, one);
    }
    sync_rp(m, QRX_A(0), rp);
    return 0;
}

static uint32_t g_getrpattrs(qrx_mos_t *m)
{
    struct RastPort *rp = host_rp(m, QRX_A(0));
    uint32_t list = QRX_A(1), guard = 0;
    if (!rp)
        return 0;
    while (list && guard++ < 64) {
        uint32_t t = RD32(list), d = RD32(list + 4);
        IPTR v = 0;
        struct TagItem one[2];
        if (t == 0)
            break;
        list += 8;
        one[0].ti_Tag = t;
        one[0].ti_Data = (IPTR)&v;
        one[1].ti_Tag = TAG_DONE;
        if (t == RPTAG_DrawBounds || t == RPTAG_ClipRectangle)
            continue;
        GetRPAttrsA(rp, one);
        if (t == RPTAG_Font)
            v = font_mirror(m, (struct TextFont *)v);
        WR32(d, (uint32_t)v);
    }
    return 0;
}

static uint32_t g_writechunkypixels(qrx_mos_t *m)
{
    struct RastPort *rp = host_rp(m, QRX_A(0));
    int32_t x0 = (int16_t)QRX_D(0), y0 = (int16_t)QRX_D(1), w = (int16_t)QRX_D(2) - x0 + 1,
            h = (int16_t)QRX_D(3) - y0 + 1, y;
    uint32_t src = QRX_A(2), mod = QRX_D(4);
    if (!rp)
        return 0;
    WriteChunkyPixels(rp, QRX_D(0), QRX_D(1), QRX_D(2), QRX_D(3), (UBYTE *)G(src), mod);
    free(wcp.pen);
    wcp.pen = NULL;
    if (w > 0 && h > 0 && (uint64_t)w * (uint64_t)h <= 4u << 20 && src &&
        qrx_mos_valid(m, src, mod * (uint32_t)(h - 1) + (uint32_t)w) &&
        (wcp.pen = malloc((size_t)w * (size_t)h)) != NULL) {
        for (y = 0; y < h; y++)
            memcpy(wcp.pen + (size_t)y * (size_t)w, m->mem + src + (uint32_t)y * mod, (size_t)w);
        wcp.gbm = RD32(QRX_A(0) + 4);
        wcp.x0 = x0; wcp.y0 = y0; wcp.w = w; wcp.h = h;
        wcp.stamp = gfx_ops;
    }
    return 0;
}

static struct planar *planar_of_bm(qrx_mos_t *m, uint32_t gbm);
static uint32_t g_getbitmapattr(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_BM, QRX_A(0));
    /* a planar screen's BitMap, or one the program built itself (InitBitMap: DOpus 5 decodes its
     * images only into as many rows and planes as GetBitMapAttr says): its guest fields */
    if (planar_of_bm(m, QRX_A(0)) || (o && (o->flags & OF_PLANAR)) ||
        (!o && QRX_A(0) && qrx_mos_valid(m, QRX_A(0), 40) && RD16(QRX_A(0)) && RD16(QRX_A(0) + 2) &&
         qrx_mos_rd8(m, QRX_A(0) + 5) >= 1 && qrx_mos_rd8(m, QRX_A(0) + 5) <= 8)) {
        uint32_t b = QRX_A(0);
        switch (QRX_D(1)) {
        case 0: return RD16(b + 2);               /* BMA_HEIGHT */
        case 4: return qrx_mos_rd8(m, b + 5);     /* BMA_DEPTH */
        case 8: return RD16(b) * 8u;              /* BMA_WIDTH */
        case 12: return qrx_mos_rd8(m, b + 4);    /* BMA_FLAGS */
        default: return 0;
        }
    }
    if (!o)
        return 0;
    return (uint32_t)GetBitMapAttr((struct BitMap *)o->host, QRX_D(1));
}

/* ------------------------------------------- mirrors for the MUI layer
 * Zune's windows, RastPorts and DrawInfos as a custom class sees them
 * (_window(obj), _rp(obj), _dri(obj)): mirrors of objects QRXMorphOS does
 * not own. */

uint32_t qrx_mos_gui_font(qrx_mos_t *m, void *tf)
{
    return libs_ok(m) ? font_mirror(m, (struct TextFont *)tf) : 0;
}


/* an ARGB picture of w x h on a screen: scaled to fill it with its aspect kept (nearest pixel),
 * centred, black around it (as a Vampire's monitor shows SAGA's picture) */
static void scale_present(struct Screen *scr, const uint8_t *buf, uint32_t w, uint32_t h)
{
    uint32_t x, y;
    {
        /* a Vampire's monitor shows SAGA's picture filling the screen: scaled to the program's
         * screen with its aspect kept (nearest pixel), centred, black around it */
        static uint8_t *big;
        static size_t bigsz;
        static uint32_t *xmap;
        static uint32_t xmap_n;
        uint32_t sw = (uint32_t)scr->Width, sh = (uint32_t)scr->Height, dw, dh, ox, oy;
        if (!sw || !sh)
            return;
        if ((uint64_t)sw * h <= (uint64_t)sh * w) {      /* width-bound */
            dw = sw;
            dh = (uint32_t)((uint64_t)h * sw / w);
        } else {
            dh = sh;
            dw = (uint32_t)((uint64_t)w * sh / h);
        }
        if (!dw || !dh)
            return;
        ox = (sw - dw) / 2;
        oy = (sh - dh) / 2;
        if (dw == w && dh == h && !ox && !oy) {
            WritePixelArray(buf, 0, 0, (UWORD)(w * 4), &scr->RastPort, 0, 0, (UWORD)w, (UWORD)h, RECTFMT_ARGB);
        } else {
            if (bigsz < (size_t)sw * sh * 4) {
                free(big);
                bigsz = (size_t)sw * sh * 4;
                big = (uint8_t *)calloc(1, bigsz);
                if (!big) { bigsz = 0; return; }
            }
            if (xmap_n < dw) {
                free(xmap);
                xmap = (uint32_t *)malloc(dw * sizeof(*xmap));
                xmap_n = xmap ? dw : 0;
                if (!xmap) return;
            }
            for (x = 0; x < dw; x++)
                xmap[x] = (uint32_t)((uint64_t)x * w / dw);
            memset(big, 0, (size_t)sw * sh * 4);         /* the border */
            for (y = 0; y < dh; y++) {
                const uint32_t *sp = (const uint32_t *)(buf + (size_t)((uint64_t)y * h / dh) * w * 4);
                uint32_t *o = (uint32_t *)(big + ((size_t)(oy + y) * sw + ox) * 4);
                for (x = 0; x < dw; x++)
                    o[x] = sp[xmap[x]];
            }
            WritePixelArray(big, 0, 0, (UWORD)(sw * 4), &scr->RastPort, 0, 0, (UWORD)sw, (UWORD)sh, RECTFMT_ARGB);
        }
    }
}

/* ------------------------------------------------------- planar screens
 * (QRXOS3) An AmigaOS 3 program that opens a screen of up to 256 colours may write its bitplanes
 * itself (BitMap.Planes, after checking GetBitMapAttr's BMF_STANDARD; OpenLara's c2p). Such a
 * screen's BitMap gets planes in guest memory; whenever the shown planes changed (WaitTOF and
 * the chip clock look 50 times a second) they are blitted onto the host screen. A program that
 * only draws through graphics.library never touches them and keeps its host screen as it is.
 * AllocScreenBuffer/ChangeScreenBuffer swap the BitMap shown (double buffering). */
static struct planar *planar_of(qrx_mos_t *m, uint32_t gscr)
{
    gui_t *g = gui(m);
    unsigned i;
    for (i = 0; g && i < 4; i++)
        if (g->planar[i].scr && g->planar[i].scr == gscr)
            return &g->planar[i];
    return NULL;
}

static struct planar *planar_of_bm(qrx_mos_t *m, uint32_t gbm)
{
    gui_t *g = gui(m);
    unsigned i;
    for (i = 0; g && gbm && i < 4; i++)
        if (g->planar[i].scr && (g->planar[i].gbm == gbm || g->planar[i].shown == gbm))
            return &g->planar[i];
    return NULL;
}

/* planes for a guest BitMap (40 bytes at gbm) of the planar screen's size; 0 if out of memory */
static int planar_planes(qrx_mos_t *m, const struct planar *p, uint32_t gbm)
{
    uint32_t sz = (uint32_t)p->bpr * p->rows, pl = qrx_mos_alloc(m, sz * p->depth, MEMF_CLEAR), i;
    if (!pl)
        return 0;
    WR16(gbm, p->bpr);
    WR16(gbm + 2, p->rows);
    WR8(gbm + 4, 0x0A);                       /* BMF_DISPLAYABLE | BMF_STANDARD */
    WR8(gbm + 5, p->depth);
    for (i = 0; i < 8; i++)
        WR32(gbm + 8 + i * 4, i < p->depth ? pl + i * sz : 0);
    return 1;
}

static void planar_open(qrx_mos_t *m, uint32_t gscr, struct Screen *s, unsigned depth)
{
    gui_t *g = gui(m);
    struct planar *p = NULL;
    unsigned i;
    if (!g || !m->cpu68 || !depth || depth > 8 || qrx_mos_env_on("QRX_OS3_NOPLANAR"))
        return;
    for (i = 0; i < 4 && !p; i++)
        if (!g->planar[i].scr)
            p = &g->planar[i];
    if (!p)
        return;
    memset(p, 0, sizeof(*p));
    /* the size the program asked for (a 320x200 game gets the display's mode, scaled up) */
    p->w = (uint16_t)(g->req_w && g->req_w < (uint32_t)s->Width ? g->req_w : (uint32_t)s->Width);
    p->h = (uint16_t)(g->req_h && g->req_h < (uint32_t)s->Height ? g->req_h : (uint32_t)s->Height);
    WR16(gscr + 12, p->w);                     /* Screen.Width/Height as asked */
    WR16(gscr + 14, p->h);
    p->bpr = (uint16_t)(((p->w + 15u) >> 4) * 2u);
    p->rows = p->h;
    p->depth = (uint8_t)depth;
    p->snap = (uint8_t *)calloc((size_t)p->bpr * p->rows, depth);
    if (!p->snap)
        return;
    p->gbm = gscr + 184;
    if (!planar_planes(m, p, p->gbm)) {
        free(p->snap);
        p->snap = NULL;
        return;
    }
    p->shown = p->gbm;
    p->scr = gscr;
    if (m->trace)
        qrx_mos_log(m, "planar screen %ux%u, %u planes at 0x%08x", p->w, p->h, depth, RD32(p->gbm + 8));
}

/* the guest BitMap shown on the planar screen whose host BitMap bm is, 0 if none */
static uint32_t planar_bm_of_host(qrx_mos_t *m, struct BitMap *bm)
{
    gui_t *g = gui(m);
    unsigned i;
    for (i = 0; g && bm && i < 4; i++)
        if (g->planar[i].scr) {
            gobj_t *o = find_guest(m, K_SCR, g->planar[i].scr);
            if (o && o->host && ((struct Screen *)o->host)->RastPort.BitMap == bm)
                return g->planar[i].shown;
        }
    return 0;
}

static void planar_close(qrx_mos_t *m, uint32_t gscr)
{
    struct planar *p = planar_of(m, gscr);
    if (p) {
        free(p->rp);
        free(p->snap);
        memset(p, 0, sizeof(*p));
    }
}

/* the first and the last row (of bpr bytes) in which two planes differ; 0 when none: compared 8
 * bytes at a time (a byte loop over the eight planes of an 800x600 screen took a quarter of
 * FireFront's time, it draws point by point and the picture is compared every frame) */
static int rows_differ(const uint8_t *x, const uint8_t *y, uint32_t bpr, uint32_t rows, uint32_t *r0, uint32_t *r1)
{
    /* (8 bytes at a time only at addresses that are multiples of 8 in both: the 68100EC64's 64-bit
     * loads want that; the planes of AllocRaster need not be) */
    size_t n = (size_t)bpr * rows, i = 0, j = n, first, last;
    int wide = (((uintptr_t)x ^ (uintptr_t)y) & 7u) == 0;
    while (i < n && x[i] == y[i] && (!wide || ((uintptr_t)(x + i) & 7u)))
        i++;
    if (wide)
        while (i + 8 <= n && *(const uint64_t *)(x + i) == *(const uint64_t *)(y + i))
            i += 8;
    while (i < n && x[i] == y[i])
        i++;
    if (i >= n)
        return 0;
    first = i;
    while (j > first && x[j - 1] == y[j - 1] && (!wide || ((uintptr_t)(x + j) & 7u)))
        j--;
    if (wide)
        while (j >= first + 8 && *(const uint64_t *)(x + j - 8) == *(const uint64_t *)(y + j - 8))
            j -= 8;
    while (j > first && x[j - 1] == y[j - 1])
        j--;
    last = j - 1;
    *r0 = (uint32_t)(first / bpr);
    *r1 = (uint32_t)(last / bpr);
    return 1;
}

static void planar_show(qrx_mos_t *m, struct planar *p, int force)
{
    gobj_t *o = find_guest(m, K_SCR, p->scr);
    struct Screen *s = o ? (struct Screen *)o->host : NULL;
    uint32_t sz = (uint32_t)p->bpr * p->rows, i, a, y0 = p->rows, y1 = 0, r0, r1;
    /* the picture as converted last: which screen, its palette (rows only redone where the
     * planes changed, all of them when the palette or the screen did) */
    static const struct planar *last_p;
    static uint32_t last_argb[256], last_w, last_h;
    if (!s || !p->rows || !p->bpr)
        return;
    for (i = 0; i < p->depth; i++) {
        a = RD32(p->shown + 8 + i * 4);
        if (!a || !qrx_mos_valid(m, a, sz))
            return;
    }
    for (i = 0; i < p->depth; i++) {
        a = RD32(p->shown + 8 + i * 4);
        if (force) {
            r0 = 0;
            r1 = p->rows - 1u;
        } else if (!rows_differ(p->snap + (size_t)i * sz, G(a), p->bpr, p->rows, &r0, &r1))
            continue;
        memcpy(p->snap + (size_t)i * sz + (size_t)r0 * p->bpr, G(a) + (size_t)r0 * p->bpr,
               (size_t)(r1 - r0 + 1u) * p->bpr);
        if (r0 < y0)
            y0 = r0;
        if (r1 > y1)
            y1 = r1;
    }
    {   /* planes to ARGB through the screen's palette, then scaled onto it */
        static uint8_t *buf;
        static size_t bufsz;
        static uint64_t spread[256];          /* a byte's 8 bits, one per byte, leftmost first */
        ULONG pal[256 * 3];
        uint32_t argb[256], x, y, n = 1u << p->depth, bytes = (p->w + 7u) / 8u;
        const uint8_t *pl[8];
        if (!spread[255]) {
            uint32_t b, k;
            for (b = 0; b < 256; b++)
                for (k = 0; k < 8; k++)
                    spread[b] |= (uint64_t)((b >> (7 - k)) & 1u) << (8 * k);
        }
        if (bufsz < (size_t)p->w * p->h * 4) {
            free(buf);
            bufsz = (size_t)p->w * p->h * 4;
            buf = (uint8_t *)malloc(bufsz);
            if (!buf) { bufsz = 0; return; }
            last_p = NULL;
        }
        GetRGB32(s->ViewPort.ColorMap, 0, n, pal);
        for (i = 0; i < n; i++)
            argb[i] = 0xFF000000u | (pal[i * 3] >> 24) << 16 | (pal[i * 3 + 1] >> 24) << 8 | pal[i * 3 + 2] >> 24;
        if (last_p != p || last_w != p->w || last_h != p->h || memcmp(last_argb, argb, n * 4u)) {
            y0 = 0;                           /* another picture or other colours: all of it */
            y1 = p->rows - 1u;
            last_p = p;
            last_w = p->w;
            last_h = p->h;
            memcpy(last_argb, argb, n * 4u);
        }
        if (y0 > y1)
            return;                           /* nothing changed */
        if (y1 >= p->h)
            y1 = p->h - 1u;
        for (i = 0; i < p->depth; i++)
            pl[i] = p->snap + (size_t)i * sz;
        if (qrx_mos_env_on("QRX_PLANARDEBUG")) {
            static uint32_t said;
            uint32_t nz = 0, k;
            for (k = 0; k < sz * p->depth; k++)
                nz += p->snap[k] != 0;
            if (said++ < 12)
                qrx_mos_log(m, "planar: %ux%ux%u shown %08x, %u bytes set, colours %08x %08x %08x %08x",
                            p->w, p->h, p->depth, p->shown, nz, argb[1], argb[2], argb[7], argb[15]);
        }
        for (y = y0; y <= y1; y++) {
            uint8_t *d = buf + (size_t)y * p->w * 4;
            uint32_t row = y * p->bpr, bx;
            for (bx = 0, x = 0; bx < bytes; bx++) {
                uint64_t idx = 0;
                uint32_t k;
                for (i = 0; i < p->depth; i++)
                    idx |= spread[pl[i][row + bx]] << i;
                for (k = 0; k < 8 && x < p->w; k++, x++, d += 4) {
                    uint32_t v = argb[(idx >> (8 * k)) & 0xFFu & (n - 1u)];
                    d[0] = 0xFF; d[1] = (uint8_t)(v >> 16); d[2] = (uint8_t)(v >> 8); d[3] = (uint8_t)v;
                }
            }
        }
        scale_present(s, buf, p->w, p->h);
    }
}

void qrx_mos_gui_planar(qrx_mos_t *m)
{
    gui_t *g = (gui_t *)m->gui;
    unsigned i;
    for (i = 0; g && i < 4; i++)
        if (g->planar[i].scr)
            planar_show(m, &g->planar[i], 0);
}

/* AllocScreenBuffer(A0 screen, A1 bitmap, D0 flags): a struct ScreenBuffer (sb_BitMap, then
 * sb_DBufInfo) for a planar screen; SB_SCREEN_BITMAP (1) the screen's own, else A1 or a BitMap
 * of planes of its own (SB_COPY_BITMAP 2: the screen's picture copied) */
static uint32_t planar_allocsb(qrx_mos_t *m)
{
    struct planar *p = planar_of(m, QRX_A(0));
    uint32_t flags = QRX_D(0), sb, bm;
    if (!p)
        return 0;
    sb = qrx_mos_alloc(m, 8 + 88 + 40, MEMF_CLEAR);
    if (!sb)
        return 0;
    if (flags & 1u)
        bm = p->gbm;
    else if (QRX_A(1))
        bm = QRX_A(1);
    else {
        bm = sb + 96;
        if (!planar_planes(m, p, bm))
            return 0;
        if (flags & 2u) {
            uint32_t i, sz = (uint32_t)p->bpr * p->rows;
            for (i = 0; i < p->depth; i++)
                memcpy(G(RD32(bm + 8 + i * 4)), G(RD32(p->gbm + 8 + i * 4)), sz);
        }
    }
    WR32(sb, bm);
    WR32(sb + 4, sb + 8);                      /* its DBufInfo */
    return sb;
}

/* ChangeScreenBuffer(A0 screen, A1 screenbuffer): that BitMap shown from now on; the DBufInfo's
 * SafeMessage (8) and DispMessage (40) go to their reply ports at once (no beam to wait for) */
static uint32_t planar_changesb(qrx_mos_t *m)
{
    struct planar *p = planar_of(m, QRX_A(0));
    uint32_t sb = QRX_A(1), dbi, k;
    if (!p || !sb || !qrx_mos_valid(m, sb, 8))
        return 0;
    p->shown = RD32(sb);
    planar_show(m, p, 1);
    dbi = RD32(sb + 4);
    if (dbi && qrx_mos_valid(m, dbi, 60))
        for (k = 8; k <= 40; k += 32)
            if (RD32(dbi + k + 14))
                qrx_mos_put_msg(m, RD32(dbi + k + 14), dbi + k);
    return 1;
}


/* The Apollo SAGA chunky display (QRXOS3, Vampire programs): a program that writes a frame
 * buffer's address to SAGA's $DFF1EC sees it on its own screen. The pixels go to the screen the
 * program opened last, in the resolution and format of SAGA's GFXMODE ($DFF1F4: resolution in the high
 * byte; format 1 CLUT8, 2 R5G6B5, 3 R5G5B5, 4 R8G8B8,
 * 5 A8R8G8B8 in the low byte) and with its modulo ($DFF1E6); a program that left GFXMODE 0 gets the
 * size and depth it asked for its screen. Scaled to fill the screen, as a Vampire's monitor shows it. */
/* SAGA's GFXMODE resolutions ($DFF1F4 bits 15-8) */
static const struct { uint16_t w, h; } saga_res[] = {
    { 0, 0 }, { 320, 200 }, { 320, 240 }, { 320, 256 }, { 640, 400 }, { 640, 480 },
    { 640, 512 }, { 960, 540 }, { 480, 270 }, { 304, 224 }, { 1280, 720 }, { 640, 360 },
    { 800, 600 }, { 1024, 768 }, { 720, 576 }, { 848, 480 }, { 640, 200 },
    { 1920, 1080 }, { 1280, 1024 }, { 1280, 800 }, { 1440, 900 }, { 720, 405 },
};
/* the screen the chips' picture goes to: the one the program opened last, else one of the
 * Workbench's mode opened for it */
static struct Screen *chip_screen(gui_t *g)
{
    struct Screen *scr = NULL;
    uint32_t i;
    for (i = g->top; i-- > 0;)
        if (g->obj[i].kind == K_SCR && (g->obj[i].flags & OF_OWN)) {
            scr = (struct Screen *)g->obj[i].host;
            break;
        }
    if (!scr) {
        /* no screen of its own (it took the display over, as maggie.library's samples do): a
         * Vampire shows SAGA's picture all the same, so a screen of the Workbench's mode does */
        if (!saga_screen) {
            struct Screen *wb = LockPubScreen(NULL);
            if (wb) {
                ULONG id = GetVPModeID(&wb->ViewPort);
                saga_screen = OpenScreenTags(NULL, SA_DisplayID, id, SA_Width, (ULONG)wb->Width,
                                             SA_Height, (ULONG)wb->Height,
                                             SA_Depth, GetBitMapAttr(wb->RastPort.BitMap, BMA_DEPTH),
                                             SA_Quiet, TRUE, SA_ShowTitle, FALSE, SA_Type, CUSTOMSCREEN,
                                             SA_Title, (IPTR)"SAGA", TAG_DONE);
                UnlockPubScreen(NULL, wb);
            }
        }
        scr = saga_screen;
    }
    return scr;
}

/* QRXOS3: the Amiga's own display (copper and bitplanes, qrx_os3_ocs.c) as an ARGB picture */
/* A 24-bit bitmap of the display with these ARGB pixels (guest memory, A R G B bytes) as a guest
 * struct BitMap that graphics knows: QRXOS3's datatypes pictures (PDTA_DestBitMap), which programs
 * blit with BltBitMapRastPort and read with ReadPixel (Solitude's card sets). 0 if none. */
uint32_t qrx_mos_gui_bitmap_argb(qrx_mos_t *m, uint32_t argb, uint32_t w, uint32_t h)
{
    struct BitMap *bm, *friend_bm = NULL;
    struct Screen *wb;
    struct RastPort rp;
    uint32_t g;
    gobj_t *o;
    if (!libs_ok(m) || !w || !h || !qrx_mos_valid(m, argb, w * h * 4u))
        return 0;
    if ((wb = LockPubScreen(NULL)) != NULL) {
        friend_bm = wb->RastPort.BitMap;
        UnlockPubScreen(NULL, wb);
    }
    bm = AllocBitMap(w, h, 24, BMF_CLEAR | BMF_MINPLANES, friend_bm);
    if (!bm)
        return 0;
    InitRastPort(&rp);
    rp.BitMap = bm;
    WritePixelArray(G(argb), 0, 0, (UWORD)(w * 4u), &rp, 0, 0, (UWORD)w, (UWORD)h, RECTFMT_ARGB);
    g = qrx_mos_alloc(m, 40, MEMF_CLEAR);
    if (!g || !(o = add_obj(m, K_BM, g, bm))) {
        FreeBitMap(bm);
        return 0;
    }
    o->flags |= OF_OWN;
    sync_bm(m, g, bm);
    return g;
}

void qrx_mos_gui_argb(qrx_mos_t *m, const uint8_t *buf, uint32_t w, uint32_t h)
{
    gui_t *g = (gui_t *)m->gui;
    struct Screen *scr;
    if (!g || !buf || !w || !h)
        return;
    scr = chip_screen(g);
    if (scr)
        scale_present(scr, buf, w, h);
    if (chip_win && chip_win->WScreen != scr) {
        CloseWindow(chip_win);
        chip_win = NULL;
    }
    if (scr && !chip_win) {
        /* no window of the program's own on it: one behind the picture takes the keys, buttons
         * and the mouse's movement */
        uint32_t i;
        for (i = 0; i < g->top; i++)
            if (g->obj[i].kind == K_WIN && g->obj[i].host && ((struct Window *)g->obj[i].host)->WScreen == scr)
                return;
        chip_win = OpenWindowTags(NULL, WA_CustomScreen, (IPTR)scr, WA_Left, 0, WA_Top, 0,
                                  WA_Width, (ULONG)scr->Width, WA_Height, (ULONG)scr->Height,
                                  WA_Backdrop, TRUE, WA_Borderless, TRUE, WA_Activate, TRUE,
                                  WA_RMBTrap, TRUE, WA_NoCareRefresh, TRUE, WA_SimpleRefresh, TRUE,
                                  WA_ReportMouse, TRUE,
                                  WA_IDCMP, IDCMP_RAWKEY | IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_DELTAMOVE,
                                  TAG_DONE);
        if (gui_debug > 0)
            qrx_mos_log(m, "gui: chips' input window %p on screen %p (%dx%d)", (void *)chip_win, (void *)scr,
                        scr->Width, scr->Height);
    }
}

int qrx_mos_gui_chip_key(qrx_mos_t *m, unsigned *buttons, int take)
{
    int key = -1;
    if (chip_win) {
        struct IntuiMessage *im;
        while ((im = (struct IntuiMessage *)GetMsg(chip_win->UserPort)) != NULL) {
            if (im->Class == IDCMP_RAWKEY && im->Code < 0xE0)
                chip_key_push(m, im->Code);
            else if (im->Class == IDCMP_MOUSEMOVE) {
                chip_dx += im->MouseX;
                chip_dy += im->MouseY;
                if (gui_debug > 0)
                    qrx_mos_log(m, "gui: chips' mouse %+d %+d", im->MouseX, im->MouseY);
            } else if (im->Class == IDCMP_MOUSEBUTTONS)
                chip_button(im->Code);
            ReplyMsg((struct Message *)im);
        }
    }
    if (take && chip_kh != chip_kt) {
        key = chip_keyq[chip_kh];
        chip_kh = (chip_kh + 1u) & 63u;
    }
    *buttons = chip_buttons;
    return key;
}

void qrx_mos_gui_chip_mouse(int *dx, int *dy)
{
    *dx = chip_dx;
    *dy = chip_dy;
    chip_dx = chip_dy = 0;
}

void qrx_mos_gui_saga(qrx_mos_t *m, uint32_t fb, unsigned gfxmode, int32_t modulo)
{
    gui_t *g = (gui_t *)m->gui;
    struct Screen *scr = NULL;
    static uint8_t *buf;
    static size_t bufsz;
    uint32_t i, w, h, bpp, x, y, res = (gfxmode >> 8) & 0xFFu;
    unsigned mode = gfxmode & 0xFFu;
    if (!g || !fb || !CyberGfxBase)
        return;
    scr = chip_screen(g);
    if (!scr)
        return;
    w = (uint32_t)scr->Width;
    h = (uint32_t)scr->Height;
    if (res && res < sizeof(saga_res) / sizeof(saga_res[0])) {
        /* the program set SAGA's resolution: that many pixels, doubled on the screen if SAGA does */
        w = saga_res[res].w;
        h = saga_res[res].h;
    } else {
        if (g->req_w && g->req_w < w) w = g->req_w;
        if (g->req_h && g->req_h < h) h = g->req_h;
    }
    if (mode > 5)
        mode = 0;
    if (!mode && g->queried) {
        /* the program asked cybergraphics what the mode is (SDL does) and draws in the depth it was
         * told: AROS says 24 for its 32-bit modes, so such programs write packed R8G8B8 */
        ULONG d = GetCyberIDAttr(CYBRIDATTR_DEPTH, GetVPModeID(&scr->ViewPort));
        mode = d == 8 ? 1 : d == 15 ? 3 : d == 16 ? 2 : d == 24 ? 4 : d == 32 ? 5 : 0;
    }
    if (!mode) {
        ULONG d = g->req_d ? g->req_d : GetBitMapAttr(scr->RastPort.BitMap, BMA_DEPTH);
        mode = d <= 8 ? 1 : d == 15 ? 3 : d == 16 ? 2 : d == 24 ? 4 : 5;
    }
    bpp = mode == 1 ? 1 : mode <= 3 ? 2 : mode == 4 ? 3 : 4;
    if (m->trace || qrx_mos_env_on("QRX_SAGADEBUG")) {
        static uint32_t said;
        if (said++ < 3)
            qrx_mos_log(m, "SAGA: fb %08x gfxmode %04x modulo %d, %ux%u mode %u bpp %u, asked %ux%ux%u, screen %dx%d pixfmt %lu", fb, gfxmode,
                        (int)modulo, w, h, mode, bpp, g->req_w, g->req_h, g->req_d, scr->Width, scr->Height, (unsigned long)GetCyberMapAttr(scr->RastPort.BitMap, CYBRMATTR_PIXFMT));
    }
    if (!w || !h || fb >= m->mem_size || (int64_t)h * ((int64_t)w * bpp + modulo) > (int64_t)(m->mem_size - fb) ||
        (int64_t)w * bpp + modulo < 0)
        return;
    {   /* an empty buffer is not shown: programs that point SAGA at a buffer once and then draw
         * through the system (SDL on a mode it may lock) keep their screen */
        const uint8_t *p = m->mem + fb, *e = p + (size_t)h * (size_t)((int64_t)w * bpp + modulo);
        while (p < e && !*p)
            p++;
        if (p == e)
            return;
    }
    if (bufsz < (size_t)w * h * 4) {
        free(buf);
        bufsz = (size_t)w * h * 4;
        buf = (uint8_t *)malloc(bufsz);
        if (!buf) { bufsz = 0; return; }
    }
    {
        const uint8_t *src = m->mem + fb;
        uint8_t *d = buf;
        ULONG pal[256 * 3];
        if (mode == 1)
            GetRGB32(scr->ViewPort.ColorMap, 0, 256, pal);
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++, d += 4) {
                unsigned r, gg, b;
                if (mode == 1) {
                    unsigned c = *src++;
                    r = pal[c * 3] >> 24; gg = pal[c * 3 + 1] >> 24; b = pal[c * 3 + 2] >> 24;
                } else if (mode <= 3) {
                    unsigned v = (unsigned)src[0] << 8 | src[1];
                    src += 2;
                    if (mode == 2) { r = (v >> 11) & 31; gg = (v >> 5) & 63; b = v & 31; gg = gg << 2 | gg >> 4; }
                    else { r = (v >> 10) & 31; gg = (v >> 5) & 31; b = v & 31; gg = gg << 3 | gg >> 2; }
                    r = r << 3 | r >> 2; b = b << 3 | b >> 2;
                } else if (mode == 4) {
                    r = src[0]; gg = src[1]; b = src[2];
                    src += 3;
                } else {
                    r = src[1]; gg = src[2]; b = src[3];
                    src += 4;
                }
                d[0] = 0xFF; d[1] = (uint8_t)r; d[2] = (uint8_t)gg; d[3] = (uint8_t)b;
                if (x + 1 == w)
                    src += modulo;
            }
    }
    scale_present(scr, buf, w, h);
    {   /* a Vampire shows SAGA's picture whatever screen is in front: bring the program's forward once */
        static struct Screen *fronted;
        if (fronted != scr) {
            fronted = scr;
            ScreenToFront(scr);
        }
    }
}

uint32_t qrx_mos_gui_screen(qrx_mos_t *m, void *s)
{
    return libs_ok(m) ? screen_mirror(m, (struct Screen *)s) : 0;
}

uint32_t qrx_mos_gui_rastport(qrx_mos_t *m, void *hrp)
{
    struct RastPort *rp = (struct RastPort *)hrp;
    gobj_t *o;
    uint32_t g;
    if (!rp || !libs_ok(m))
        return 0;
    if ((o = find_host(m, K_RP, rp)) != NULL) {
        sync_rp(m, o->guest, rp);
        return o->guest;
    }
    g = qrx_mos_alloc(m, 100, MEMF_CLEAR);
    if (!g || !(o = add_obj(m, K_RP, g, rp)))
        return 0;
    o->flags |= OF_FOREIGN;
    sync_rp(m, g, rp);
    return g;
}

void qrx_mos_gui_window_port(qrx_mos_t *m, uint32_t guest_window, uint32_t port)
{
    gobj_t *o = m->gui ? find_guest(m, K_WIN, guest_window) : NULL;
    if (!o || !port)
        return;
    o->b = port;
    WR32(guest_window + 86, port);          /* Window->UserPort */
}

uint32_t qrx_mos_gui_window(qrx_mos_t *m, void *hw)
{
    struct Window *w = (struct Window *)hw;
    gobj_t *o;
    uint32_t gw;
    if (!w || !libs_ok(m))
        return 0;
    if ((o = find_host(m, K_WIN, w)) != NULL) {
        sync_window(m, o->guest, w);
        return o->guest;
    }
    gw = qrx_mos_alloc(m, 136 + 64, MEMF_CLEAR);
    if (!gw || !(o = add_obj(m, K_WIN, gw, w)))
        return 0;
    o->flags |= OF_FOREIGN;
    sync_window(m, gw, w);
    WR32(gw + 46, screen_mirror(m, w->WScreen));
    WR32(gw + 50, qrx_mos_gui_rastport(m, w->RPort));
    WR32(gw + 128, font_mirror(m, w->IFont));
    o->a = RD32(gw + 50);
    o->c = RD32(gw + 46);
    return gw;
}

uint32_t qrx_mos_gui_drawinfo(qrx_mos_t *m, void *hd)
{
    struct DrawInfo *d = (struct DrawInfo *)hd;
    gobj_t *o;
    uint32_t g, pens, i, n;
    if (!d || !libs_ok(m))
        return 0;
    if ((o = find_host(m, K_DRI, d)) != NULL)
        return o->guest;
    n = d->dri_NumPens;
    g = qrx_mos_alloc(m, 64 + (n + 1) * 2, MEMF_CLEAR);
    if (!g || !(o = add_obj(m, K_DRI, g, d)))
        return 0;
    o->flags |= OF_FOREIGN;
    pens = g + 64;
    for (i = 0; i < n; i++)
        WR16(pens + i * 2, d->dri_Pens[i]);
    WR16(pens + n * 2, 0xFFFF);
    WR16(g + 0, d->dri_Version);
    WR16(g + 2, n);
    WR32(g + 4, pens);
    WR32(g + 8, font_mirror(m, d->dri_Font));
    WR16(g + 12, d->dri_Depth);
    return g;
}

/* the AROS RastPort of a guest one (ttengine.library draws into it) */
void *qrx_mos_gui_host_rp(qrx_mos_t *m, uint32_t grp)
{
    return libs_ok(m) ? host_rp(m, grp) : NULL;
}

/* a mirror whose host object went away (a Zune window closed) */
void *qrx_mos_gui_host_of(qrx_mos_t *m, uint32_t guest, int kind)
{
    static const int kinds[] = { K_WIN, K_SCR, K_FONT };
    gobj_t *o;
    if (kind == 3)                      /* a bitmap (TinyGL's GLAInitializeContextBitMap) */
        return libs_ok(m) && guest ? (void *)host_bm(m, guest) : NULL;
    if (kind < 0 || kind > 2 || !libs_ok(m))
        return NULL;
    o = find_guest(m, kinds[kind], guest);
    return o ? o->host : NULL;
}

void qrx_mos_gui_forget(qrx_mos_t *m, void *host)
{
    gui_t *g = (gui_t *)m->gui;
    uint32_t i;
    for (i = 0; g && i < MAX_OBJ; i++) {
        gobj_t *o = &g->obj[i];
        if (o->kind && o->host == host && (o->flags & OF_FOREIGN)) {
            qrx_mos_dealloc(m, o->guest);
            drop_obj(o);
        }
    }
}

/* ------------------------------------------------------ own screens */

/* SA_* tags whose data is a pointer into guest memory the host may read in
 * place (strings, UWORD/ULONG arrays: both sides are big endian) */
static int sa_pointer(uint32_t t)
{
    switch (t) {
    case SA_Title: case SA_PubName: case SA_Pens: case SA_Colors32: case SA_DClip:
        return 1;
    }
    return 0;
}

/* Bitmaps of screens a program opened at 15 or 16 bits (SDL games for the Vampire: 320x240x16).
 * The native screen is deeper; LockBitMap gives such a program RGB565 pixels all the same and
 * the rows it changed are converted when they reach the screen (rgb16_write),
 * so its SDL draws straight into the "display" instead of converting every pixel in 68k code. */
#define NBM16 16
static struct BitMap *bm16[NBM16];
static struct Screen *bm16_scr;   /* the open 16-bit screen and its mode */
static uint32_t bm16_mode;

static int bm16_is(struct BitMap *bm)
{
    unsigned i;
    for (i = 0; bm && i < NBM16; i++)
        if (bm16[i] == bm)
            return 1;
    return 0;
}

static void bm16_set(struct BitMap *bm, int on)
{
    unsigned i;
    for (i = 0; i < NBM16; i++)
        if (bm16[i] == bm)
            bm16[i] = NULL;
    for (i = 0; on && bm && i < NBM16; i++)
        if (!bm16[i]) {
            bm16[i] = bm;
            break;
        }
}

/* RGB565 (big-endian, as the 68k writes it) to and from ARGB32 for n pixels */
static void rgb16_to_argb(const uint8_t *s, uint32_t *d, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++) {
        uint32_t v = (uint32_t)s[2 * i] << 8 | s[2 * i + 1];
        uint32_t r = v >> 11, g = (v >> 5) & 63, b = v & 31;
        uint8_t *o = (uint8_t *)&d[i]; /* RECTFMT_ARGB: the bytes A, R, G, B in memory */
        o[0] = 0xFF; o[1] = (uint8_t)(r << 3 | r >> 2); o[2] = (uint8_t)(g << 2 | g >> 4); o[3] = (uint8_t)(b << 3 | b >> 2);
    }
}

static void argb_to_rgb16(const uint32_t *s, uint8_t *d, uint32_t n)
{
    uint32_t i;
    for (i = 0; i < n; i++) {
        const uint8_t *p = (const uint8_t *)&s[i];
        uint32_t v = (uint32_t)(p[1] & 0xF8) << 8 | (uint32_t)(p[2] & 0xFC) << 3 | p[3] >> 3;
        d[2 * i] = (uint8_t)(v >> 8);
        d[2 * i + 1] = (uint8_t)v;
    }
}

/* a 16-bit rectangle through ARGB32 (the native cybergraphics then converts on its own) */
static void rgb16_write(const uint8_t *src, uint32_t srcmod, struct RastPort *rp, uint32_t x, uint32_t y,
                        uint32_t w, uint32_t h)
{
    uint32_t *t = (uint32_t *)malloc((size_t)w * 4 * (h ? h : 1)), r;
    if (!t)
        return;
    for (r = 0; r < h; r++)
        rgb16_to_argb(src + r * srcmod, t + r * w, w);
    WritePixelArray(t, 0, 0, w * 4, rp, (UWORD)x, (UWORD)y, (UWORD)w, (UWORD)h, RECTFMT_ARGB);
    free(t);
}

static void rgb16_read(uint8_t *dst, uint32_t dstmod, struct RastPort *rp, uint32_t x, uint32_t y,
                       uint32_t w, uint32_t h)
{
    uint32_t *t = (uint32_t *)malloc((size_t)w * 4 * (h ? h : 1)), r;
    if (!t)
        return;
    ReadPixelArray(t, 0, 0, w * 4, rp, (UWORD)x, (UWORD)y, (UWORD)w, (UWORD)h, RECTFMT_ARGB);
    for (r = 0; r < h; r++)
        argb_to_rgb16(t + r * w, dst + r * dstmod, w);
    free(t);
}

static uint32_t open_screen(qrx_mos_t *m, uint32_t ns, uint32_t tags)
{
    struct TagItem ht[64];
    struct TextAttr *ta = NULL;
    struct ColorSpec *cs = NULL;
    unsigned n = 0;
    uint32_t list = tags, guard = 0, errstore = 0, g;
    int chunky = 0;
    ULONG err = 0;
    struct Screen *s;
    gobj_t *o;

    if (!libs_ok(m))
        return 0;
    if (ns) { /* struct NewScreen */
        uint32_t font = RD32(ns + 16), title = RD32(ns + 20);
        ht[n].ti_Tag = SA_Left; ht[n++].ti_Data = (IPTR)(SIPTR)(int16_t)RD16(ns + 0);
        ht[n].ti_Tag = SA_Top; ht[n++].ti_Data = (IPTR)(SIPTR)(int16_t)RD16(ns + 2);
        ht[n].ti_Tag = SA_Width; ht[n++].ti_Data = (IPTR)(SIPTR)(int16_t)RD16(ns + 4);
        ht[n].ti_Tag = SA_Height; ht[n++].ti_Data = (IPTR)(SIPTR)(int16_t)RD16(ns + 6);
        ht[n].ti_Tag = SA_Depth; ht[n++].ti_Data = RD16(ns + 8);
        ht[n].ti_Tag = SA_DetailPen; ht[n++].ti_Data = qrx_mos_rd8(m, ns + 10);
        ht[n].ti_Tag = SA_BlockPen; ht[n++].ti_Data = qrx_mos_rd8(m, ns + 11);
        ht[n].ti_Tag = SA_Type; ht[n++].ti_Data = RD16(ns + 14) & 0x0F;
        if (title) {
            ht[n].ti_Tag = SA_Title;
            ht[n++].ti_Data = (IPTR)G(title);
        }
        if (font) {
            ta = (struct TextAttr *)calloc(1, sizeof(*ta));
            if (ta) {
                ta->ta_Name = (STRPTR)G(RD32(font));
                ta->ta_YSize = RD16(font + 4);
                ta->ta_Style = qrx_mos_rd8(m, font + 6);
                ta->ta_Flags = qrx_mos_rd8(m, font + 7);
                ht[n].ti_Tag = SA_Font;
                ht[n++].ti_Data = (IPTR)ta;
            }
        }
        if ((RD16(ns + 14) & NS_EXTENDED) && !tags)
            list = RD32(ns + 32);   /* ExtNewScreen.Extension */
    }
    while (list && guard++ < 256 && n + 2 < sizeof(ht) / sizeof(ht[0])) {
        uint32_t t = RD32(list), d = RD32(list + 4);
        if (t == 0)
            break;
        if (t == 1) { list += 8; continue; }
        if (t == 2) { list = d; continue; }
        if (t == 3) { list += 8 * (d + 1); continue; }
        list += 8;
        switch (t) {
        case SA_ErrorCode:
            errstore = d;
            continue;
        case SA_Font:
            if (d && (ta || (ta = (struct TextAttr *)calloc(1, sizeof(*ta))))) {
                ta->ta_Name = (STRPTR)G(RD32(d));
                ta->ta_YSize = RD16(d + 4);
                ta->ta_Style = qrx_mos_rd8(m, d + 6);
                ta->ta_Flags = qrx_mos_rd8(m, d + 7);
                ht[n].ti_Tag = t;
                ht[n++].ti_Data = (IPTR)ta;
            }
            continue;
        case SA_Colors: { /* struct ColorSpec { WORD index; UWORD r, g, b; } */
            uint32_t k = 0;
            while (k < 256 && (int16_t)RD16(d + k * 8) >= 0)
                k++;
            free(cs);
            cs = (struct ColorSpec *)calloc(k + 1, sizeof(*cs));
            if (cs) {
                uint32_t i;
                for (i = 0; i < k; i++) {
                    cs[i].ColorIndex = (WORD)RD16(d + i * 8);
                    cs[i].Red = RD16(d + i * 8 + 2);
                    cs[i].Green = RD16(d + i * 8 + 4);
                    cs[i].Blue = RD16(d + i * 8 + 6);
                }
                cs[k].ColorIndex = -1;
                ht[n].ti_Tag = t;
                ht[n++].ti_Data = (IPTR)cs;
            }
            continue;
        }
        case SA_Parent: case SA_FrontChild: case SA_BackChild:
            if (host_scr(m, d)) {
                ht[n].ti_Tag = t;
                ht[n++].ti_Data = (IPTR)host_scr(m, d);
            }
            continue;
        case SA_BitMap: case SA_PubTask: case SA_BackFill: case SA_VideoControl:
            if (m->trace)
                qrx_mos_log(m, "OpenScreen: tag 0x%08x ignored", t);
            continue;
        }
        ht[n].ti_Tag = t;
        ht[n++].ti_Data = sa_pointer(t) ? (IPTR)G(d) : (IPTR)(SIPTR)(int32_t)d;
    }
    ht[n].ti_Tag = SA_ErrorCode;
    ht[n++].ti_Data = (IPTR)&err;
    ht[n].ti_Tag = TAG_DONE;
    {   /* what the program asked for: SAGA's frame buffer has this size and depth */
        gui_t *gg = gui(m);
        uint32_t k;
        if (gg)
            for (k = 0; k < n; k++) {
                if (ht[k].ti_Tag == SA_Width) gg->req_w = (uint32_t)ht[k].ti_Data;
                else if (ht[k].ti_Tag == SA_Height) gg->req_h = (uint32_t)ht[k].ti_Data;
                else if (ht[k].ti_Tag == SA_Depth) gg->req_d = (uint32_t)ht[k].ti_Data;
            }
        if (m->trace)
            for (k = 0; k < n; k++)
                qrx_mos_log(m, "OpenScreenTagList: tag %08lx = %lx", (unsigned long)ht[k].ti_Tag, (unsigned long)ht[k].ti_Data);
        /* a screen on the mode BestCModeIDTagList gave: the program draws in the size and depth it
         * asked for there (a Vampire has that mode; the native one may be bigger and deeper) */
        if (gg && gg->best_id && gg->best_w && gg->best_h)
            for (k = 0; k < n; k++)
                if (ht[k].ti_Tag == SA_DisplayID && (uint32_t)ht[k].ti_Data == gg->best_id) {
                    gg->req_w = gg->best_w;
                    gg->req_h = gg->best_h;
                    if (gg->best_d)
                        gg->req_d = gg->best_d;
                }
    }
    {   /* a screen on the RTG mode cybergraphics chose: the program draws chunky pixels into
         * it (LockBitMapTagList, WritePixelArray), so no bitplanes of its own (WWIII) */
        gui_t *gg = gui(m);
        uint32_t k;
        chunky = 0;
        for (k = 0; gg && gg->best_cgx && k < n; k++)
            if (ht[k].ti_Tag == SA_DisplayID && (uint32_t)ht[k].ti_Data == gg->best_id)
                chunky = 1;
    }
    s = OpenScreenTagList(NULL, ht);
    if (!s && (err == OSERR_UNKNOWNMODE || err == OSERR_NOMONITOR || err == OSERR_NOCHIPS)) {
        /* a classic mode ID (PAL/NTSC HIRES|LACE...) the native display does not have: the
         * screen in the asked size on the display's own mode instead */
        uint32_t k, j = 0;
        for (k = 0; k < n; k++)
            if (ht[k].ti_Tag != SA_DisplayID && ht[k].ti_Tag != SA_MonitorName)
                ht[j++] = ht[k];
        ht[j].ti_Tag = TAG_DONE;
        n = j;
        qrx_mos_log(m, "OpenScreenTagList: mode not on this display (error %lu): the display's own mode",
                    (unsigned long)err);
        err = 0;
        s = OpenScreenTagList(NULL, ht);
    }
    free(cs);
    if (errstore)
        WR32(errstore, (uint32_t)err);
    if (!s) {
        free(ta);
        qrx_mos_log(m, "OpenScreenTagList failed on the AROS side (error %lu)", (unsigned long)err);
        return 0;
    }
    /* what a closed window uncovers on the screen itself (not on a window) is filled with colour 0,
     * as on the Amiga, not with QRX OS One's accent colour: programs that draw straight into the
     * screen's RastPort (ATcadMax) redraw only their lines over it */
    if (LayersBase)
        InstallLayerInfoHook(&s->LayerInfo, LAYERS_BACKFILL);
    if (qrx_mos_env_on("QRX_MOS_GUIDEBUG")) {
        ULONG k, id = 0, ww = 0, hh = 0;
        for (k = 0; k < n; k++) {
            if (ht[k].ti_Tag == SA_DisplayID) id = (ULONG)ht[k].ti_Data;
            if (ht[k].ti_Tag == SA_Width) ww = (ULONG)ht[k].ti_Data;
            if (ht[k].ti_Tag == SA_Height) hh = (ULONG)ht[k].ti_Data;
        }
        qrx_mos_log(m, "gui: screen asked %lux%lu mode %08lx, opened %dx%d mode %08lx", (unsigned long)ww,
                    (unsigned long)hh, (unsigned long)id, s->Width, s->Height,
                    (unsigned long)GetVPModeID(&s->ViewPort));
    }
    g = screen_mirror(m, s);
    o = find_guest(m, K_SCR, g);
    if (!o) {
        CloseScreen(s);
        free(ta);
        return 0;
    }
    o->flags |= OF_OWN;
    if (ta) {   /* intuition keeps the TextAttr: free it with the screen */
        struct TextAttr *k = (struct TextAttr *)keep_alloc(o, sizeof(*ta));
        if (k)
            *k = *ta;
        free(ta);
    }
    if (m->trace)
        qrx_mos_log(m, "screen %dx%d open: guest 0x%08x", s->Width, s->Height, g);
    if (!chunky)
        planar_open(m, g, s, gui(m)->req_d);
    sync_rp(m, g + 84, &s->RastPort);       /* on a planar screen: its planes */
    bm16_set(s->RastPort.BitMap, (gui(m)->req_d == 15 || gui(m)->req_d == 16) &&
             GetBitMapAttr(s->RastPort.BitMap, BMA_DEPTH) > 16 && !qrx_mos_env_on("QRX_OS3_NO16"));
    if (bm16_is(s->RastPort.BitMap)) {
        bm16_mode = (uint32_t)GetVPModeID(&s->ViewPort);
        bm16_scr = s;
    }
    return g;
}

static uint32_t i_openscreen(qrx_mos_t *m)
{
    return open_screen(m, QRX_A(0), 0);
}

static uint32_t i_openscreentaglist(qrx_mos_t *m)
{
    return open_screen(m, QRX_A(0), QRX_A(1));
}

static void forget_screen(qrx_mos_t *m, gobj_t *o)
{
    struct Screen *s = (struct Screen *)o->host;
    gobj_t *b = find_host(m, K_BM, s->RastPort.BitMap);
    gobj_t *c = find_guest(m, K_CM, o->b);
    if (b)
        drop_obj(b);
    if (c)
        drop_obj(c);
}

static uint32_t i_closescreen(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_SCR, QRX_A(0));
    uint32_t g = QRX_A(0);
    BOOL ok;
    if (!o || !(o->flags & OF_OWN))
        return 0;
    shadows_drop(m, ((struct Screen *)o->host)->RastPort.BitMap);
    {
        struct BitMap *sbm = ((struct Screen *)o->host)->RastPort.BitMap;
        ok = CloseScreen((struct Screen *)o->host);
        if (ok) {
            bm16_set(sbm, 0);
            if (bm16_scr == (struct Screen *)o->host)
                bm16_scr = NULL;
        }
    }
    if (!ok) {
        qrx_mos_log(m, "CloseScreen: windows are still open on the screen");
        return 0;
    }
    planar_close(m, g);
    forget_screen(m, o);
    drop_obj(o);
    qrx_mos_dealloc(m, g);
    return 1;
}

/* Screen buffers. 68k programs draw where their window's RastPort points (Wazp3D, under minigl,
 * locks that bitmap for every frame) rather than into the sb_BitMap a native double buffer would
 * show, so every buffer is the screen's own bitmap: what the program draws is what is shown, and
 * ChangeScreenBuffer only answers the DBufInfo messages (no tearing protection, no lost frames).
 * A program's own bitmap (A1) is kept as its sb_BitMap. */
static uint32_t i_allocscreenbuffer(qrx_mos_t *m)
{
    struct Screen *s = host_scr(m, QRX_A(0));
    uint32_t g, dbi, gbm;
    gobj_t *o;
    if (planar_of(m, QRX_A(0)))
        return planar_allocsb(m);                 /* (QRXOS3: a screen of guest bitplanes) */
    if (!s)
        return 0;
    gbm = QRX_A(1);
    if (!gbm)
        gbm = RD32(QRX_A(0) + 84 + 4);                   /* sc_RastPort.rp_BitMap */
    if (!gbm || !qrx_mos_valid(m, gbm, 8))
        gbm = QRX_A(0) + 184;                            /* sc_BitMap */
    g = qrx_mos_alloc(m, 8, MEMF_CLEAR);
    dbi = qrx_mos_alloc(m, 128, MEMF_CLEAR);
    if (!g || !dbi || !(o = add_obj(m, K_SB, g, s))) {
        if (g) qrx_mos_dealloc(m, g);
        if (dbi) qrx_mos_dealloc(m, dbi);
        return 0;
    }
    o->a = QRX_A(0);
    o->b = dbi;
    WR32(g, gbm);
    WR32(g + 4, dbi);
    return g;
}

static uint32_t i_freescreenbuffer(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_SB, QRX_A(1));
    if (!o)
        return 0;                                 /* (a planar screen's: its planes stay) */
    if (o->b)
        qrx_mos_dealloc(m, o->b);
    drop_obj(o);
    qrx_mos_dealloc(m, QRX_A(1));
    return 0;
}

static uint32_t i_changescreenbuffer(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_SB, QRX_A(1));
    uint32_t dbi, k;
    if (planar_of(m, QRX_A(0)))
        return planar_changesb(m);
    if (!host_scr(m, QRX_A(0)) || !o)
        return 0;
    shadows_flush(m);
    dbi = o->b;
    for (k = 8; dbi && k <= 40; k += 32) {
        uint32_t port = RD32(dbi + k + 14);           /* mn_ReplyPort */
        if (port && qrx_mos_valid(m, port, 34))
            qrx_mos_put_msg(m, port, dbi + k);
    }
    return 1;
}

static uint32_t i_screentofront(qrx_mos_t *m)
{
    struct Screen *s = host_scr(m, QRX_A(0));
    if (s)
        ScreenToFront(s);
    return 0;
}

/* ShowTitle(screen A0, showit D0) */
static uint32_t i_showtitle(qrx_mos_t *m)
{
    struct Screen *s = host_scr(m, QRX_A(0));
    if (s)
        ShowTitle(s, (LONG)QRX_D(0));
    return 0;
}

static uint32_t i_screentoback(qrx_mos_t *m)
{
    struct Screen *s = host_scr(m, QRX_A(0));
    if (s)
        ScreenToBack(s);
    return 0;
}

static uint32_t i_pubscreenstatus(qrx_mos_t *m)
{
    struct Screen *s = host_scr(m, QRX_A(0));
    return s ? PubScreenStatus(s, (UWORD)QRX_D(0)) : 0;
}

/* a guest ViewPort: Screen.ViewPort at 44 */
static struct ViewPort *host_vp(qrx_mos_t *m, uint32_t gvp)
{
    struct Screen *s = gvp >= 44 ? host_scr(m, gvp - 44) : NULL;
    return s ? &s->ViewPort : NULL;
}

static struct ColorMap *host_cm(qrx_mos_t *m, uint32_t gcm)
{
    gobj_t *o = find_guest(m, K_CM, gcm);
    return o ? (struct ColorMap *)o->host : NULL;
}

static uint32_t g_setrgb32(qrx_mos_t *m)
{
    struct ViewPort *vp = host_vp(m, QRX_A(0));
    if (vp)
        SetRGB32(vp, QRX_D(0), QRX_D(1), QRX_D(2), QRX_D(3));
    return 0;
}

static uint32_t g_setrgb4(qrx_mos_t *m)
{
    struct ViewPort *vp = host_vp(m, QRX_A(0));
    if (vp)
        SetRGB4(vp, QRX_D(0), QRX_D(1), QRX_D(2), QRX_D(3));
    return 0;
}

static uint32_t g_loadrgb32(qrx_mos_t *m)
{
    struct ViewPort *vp = host_vp(m, QRX_A(0));
    uint32_t t = QRX_A(1), n = 0;
    /* count, first, then 3 * count ULONGs, ... terminated by a count of 0 */
    while (t && qrx_mos_valid(m, t, 4) && (n = RD32(t) >> 16) != 0)
        t += 4 + n * 12;
    if (vp && QRX_A(1) && qrx_mos_valid(m, QRX_A(1), t - QRX_A(1) + 4))
        LoadRGB32(vp, (const ULONG *)G(QRX_A(1)));
    return 0;
}

static uint32_t g_loadrgb4(qrx_mos_t *m)
{
    struct ViewPort *vp = host_vp(m, QRX_A(0));
    if (vp && qrx_mos_valid(m, QRX_A(1), QRX_D(0) * 2))
        LoadRGB4(vp, (UWORD *)G(QRX_A(1)), (WORD)QRX_D(0));
    return 0;
}

static uint32_t g_getrgb32(qrx_mos_t *m)
{
    struct ColorMap *cm = host_cm(m, QRX_A(0));
    if (cm && qrx_mos_valid(m, QRX_A(1), QRX_D(1) * 12))
        GetRGB32(cm, QRX_D(0), QRX_D(1), (ULONG *)G(QRX_A(1)));
    return 0;
}

/* GetRGB4(A0 colormap, D0 entry): 0xRGB, -1 without a colour map (Rubik) */
static uint32_t g_getrgb4(qrx_mos_t *m)
{
    struct ColorMap *cm = host_cm(m, QRX_A(0));
    return cm ? (uint32_t)GetRGB4(cm, (LONG)QRX_D(0)) : 0xFFFFFFFFu;
}

/* BltClear(A1 memory, D0 bytes or rows << 16 | bytes per row with flag 2, D1 flags): zeros (Saddle) */
static uint32_t g_bltclear(qrx_mos_t *m)
{
    uint32_t a = QRX_A(1), n = QRX_D(0);
    if (QRX_D(1) & 2u)
        n = (n >> 16) * (n & 0xFFFFu);
    if (a && n && qrx_mos_valid(m, a, n))
        memset(m->mem + a, 0, n);
    return 0;
}

static uint32_t g_setrgb32cm(qrx_mos_t *m)
{
    struct ColorMap *cm = host_cm(m, QRX_A(0));
    if (cm)
        SetRGB32CM(cm, QRX_D(0), QRX_D(1), QRX_D(2), QRX_D(3));
    return 0;
}

static uint32_t g_obtainpen(qrx_mos_t *m)
{
    struct ColorMap *cm = host_cm(m, QRX_A(0));
    if (!cm)
        return (uint32_t)-1;
    return (uint32_t)ObtainPen(cm, QRX_D(0), QRX_D(1), QRX_D(2), QRX_D(3), QRX_D(4));
}

static uint32_t g_getvpmodeid(qrx_mos_t *m)
{
    struct ViewPort *vp = host_vp(m, QRX_A(0));
    return vp ? GetVPModeID(vp) : (uint32_t)INVALID_ID;
}

/* ------------------------------------------------------- display database
 * NextDisplayInfo, FindDisplayInfo, GetDisplayInfoData and ModeNotAvailable on the native display
 * database; GetDisplayInfoData writes the guest's (68k-packed) DisplayInfo, DimensionInfo,
 * MonitorInfo and NameInfo. The guest's display handle is the mode ID itself (FindDisplayInfo
 * hands it out; GetDisplayInfoData looks the native handle up again). */
#include <graphics/displayinfo.h>
#include <graphics/modeid.h>
static uint32_t g_nextdisplayinfo(qrx_mos_t *m)
{
    if (!libs_ok(m))     /* (GfxBase: these come before any window, Aveterna's first) */
        return INVALID_ID;
    return (uint32_t)NextDisplayInfo((ULONG)QRX_D(0));
}
/* a classic chipset mode ID (monitor 0 DEFAULT .. 0xA DBLPAL, OCS/ECS/AGA keys): AROS's display
 * database has none, but OpenScreenTagList opens such a screen on the display's own mode, so the
 * mode counts as there. Fills the nominal size. */
static int classic_mode(uint32_t id, uint16_t *w, uint16_t *h)
{
    uint32_t mon = id >> 16 & 0xFFFFu, key = id & 0xFFFFu;
    if (id == INVALID_ID || mon > 0x000Au || (mon && !(id & 0x1000u)))
        return 0;
    *w = (key & 0x8020u) == 0x8020u ? 1280 : (key & 0x8000u) ? 640 : 320;
    *h = (mon == 0x0001u || mon == 0x0009u) ? 200 : 256;
    if (key & 0x0004u)
        *h *= 2;
    return 1;
}
static uint32_t g_finddisplayinfo(qrx_mos_t *m)
{
    if (!libs_ok(m))
        return 0;
    uint16_t w, h;
    return FindDisplayInfo((ULONG)QRX_D(0)) || classic_mode(QRX_D(0), &w, &h) ? QRX_D(0) : 0;
}
static uint32_t g_modenotavailable(qrx_mos_t *m)
{
    if (!libs_ok(m))
        return 1;   /* DI_AVAIL_NOCHIPS: nothing to show it on */
    ULONG id = (ULONG)QRX_D(0), r = ModeNotAvailable(id);
    uint16_t cw, ch;
    if (r && classic_mode(id, &cw, &ch))
        return 0;
    if (r && id != INVALID_ID) {
        /* the mode of the default public screen is there, whatever the database says: AROS answers
         * 2 (no monitor) for the QRX desktop's own 0x50001000, and Aveterna took the Workbench for
         * one without a graphics card */
        struct Screen *s = LockPubScreen(NULL);
        if (s) {
            if (GetVPModeID(&s->ViewPort) == id)
                r = 0;
            UnlockPubScreen(NULL, s);
        }
    }
    return (uint32_t)r;
}
/* QueryOverscan(A0 display ID, A1 struct Rectangle, D0 type): the mode's overscan rectangle, a
 * classic mode's nominal size (Xtracker 2 asks for PAL hires before it opens its screen) */
static uint32_t i_queryoverscan(qrx_mos_t *m)
{
    uint32_t id = QRX_A(0), r = QRX_A(1);
    uint16_t w, h;
    struct Rectangle rc;
    if (!r || !qrx_mos_valid(m, r, 8) || !libs_ok(m))
        return 0;
    if (FindDisplayInfo(id) && QueryOverscan(id, &rc, (WORD)QRX_D(0))) {
        WR16(r, (uint16_t)rc.MinX); WR16(r + 2, (uint16_t)rc.MinY);
        WR16(r + 4, (uint16_t)rc.MaxX); WR16(r + 6, (uint16_t)rc.MaxY);
        return 1;
    }
    if (!classic_mode(id, &w, &h))
        return 0;
    WR16(r, 0); WR16(r + 2, 0);
    WR16(r + 4, (uint16_t)(w - 1)); WR16(r + 6, (uint16_t)(h - 1));
    return 1;
}
static void dih(qrx_mos_t *m, uint32_t g, uint32_t tag, uint32_t id, uint32_t len)
{
    WR32(g + 0, tag);                       /* QueryHeader: StructID, DisplayID, SkipID, Length (8-byte units) */
    WR32(g + 4, id);
    WR32(g + 8, TAG_SKIP);
    WR32(g + 12, (len + 7) / 8);
}
static void rect(qrx_mos_t *m, uint32_t g, const struct Rectangle *r)
{
    WR16(g, (uint16_t)r->MinX); WR16(g + 2, (uint16_t)r->MinY); WR16(g + 4, (uint16_t)r->MaxX); WR16(g + 6, (uint16_t)r->MaxY);
}
/* GetDisplayInfoData(A0 handle, A1 buf, D0 size, D1 tagID, D2 displayID) */
/* GetDisplayInfoData for a classic mode AROS does not know: what the chipset would answer */
static uint32_t classic_info(qrx_mos_t *m, uint32_t buf, uint32_t size, uint32_t tag, uint32_t id,
                             uint16_t w, uint16_t h)
{
    uint32_t n, key = id & 0xFFFFu, mon = id >> 16 & 0xFu;
    memset(m->mem + buf, 0, size);
    switch (tag) {
    case DTAG_DISP:
        if (size < 48) return 0;
        dih(m, buf, tag, id, 56);
        WR32(buf + 18, DIPF_IS_WB | DIPF_IS_DRAGGABLE | DIPF_IS_SPRITES | DIPF_IS_AA | DIPF_IS_PANELLED |
                       (key & 0x0004u ? DIPF_IS_LACE : 0) | (key & 0x0800u ? DIPF_IS_HAM : 0) |
                       (key & 0x0080u ? DIPF_IS_EXTRAHALFBRITE : 0) | (mon == 2 || mon == 0xA ? DIPF_IS_PAL : 0));
        WR16(buf + 22, (uint16_t)(1280 / w * 11)); WR16(buf + 24, (uint16_t)(512 / h * 22));
        WR16(buf + 26, w >= 1280 ? 35 : w >= 640 ? 70 : 140);
        WR16(buf + 28, 8); WR16(buf + 30, 4096);
        WR16(buf + 32, 1); WR16(buf + 34, 1);
        WR8(buf + 40, 8); WR8(buf + 41, 8); WR8(buf + 42, 8);
        n = 56;
        break;
    case DTAG_DIMS:
        if (size < 66) return 0;
        dih(m, buf, tag, id, 88);
        WR16(buf + 16, 8);
        WR16(buf + 18, 1); WR16(buf + 20, 1); WR16(buf + 22, 16368); WR16(buf + 24, 16384);
        for (n = 26; n <= 58; n += 8) {   /* Nominal, MaxOScan, VideoOScan, TxtOScan, StdOScan */
            WR16(buf + n, 0); WR16(buf + n + 2, 0);
            WR16(buf + n + 4, (uint16_t)(w - 1)); WR16(buf + n + 6, (uint16_t)(h - 1));
        }
        n = 88;
        break;
    case DTAG_MNTR:
        if (size < 40) return 0;
        dih(m, buf, tag, id, 96);
        WR16(buf + 36, (mon == 1 || mon == 9) ? 262 : 312); WR16(buf + 38, 227);
        n = 96;
        break;
    case DTAG_NAME: {
        char nm[32];
        if (size < 48) return 0;
        dih(m, buf, tag, id, 56);
        snprintf(nm, sizeof nm, "%s:%s%s", (mon == 1 || mon == 9) ? "NTSC" : "PAL",
                 (key & 0x8020u) == 0x8020u ? "SuperHighRes" : (key & 0x8000u) ? "HighRes" : "LowRes",
                 (key & 0x0004u) ? " Laced" : "");
        memcpy(m->mem + buf + 16, nm, strlen(nm) + 1);
        n = 56;
        break;
    }
    default:
        return 0;
    }
    return n < size ? n : size;
}
static uint32_t g_getdisplayinfodata(qrx_mos_t *m)
{
    uint32_t buf = QRX_A(1), size = QRX_D(0), tag = QRX_D(1), id = QRX_A(0) ? QRX_A(0) : QRX_D(2), n;
    DisplayInfoHandle h = libs_ok(m) ? FindDisplayInfo(id) : NULL;
    uint16_t cw, ch;
    if (!buf || !size || !qrx_mos_valid(m, buf, size))
        return 0;
    if (!h && libs_ok(m) && classic_mode(id, &cw, &ch))
        return classic_info(m, buf, size, tag, id, cw, ch);
    if (!h)
        return 0;
    memset(m->mem + buf, 0, size);
    switch (tag) {
    case DTAG_DISP: {
        struct DisplayInfo di;
        if (!GetDisplayInfoData(h, (UBYTE *)&di, sizeof(di), DTAG_DISP, id) || size < 48)
            return 0;
        dih(m, buf, tag, id, 56);
        WR16(buf + 16, di.NotAvailable);
        WR32(buf + 18, di.PropertyFlags);
        WR16(buf + 22, (uint16_t)di.Resolution.x); WR16(buf + 24, (uint16_t)di.Resolution.y);
        WR16(buf + 26, di.PixelSpeed);
        WR16(buf + 28, di.NumStdSprites);
        WR16(buf + 30, di.PaletteRange);
        WR16(buf + 32, (uint16_t)di.SpriteResolution.x); WR16(buf + 34, (uint16_t)di.SpriteResolution.y);
        WR8(buf + 40, di.RedBits); WR8(buf + 41, di.GreenBits); WR8(buf + 42, di.BlueBits);
        n = 56;
        break;
    }
    case DTAG_DIMS: {
        struct DimensionInfo d;
        if (!GetDisplayInfoData(h, (UBYTE *)&d, sizeof(d), DTAG_DIMS, id) || size < 66)
            return 0;
        dih(m, buf, tag, id, 88);
        WR16(buf + 16, d.MaxDepth);
        WR16(buf + 18, d.MinRasterWidth); WR16(buf + 20, d.MinRasterHeight);
        WR16(buf + 22, d.MaxRasterWidth); WR16(buf + 24, d.MaxRasterHeight);
        rect(m, buf + 26, &d.Nominal); rect(m, buf + 34, &d.MaxOScan); rect(m, buf + 42, &d.VideoOScan);
        rect(m, buf + 50, &d.TxtOScan); rect(m, buf + 58, &d.StdOScan);
        n = 88;
        break;
    }
    case DTAG_MNTR: {
        struct MonitorInfo mi;
        if (!GetDisplayInfoData(h, (UBYTE *)&mi, sizeof(mi), DTAG_MNTR, id) || size < 40)
            return 0;
        dih(m, buf, tag, id, 96);
        /* MonitorInfo: Mspc 16 (a host pointer: none), ViewPosition 20, ViewResolution 24,
         * ViewPositionRange 28, TotalRows 36, TotalColorClocks 38, MinRow 40, Compatibility 42 */
        WR16(buf + 20, (uint16_t)mi.ViewPosition.x); WR16(buf + 22, (uint16_t)mi.ViewPosition.y);
        WR16(buf + 24, (uint16_t)mi.ViewResolution.x); WR16(buf + 26, (uint16_t)mi.ViewResolution.y);
        rect(m, buf + 28, &mi.ViewPositionRange);
        WR16(buf + 36, mi.TotalRows); WR16(buf + 38, mi.TotalColorClocks); WR16(buf + 40, mi.MinRow);
        WR16(buf + 42, (uint16_t)mi.Compatibility);
        n = 96;
        break;
    }
    case DTAG_NAME: {
        struct NameInfo ni;
        if (!GetDisplayInfoData(h, (UBYTE *)&ni, sizeof(ni), DTAG_NAME, id) || size < 48)
            return 0;
        dih(m, buf, tag, id, 56);
        memcpy(m->mem + buf + 16, ni.Name, DISPLAYNAMELEN);
        m->mem[buf + 16 + DISPLAYNAMELEN - 1] = 0;
        n = 56;
        break;
    }
    default:
        return 0;
    }
    return n < size ? n : size;
}

/* ------------------------------------------------------------- bitmaps */

static uint32_t g_allocbitmap(qrx_mos_t *m)
{
    struct BitMap *friend_bm = QRX_A(0) ? host_bm(m, QRX_A(0)) : NULL, *bm;
    uint32_t g;
    gobj_t *o;
    if (!libs_ok(m))
        return 0;
    if (m->cpu68_run && !QRX_A(0) && QRX_D(2) >= 1 && QRX_D(2) <= 8 && QRX_D(0) && QRX_D(1) &&
        QRX_D(0) <= 16384 && QRX_D(1) <= 16384 && !(QRX_D(3) & BMF_SPECIALFMT) && !qrx_mos_env_on("QRX_OS3_HOSTBM")) {
        /* QRXOS3, no friend: a planar bitmap as OS3 gives it, its planes in guest memory, since
         * 68k programs write Planes[] themselves (Flashcards copies its IFF images in so) */
        uint32_t d = QRX_D(2), bpr = ((QRX_D(0) + 15u) >> 4) * 2u, rows = QRX_D(1), i;
        uint32_t inter = (QRX_D(3) & BMF_INTERLEAVED) != 0;
        g = qrx_mos_alloc(m, 40 + bpr * rows * d + bpr * d, MEMF_CLEAR);   /* (interleaved: the last plane read with the whole stride) */
        if (!g)
            return 0;
        WR16(g + 0, inter ? bpr * d : bpr);
        WR16(g + 2, rows);
        WR8(g + 4, inter ? BMF_INTERLEAVED : 0);
        WR8(g + 5, d);
        for (i = 0; i < d; i++)
            WR32(g + 8 + i * 4, g + 40 + (inter ? i * bpr : i * bpr * rows));
        if (!wrap_planar(m, g) || !(o = find_guest(m, K_BM, g))) {
            qrx_mos_dealloc(m, g);
            return 0;
        }
        o->flags |= OF_GALLOC;
        return g;
    }
    bm = AllocBitMap(QRX_D(0), QRX_D(1), QRX_D(2), QRX_D(3) & ~BMF_SPECIALFMT, friend_bm);
    if (!bm)
        return 0;
    g = qrx_mos_alloc(m, 40, MEMF_CLEAR);
    if (!g || !(o = add_obj(m, K_BM, g, bm))) {
        FreeBitMap(bm);
        return 0;
    }
    o->flags |= OF_OWN;
    sync_bm(m, g, bm);
    /* a friend of a 16-bit screen (SDL's surface), or asked for as RGB565 (BMF_SPECIALFMT with
     * PIXFMT_RGB16 in the top byte): 16-bit pixels for the program as well */
    if (GetBitMapAttr(bm, BMA_DEPTH) > 16 &&
        ((bm16_is(friend_bm) && QRX_D(2) >= 15) ||
         ((QRX_D(3) & BMF_SPECIALFMT) && (QRX_D(3) >> 24) == PIXFMT_RGB16)))
        bm16_set(bm, 1);
    return g;
}

static uint32_t g_freebitmap(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_BM, QRX_A(0)), *r;
    gui_t *g = gui(m);
    uint32_t i;
    if (!o)
        return 0;
    for (i = 0; i < MAX_OBJ; i++) {   /* RastPorts left pointing at it */
        r = &g->obj[i];
        if (r->kind == K_RP && (r->flags & OF_OWN) &&
            ((struct RastPort *)r->host)->BitMap == (struct BitMap *)o->host)
            ((struct RastPort *)r->host)->BitMap = NULL;
    }
    shadows_drop(m, (struct BitMap *)o->host);
    if (o->flags & OF_GALLOC) {
        WaitBlit();
        drop_obj(o);
        qrx_mos_dealloc(m, QRX_A(0));
        return 0;
    }
    if (o->flags & OF_OWN) {
        WaitBlit();
        bm16_set((struct BitMap *)o->host, 0);
        FreeBitMap((struct BitMap *)o->host);
        qrx_mos_dealloc(m, QRX_A(0));
    }
    drop_obj(o);
    return 0;
}

/* datatypes: a 24-bit bitmap with a decoded picture (A,R,G,B bytes), for PDTA_DestBitMap */
uint32_t qrx_mos_gui_argb_bitmap(qrx_mos_t *m, const uint8_t *argb, uint32_t w, uint32_t h)
{
    struct BitMap *bm;
    struct RastPort rp;
    uint32_t g;
    gobj_t *o;
    if (!libs_ok(m) || !w || !h)
        return 0;
    if (!(bm = AllocBitMap(w, h, 24, BMF_CLEAR, NULL)))
        return 0;
    InitRastPort(&rp);
    rp.BitMap = bm;
    WritePixelArray((APTR)argb, 0, 0, (UWORD)(w * 4), &rp, 0, 0, (UWORD)w, (UWORD)h, RECTFMT_ARGB);
    g = qrx_mos_alloc(m, 40, MEMF_CLEAR);
    if (!g || !(o = add_obj(m, K_BM, g, bm))) {
        if (g)
            qrx_mos_dealloc(m, g);
        FreeBitMap(bm);
        return 0;
    }
    o->flags |= OF_OWN;
    sync_bm(m, g, bm);
    return g;
}

/* FreeBitMap of a bitmap qrx_mos_gui_bitmap_argb made */
void qrx_mos_gui_bitmap_free(qrx_mos_t *m, uint32_t gbm)
{
    uint32_t a0 = QRX_A(0);
    qrx_mos_setreg(m, QRX_MOS_EH_A(0), gbm);
    g_freebitmap(m);
    qrx_mos_setreg(m, QRX_MOS_EH_A(0), a0);
}

static uint32_t g_initbitmap(qrx_mos_t *m)
{
    uint32_t bm = QRX_A(0);
    UWORD w = (UWORD)QRX_D(1);
    gobj_t *o = find_guest(m, K_BM, bm);
    if (!bm || !qrx_mos_valid(m, bm, 40))
        return 0;
    if (o && (o->flags & OF_PLANAR))
        drop_obj(o);   /* wrapped anew on the next use */
    WR16(bm + 0, ((w + 15) >> 4) * 2);
    WR16(bm + 2, (UWORD)QRX_D(2));
    WR8(bm + 4, 0);
    WR8(bm + 5, (UBYTE)QRX_D(0));
    WR16(bm + 6, 0);
    return 0;
}

static uint32_t g_allocraster(qrx_mos_t *m)
{
    uint32_t w = QRX_D(0) & 0xFFFF, h = QRX_D(1) & 0xFFFF;
    return qrx_mos_alloc(m, ((w + 15) >> 4) * 2 * h, 0);
}

static uint32_t g_freeraster(qrx_mos_t *m)
{
    if (QRX_A(0))
        qrx_mos_dealloc(m, QRX_A(0));
    return 0;
}

static uint32_t g_bltbitmap(qrx_mos_t *m)
{
    struct BitMap *s = host_bm(m, QRX_A(0)), *d = host_bm(m, QRX_A(1));
    if (!s || !d)
        return 0;
    return (uint32_t)BltBitMap(s, (WORD)QRX_D(0), (WORD)QRX_D(1), d, (WORD)QRX_D(2), (WORD)QRX_D(3),
                               (WORD)QRX_D(4), (WORD)QRX_D(5), (UBYTE)QRX_D(6), (UBYTE)QRX_D(7), NULL);
}

/* -------- blits between a program's own planar bitmap and a true colour screen
 * The program asked for a screen of up to 256 colours and got one of the display's true colour
 * modes; its own planar bitmaps (InitBitMap, AllocRaster: toolbar images, a saved background)
 * hold pens. AROS's blit between the two takes the pens as pixel values and the pixel values'
 * low bits as pens; on the Amiga both sides are pens. The pens go through the screen's palette
 * here (ATcadMax's toolbars, the background it restores under its requesters). */

static int pl_guest(qrx_mos_t *m, struct BitMap *b)
{
    gobj_t *o = b ? find_host(m, K_BM, b) : NULL;
    return o && (o->flags & OF_PLANAR) && b->Depth <= 8;
}

static int pl_palette(qrx_mos_t *m, struct BitMap *tc, ULONG *argb, int *n)
{
    gui_t *g = gui(m);
    struct Screen *sc = NULL;
    ULONG rgb[3 * 256];
    uint32_t i;
    int k, cnt;
    if (!g)
        return 0;
    for (i = 0; i < g->top && !sc; i++)
        if (g->obj[i].kind == K_SCR && g->obj[i].host && ((struct Screen *)g->obj[i].host)->RastPort.BitMap == tc)
            sc = (struct Screen *)g->obj[i].host;
    if (!sc || !sc->ViewPort.ColorMap)
        return 0;
    cnt = sc->ViewPort.ColorMap->Count;
    if (cnt > 256) cnt = 256;
    if (cnt < 2)
        return 0;
    GetRGB32(sc->ViewPort.ColorMap, 0, (ULONG)cnt, rgb);
    for (k = 0; k < cnt; k++)
        argb[k] = 0xFF000000u | (rgb[3 * k] >> 24) << 16 | (rgb[3 * k + 1] >> 24) << 8 | rgb[3 * k + 2] >> 24;
    *n = cnt;
    return 1;
}

static int pl_pen(const ULONG *pal, int n, ULONG c)
{
    int k, best = 0;
    long bd = 0x7FFFFFFF;
    c |= 0xFF000000u;
    for (k = 0; k < n; k++) {
        long dr, dg, db, d;
        if (pal[k] == c)
            return k;
        dr = (long)((pal[k] >> 16) & 255) - (long)((c >> 16) & 255);
        dg = (long)((pal[k] >> 8) & 255) - (long)((c >> 8) & 255);
        db = (long)(pal[k] & 255) - (long)(c & 255);
        d = dr * dr + dg * dg + db * db;
        if (d < bd) { bd = d; best = k; }
    }
    return best;
}

static unsigned pl_get(struct BitMap *b, int x, int y)
{
    unsigned p = 0, i;
    for (i = 0; i < b->Depth; i++)
        if (b->Planes[i] && (b->Planes[i][(size_t)y * b->BytesPerRow + (x >> 3)] & (0x80 >> (x & 7))))
            p |= 1u << i;
    return p;
}

static void pl_put(struct BitMap *b, int x, int y, unsigned p)
{
    unsigned i;
    for (i = 0; i < b->Depth; i++) {
        UBYTE *q;
        if (!b->Planes[i] || b->Planes[i] == (PLANEPTR)-1 || b->Planes[i] == gp_zeros || b->Planes[i] == gp_ones)
            continue;
        q = &b->Planes[i][(size_t)y * b->BytesPerRow + (x >> 3)];
        if (p & (1u << i)) *q |= (UBYTE)(0x80 >> (x & 7));
        else *q &= (UBYTE)~(0x80 >> (x & 7));
    }
}

/* the blitter's minterm with A all ones, bit by bit over the pens: B the source, C the destination */
static unsigned pl_minterm(unsigned b, unsigned c, unsigned mt, unsigned depth)
{
    unsigned r = 0, i;
    for (i = 0; i < depth; i++) {
        unsigned bb = (b >> i) & 1, cc = (c >> i) & 1;
        r |= ((mt >> (4 + (bb << 1 | cc))) & 1u) << i;
    }
    return r;
}

/* 1: done here (one side a program's planar bitmap, the other a true colour screen's) */
static int pl_blit(qrx_mos_t *m, struct RastPort *srp, int sx, int sy, struct RastPort *drp, int dx, int dy,
                   int w, int h, unsigned mt)
{
    struct BitMap *sb = srp ? srp->BitMap : NULL, *db = drp ? drp->BitMap : NULL;
    ULONG pal[256], *t;
    struct BitMap *tb;
    struct RastPort trp;
    int n = 0, x, y, sp, dp;
    if (!sb || !db || w <= 0 || h <= 0 || !CyberGfxBase)
        return 0;
    sp = pl_guest(m, sb);
    dp = pl_guest(m, db);
    if (sp == dp)
        return 0;
    if (sp ? GetBitMapAttr(db, BMA_DEPTH) <= 8 : GetBitMapAttr(sb, BMA_DEPTH) <= 8)
        return 0;
    if (!pl_palette(m, sp ? db : sb, pal, &n))
        return 0;
    if (sp && (sx < 0 || sy < 0 || (sx + w + 7) / 8 > sb->BytesPerRow || sy + h > sb->Rows))
        return 0;
    if (dp && (dx < 0 || dy < 0 || (dx + w + 7) / 8 > db->BytesPerRow || dy + h > db->Rows))
        return 0;
    t = (ULONG *)malloc((size_t)w * h * 4);
    if (!t)
        return 0;
    /* through a bitmap of the screen's kind and graphics' own blits: they reach the parts of a
     * smart refresh window that others cover (the layer's saved bitmaps), the pixel array calls
     * on the window only what is shown */
    tb = AllocBitMap((ULONG)w, (ULONG)h, (ULONG)GetBitMapAttr(sp ? db : sb, BMA_DEPTH), BMF_MINPLANES, sp ? db : sb);
    if (tb) {
        InitRastPort(&trp);
        trp.BitMap = tb;
    }
    if (sp) {   /* pens onto the screen: its colours, the minterm over the pens */
        if ((mt & 0xF0) != 0xC0) {
            if (tb) {
                ClipBlit(drp, (WORD)dx, (WORD)dy, &trp, 0, 0, (WORD)w, (WORD)h, 0xC0);
                ReadPixelArray(t, 0, 0, (UWORD)(w * 4), &trp, 0, 0, (UWORD)w, (UWORD)h, RECTFMT_ARGB);
            } else
                ReadPixelArray(t, 0, 0, (UWORD)(w * 4), drp, (UWORD)dx, (UWORD)dy, (UWORD)w, (UWORD)h, RECTFMT_ARGB);
        }
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++) {
                unsigned b = pl_get(sb, sx + x, sy + y), c = 0, r;
                if ((mt & 0xF0) != 0xC0)
                    c = (unsigned)pl_pen(pal, n, t[y * w + x]);
                r = (mt & 0xF0) == 0xC0 ? b : pl_minterm(b, c, mt, sb->Depth);
                t[y * w + x] = pal[r < (unsigned)n ? r : 0];
            }
        if (tb) {
            WritePixelArray(t, 0, 0, (UWORD)(w * 4), &trp, 0, 0, (UWORD)w, (UWORD)h, RECTFMT_ARGB);
            BltBitMapRastPort(tb, 0, 0, drp, (WORD)dx, (WORD)dy, (WORD)w, (WORD)h, 0xC0);
        } else
            WritePixelArray(t, 0, 0, (UWORD)(w * 4), drp, (UWORD)dx, (UWORD)dy, (UWORD)w, (UWORD)h, RECTFMT_ARGB);
    } else {    /* the screen's colours into pens */
        if (tb) {
            ClipBlit(srp, (WORD)sx, (WORD)sy, &trp, 0, 0, (WORD)w, (WORD)h, 0xC0);
            ReadPixelArray(t, 0, 0, (UWORD)(w * 4), &trp, 0, 0, (UWORD)w, (UWORD)h, RECTFMT_ARGB);
        } else
            ReadPixelArray(t, 0, 0, (UWORD)(w * 4), srp, (UWORD)sx, (UWORD)sy, (UWORD)w, (UWORD)h, RECTFMT_ARGB);
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++) {
                unsigned b = (unsigned)pl_pen(pal, n, t[y * w + x]) & ((1u << db->Depth) - 1);
                pl_put(db, dx + x, dy + y, (mt & 0xF0) == 0xC0 ? b : pl_minterm(b, pl_get(db, dx + x, dy + y), mt, db->Depth));
            }
    }
    free(t);
    if (tb) {
        WaitBlit();
        FreeBitMap(tb);
    }
    return 1;
}

static uint32_t g_bltbitmaprastport(qrx_mos_t *m)
{
    struct BitMap *s = host_bm(m, QRX_A(0));
    RP_OR_RET(rp);
    if (s && pl_guest(m, s)) {
        struct RastPort t;
        InitRastPort(&t);
        t.BitMap = s;
        if (pl_blit(m, &t, (WORD)QRX_D(0), (WORD)QRX_D(1), rp, (WORD)QRX_D(2), (WORD)QRX_D(3),
                    (WORD)QRX_D(4), (WORD)QRX_D(5), (UBYTE)QRX_D(6)))
            return 0;
    }
    if (s)
        BltBitMapRastPort(s, (WORD)QRX_D(0), (WORD)QRX_D(1), rp, (WORD)QRX_D(2), (WORD)QRX_D(3),
                          (WORD)QRX_D(4), (WORD)QRX_D(5), (UBYTE)QRX_D(6));
    return 0;
}

static uint32_t g_bltmaskbitmaprastport(qrx_mos_t *m)
{
    struct BitMap *s = host_bm(m, QRX_A(0));
    RP_OR_RET(rp);
    if (s && QRX_A(2))
        BltMaskBitMapRastPort(s, (WORD)QRX_D(0), (WORD)QRX_D(1), rp, (WORD)QRX_D(2), (WORD)QRX_D(3),
                              (WORD)QRX_D(4), (WORD)QRX_D(5), (UBYTE)QRX_D(6),
                              (PLANEPTR)G(QRX_A(2)));
    return 0;
}

static uint32_t g_clipblit(qrx_mos_t *m)
{
    struct RastPort *s = host_rp(m, QRX_A(0));
    RP_OR_RET(rp);
    if (m->trace)
        qrx_mos_log(m, "  ClipBlit %d,%d -> %d,%d size %dx%d minterm %02x: src %p (bitmap %p depth %d) dst bitmap %p depth %d",
                    (int)(WORD)QRX_D(0), (int)(WORD)QRX_D(1), (int)(WORD)QRX_D(2), (int)(WORD)QRX_D(3),
                    (int)(WORD)QRX_D(4), (int)(WORD)QRX_D(5), (unsigned)(UBYTE)QRX_D(6), (void *)s,
                    s ? (void *)s->BitMap : NULL, s && s->BitMap ? (int)GetBitMapAttr(s->BitMap, BMA_DEPTH) : 0,
                    (void *)rp->BitMap, rp->BitMap ? (int)GetBitMapAttr(rp->BitMap, BMA_DEPTH) : 0);
    if (s && !pl_blit(m, s, (WORD)QRX_D(0), (WORD)QRX_D(1), rp, (WORD)QRX_D(2), (WORD)QRX_D(3),
                      (WORD)QRX_D(4), (WORD)QRX_D(5), (UBYTE)QRX_D(6)))
        ClipBlit(s, (WORD)QRX_D(0), (WORD)QRX_D(1), rp, (WORD)QRX_D(2), (WORD)QRX_D(3),
                 (WORD)QRX_D(4), (WORD)QRX_D(5), (UBYTE)QRX_D(6));
    return 0;
}

static uint32_t g_setwritemask(qrx_mos_t *m)
{
    struct RastPort *rp = host_rp(m, QRX_A(0));
    if (!rp)
        return 0;
    WR8(QRX_A(0) + 24, QRX_D(0));
    return SetWriteMask(rp, QRX_D(0));
}

static uint32_t g_setoutlinepen(qrx_mos_t *m)
{
    struct RastPort *rp = host_rp(m, QRX_A(0));
    if (!rp)
        return 0;
    WR8(QRX_A(0) + 27, QRX_D(0));
    return SetOutlinePen(rp, QRX_D(0));
}

/* LockBitMapTagList: the frame buffer is host memory, out of the guest's
 * reach.  The guest gets a copy in its own memory (ARGB32, or LUT8 on
 * bitmaps of 8 bits and less); UnLockBitMap writes it back. */
/* LockBitMap's pixels: one guest buffer per bitmap, kept from lock to lock at the same address.
 * Programs keep the base address of one lock and go on writing there after UnLockBitMap
 * (Wazp3D, minigl's renderer, does every frame), so the buffer stays, and the rows the program
 * changed (compared with a host copy of what the bitmap held) reach the bitmap at every unlock,
 * at the next lock and at the frame points (WaitTOF, WaitBOVP, ChangeScreenBuffer). Unchanged
 * rows are not written back: drawing through the library meanwhile stays. */
#define NSHADOW 8
static struct shadow {
    qrx_mos_t *m;
    struct BitMap *bm;
    uint32_t buf, w, h, bpp;
    uint8_t *copy;
} shadows[NSHADOW];

static void shadow_flush(struct shadow *sh)
{
    qrx_mos_t *m = sh->m;
    struct RastPort rp;
    uint32_t bpr = sh->w * sh->bpp, y, y0;
    uint8_t *g = (uint8_t *)G(sh->buf);
    InitRastPort(&rp);
    rp.BitMap = sh->bm;
    for (y = 0; y < sh->h; ) {
        if (!memcmp(g + y * bpr, sh->copy + y * bpr, bpr)) {
            y++;
            continue;
        }
        for (y0 = y; y < sh->h && memcmp(g + y * bpr, sh->copy + y * bpr, bpr); y++)
            ;
        {   /* QRX_OS3_SHADOWLOG=n: the first n row ranges a program wrote (to see what a renderer draws) */
            static int left = -1;
            if (left < 0) { const char *e = getenv("QRX_OS3_SHADOWLOG"); left = e ? atoi(e) : 0; }
            if (left > 0) {
                left--;
                qrx_mos_log(m, "shadow %08x: rows %u-%u changed, first pixel %08x", (unsigned)sh->buf, (unsigned)y0,
                            (unsigned)y - 1, (unsigned)RD32(sh->buf + y0 * bpr));
            }
        }
        memcpy(sh->copy + y0 * bpr, g + y0 * bpr, (y - y0) * bpr);
        if (sh->bpp == 2)
            rgb16_write(g + y0 * bpr, bpr, &rp, 0, y0, sh->w, y - y0);
        else
            WritePixelArray(g + y0 * bpr, 0, 0, bpr, &rp, 0, (UWORD)y0, (UWORD)sh->w, (UWORD)(y - y0),
                            sh->bpp == 4 ? RECTFMT_ARGB : RECTFMT_LUT8);
    }
}

/* the frame points: what the program wrote since reaches the screen */
static void shadows_flush(qrx_mos_t *m)
{
    unsigned i;
    if (!CyberGfxBase)
        return;
    for (i = 0; i < NSHADOW; i++)
        if (shadows[i].m == m && shadows[i].bm)
            shadow_flush(&shadows[i]);
}

/* the bitmap goes away (FreeBitMap, CloseScreen, the end): NULL bm drops all of the program's */
static void shadows_drop(qrx_mos_t *m, struct BitMap *bm)
{
    unsigned i;
    for (i = 0; i < NSHADOW; i++)
        if (shadows[i].m == m && shadows[i].bm && (!bm || shadows[i].bm == bm)) {
            if (bm && CyberGfxBase)
                shadow_flush(&shadows[i]);
            qrx_mos_dealloc(m, shadows[i].buf);
            free(shadows[i].copy);
            memset(&shadows[i], 0, sizeof(shadows[i]));
        }
}

static struct shadow *shadow_get(qrx_mos_t *m, struct BitMap *bm)
{
    struct RastPort rp;
    struct shadow *sh = NULL;
    uint32_t w = GetBitMapAttr(bm, BMA_WIDTH), h = GetBitMapAttr(bm, BMA_HEIGHT);
    uint32_t bpp = bm16_is(bm) ? 2 : GetBitMapAttr(bm, BMA_DEPTH) > 8 ? 4 : 1;
    unsigned i;
    for (i = 0; i < NSHADOW; i++)
        if (shadows[i].m == m && shadows[i].bm == bm) {
            sh = &shadows[i];
            if (sh->w == w && sh->h == h && sh->bpp == bpp) {
                shadow_flush(sh);                     /* what was written since the unlock */
                break;
            }
            shadows_drop(m, bm);
            sh = NULL;
            break;
        }
    if (!sh || !sh->bm) {
        for (i = 0; i < NSHADOW && shadows[i].bm; i++)
            ;
        if (i == NSHADOW)
            return NULL;
        sh = &shadows[i];
        sh->buf = qrx_mos_alloc(m, w * h * bpp, 0);
        sh->copy = (uint8_t *)malloc((size_t)w * h * bpp);
        if (!sh->buf || !sh->copy) {
            if (sh->buf)
                qrx_mos_dealloc(m, sh->buf);
            free(sh->copy);
            memset(sh, 0, sizeof(*sh));
            return NULL;
        }
        sh->m = m;
        sh->bm = bm;
        sh->w = w;
        sh->h = h;
        sh->bpp = bpp;
    }
    InitRastPort(&rp);
    rp.BitMap = bm;
    if (bpp == 2)
        rgb16_read((uint8_t *)G(sh->buf), w * 2, &rp, 0, 0, w, h);
    else
        ReadPixelArray(G(sh->buf), 0, 0, w * bpp, &rp, 0, 0, w, h, bpp == 4 ? RECTFMT_ARGB : RECTFMT_LUT8);
    memcpy(sh->copy, G(sh->buf), (size_t)w * h * bpp);
    return sh;
}

static uint32_t c_lockbitmap(qrx_mos_t *m)
{
    struct BitMap *bm = host_bm(m, QRX_A(0));
    struct shadow *sh;
    uint32_t list = QRX_A(1), guard = 0, fmt, gl;
    gobj_t *o;
    if (!bm || !CyberGfxBase || !(sh = shadow_get(m, bm)))
        return 0;
    fmt = sh->bpp == 4 ? PIXFMT_ARGB32 : sh->bpp == 2 ? PIXFMT_RGB16 : PIXFMT_LUT8;
    gl = qrx_mos_alloc(m, 16, MEMF_CLEAR);
    o = gl ? add_obj(m, K_LOCK, gl, sh) : NULL;
    if (!o) {
        if (gl)
            qrx_mos_dealloc(m, gl);
        return 0;
    }
    while (list && guard++ < 32) {
        uint32_t t = RD32(list), d = RD32(list + 4), v = 0;
        if (t == 0)
            break;
        list += 8;
        switch (t) {
        case LBMI_WIDTH: v = sh->w; break;
        case LBMI_HEIGHT: v = sh->h; break;
        case LBMI_DEPTH: v = sh->bpp * 8; break;
        case LBMI_PIXFMT: v = fmt; break;
        case LBMI_BYTESPERPIX: v = sh->bpp; break;
        case LBMI_BYTESPERROW: v = sh->w * sh->bpp; break;
        case LBMI_BASEADDRESS: v = sh->buf; break;
        default: continue;
        }
        if (d)
            WR32(d, v);
    }
    return o->guest;
}

static uint32_t c_unlockbitmap(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_LOCK, QRX_A(0));
    unsigned i;
    if (!o)
        return 0;
    for (i = 0; i < NSHADOW; i++)
        if (&shadows[i] == (struct shadow *)o->host && shadows[i].bm)
            shadow_flush(&shadows[i]);
    qrx_mos_dealloc(m, o->guest);
    drop_obj(o);
    return 0;
}

/* --------------------------------------------------------- cybergraphics */

static uint32_t c_writepixelarray(qrx_mos_t *m)
{
    struct RastPort *rp = host_rp(m, QRX_A(1));
    if (!rp || !QRX_A(0) || !CyberGfxBase)
        return 0;
    UBYTE fmt = (UBYTE)QRX_D(7);
    if (fmt == RECTFMT_RAW && bm16_is(rp->BitMap)) {
        /* RECTFMT_RAW on a 16-bit screen of the program's (see bm16): its pixels are RGB565 */
        rgb16_write((uint8_t *)G(QRX_A(0)) + (uint32_t)QRX_D(1) * (UWORD)QRX_D(2) + (UWORD)QRX_D(0) * 2u, (UWORD)QRX_D(2), rp,
                    (UWORD)QRX_D(3), (UWORD)QRX_D(4), (UWORD)QRX_D(5), (UWORD)QRX_D(6));
        return (uint32_t)QRX_D(5) * (UWORD)QRX_D(6);
    }
    return (uint32_t)WritePixelArray(G(QRX_A(0)), (UWORD)QRX_D(0), (UWORD)QRX_D(1),
                                     (UWORD)QRX_D(2), rp, (UWORD)QRX_D(3), (UWORD)QRX_D(4),
                                     (UWORD)QRX_D(5), (UWORD)QRX_D(6), fmt);
}

/* ScalePixelArray(src A0, srcw D0, srch D1, srcmod D2, rp A1, destx D3, desty D4, destw D5,
 * desth D6, format D7): MorphUAE draws its Amiga display with it */
static uint32_t c_scalepixelarray(qrx_mos_t *m)
{
    struct RastPort *rp = host_rp(m, QRX_A(1));
    UWORD sw = (UWORD)QRX_D(0), sh = (UWORD)QRX_D(1), mod = (UWORD)QRX_D(2);
    if (!rp || !QRX_A(0) || !CyberGfxBase || !sw || !sh || !qrx_mos_valid(m, QRX_A(0), (uint32_t)mod * sh))
        return 0;
    return (uint32_t)ScalePixelArray(G(QRX_A(0)), sw, sh, mod, rp, (WORD)QRX_D(3), (WORD)QRX_D(4),
                                     (UWORD)QRX_D(5), (UWORD)QRX_D(6), (UBYTE)QRX_D(7));
}

/* WritePixelArrayAlpha(src A0, srcx D0, srcy D1, srcmod D2, rp A1, destx D3, desty D4, width D5,
 * height D6, globalalpha D7): ARGB pixels blended into the RastPort (Accord's buttons, icons) */
static uint32_t c_writepixelarrayalpha(qrx_mos_t *m)
{
    struct RastPort *rp = host_rp(m, QRX_A(1));
    if (!rp || !QRX_A(0) || !CyberGfxBase)
        return 0;
    return (uint32_t)WritePixelArrayAlpha(G(QRX_A(0)), (UWORD)QRX_D(0), (UWORD)QRX_D(1),
                                          (UWORD)QRX_D(2), rp, (UWORD)QRX_D(3), (UWORD)QRX_D(4),
                                          (UWORD)QRX_D(5), (UWORD)QRX_D(6), (ULONG)QRX_D(7));
}

/* WriteLUTPixelArray(src A0, srcx D0, srcy D1, srcmod D2, rp A1, ctable A2, destx D3, desty D4,
 * width D5, height D6, ctabformat D7): 8-bit indices through a guest XRGB8 table (CTABFMT_XRGB8 = 0,
 * big-endian ULONGs, so each entry's bytes are already ARGB in memory) and written as RECTFMT_ARGB
 * (Grafx2's SDL backend). */
static uint32_t c_writelutpixelarray(qrx_mos_t *m)
{
    struct RastPort *rp = host_rp(m, QRX_A(1));
    uint32_t w = QRX_D(5) & 0xffff, h = QRX_D(6) & 0xffff, mod = QRX_D(2) & 0xffff, x, y;
    const uint8_t *src, *tab;
    uint8_t *buf;
    if (!rp || !QRX_A(0) || !QRX_A(2) || !CyberGfxBase || !w || !h || QRX_D(7) != 0)
        return 0;
    buf = malloc((size_t)w * h * 4);
    if (!buf)
        return 0;
    src = (const uint8_t *)G(QRX_A(0));
    tab = (const uint8_t *)G(QRX_A(2));
    for (y = 0; y < h; y++) {
        const uint8_t *s = src + (size_t)(QRX_D(1) + y) * mod + QRX_D(0);
        uint8_t *d = buf + (size_t)y * w * 4;
        for (x = 0; x < w; x++, d += 4) {
            memcpy(d, tab + s[x] * 4u, 4);
            d[0] = 0xff;
        }
    }
    WritePixelArray(buf, 0, 0, (UWORD)(w * 4), rp, (UWORD)QRX_D(3), (UWORD)QRX_D(4), (UWORD)w, (UWORD)h,
                    RECTFMT_ARGB);
    free(buf);
    return w * h;
}

static uint32_t c_readpixelarray(qrx_mos_t *m)
{
    struct RastPort *rp = host_rp(m, QRX_A(1));
    if (!rp || !QRX_A(0) || !CyberGfxBase)
        return 0;
    UBYTE fmt = (UBYTE)QRX_D(7);
    if (fmt == RECTFMT_RAW && bm16_is(rp->BitMap)) {
        /* RECTFMT_RAW on a 16-bit screen of the program's (see bm16): its pixels are RGB565 */
        rgb16_read((uint8_t *)G(QRX_A(0)) + (uint32_t)QRX_D(1) * (UWORD)QRX_D(2) + (UWORD)QRX_D(0) * 2u, (UWORD)QRX_D(2), rp,
                    (UWORD)QRX_D(3), (UWORD)QRX_D(4), (UWORD)QRX_D(5), (UWORD)QRX_D(6));
        return (uint32_t)QRX_D(5) * (UWORD)QRX_D(6);
    }
    return (uint32_t)ReadPixelArray(G(QRX_A(0)), (UWORD)QRX_D(0), (UWORD)QRX_D(1),
                                    (UWORD)QRX_D(2), rp, (UWORD)QRX_D(3), (UWORD)QRX_D(4),
                                    (UWORD)QRX_D(5), (UWORD)QRX_D(6), fmt);
}

static uint32_t c_fillpixelarray(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    if (!CyberGfxBase)
        return 0;
    return (uint32_t)FillPixelArray(rp, (UWORD)QRX_D(0), (UWORD)QRX_D(1), (UWORD)QRX_D(2),
                                    (UWORD)QRX_D(3), QRX_D(4));
}

static uint32_t c_writergbpixel(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    if (!CyberGfxBase)
        return 0;
    return (uint32_t)WriteRGBPixel(rp, (UWORD)QRX_D(0), (UWORD)QRX_D(1), QRX_D(2));
}

static uint32_t c_readrgbpixel(qrx_mos_t *m)
{
    RP_OR_RET(rp);
    if (!CyberGfxBase)
        return 0;
    return (uint32_t)ReadRGBPixel(rp, (UWORD)QRX_D(0), (UWORD)QRX_D(1));
}

static uint32_t c_getcybermapattr(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_BM, QRX_A(0));
    if (!o || !CyberGfxBase) {
        if (m->trace)
            qrx_mos_log(m, "GetCyberMapAttr(%08x, %08x): %s", QRX_A(0), QRX_D(0),
                        o ? "no cybergraphics.library" : "not a bitmap of the guest's");
        return 0;
    }
    if (gui(m))
        gui(m)->queried = 1;
    if (QRX_D(0) == CYBRMATTR_DISPADR)
        return 0; /* no direct access to host frame buffers */
    {
        /* the pixels a program reaches are LockBitMap's: ARGB32 (or LUT8), w * bpp bytes a row,
         * whatever the native bitmap is (Wazp3D converts its frames for what this says) */
        struct BitMap *bm = (struct BitMap *)o->host;
        uint32_t deep = GetBitMapAttr(bm, BMA_DEPTH) > 8, w = GetBitMapAttr(bm, BMA_WIDTH);
        if (bm16_is(bm))
            switch (QRX_D(0)) {
            case CYBRMATTR_XMOD: return w * 2;
            case CYBRMATTR_BPPIX: return 2;
            case CYBRMATTR_PIXFMT: return PIXFMT_RGB16;
            case CYBRMATTR_DEPTH: return 16;
            }
        switch (QRX_D(0)) {
        case CYBRMATTR_XMOD: return w * (deep ? 4 : 1);
        case CYBRMATTR_BPPIX: return deep ? 4 : 1;
        case CYBRMATTR_PIXFMT: return deep ? PIXFMT_ARGB32 : PIXFMT_LUT8;
        case CYBRMATTR_DEPTH: return deep ? 32 : 8;
        }
    }
    {
        uint32_t v = (uint32_t)GetCyberMapAttr((struct BitMap *)o->host, QRX_D(0));
        if (m->trace)
            qrx_mos_log(m, "GetCyberMapAttr(%08x, %08x) -> %u", QRX_A(0), QRX_D(0), v);
        return v;
    }
}

/* BestCModeIDTagList(A0 tags): the native display database's best RTG mode for CYBRBIDTG_Depth,
 * NominalWidth/Height, MonitorID, BoardName (Vampire programs pick their 16/32-bit screen so) */
static uint32_t c_bestcmodeidtaglist(qrx_mos_t *m)
{
    struct TagItem ht[16];
    uint32_t list = QRX_A(0), n = 0, guard = 0;
    if (!CyberGfxBase)
        return (uint32_t)INVALID_ID;
    while (list && guard++ < 64 && n + 1 < sizeof(ht) / sizeof(ht[0])) {
        uint32_t t = RD32(list), d = RD32(list + 4);
        if (t == 0) break;
        if (t == 1) { list += 8; continue; }
        if (t == 2) { list = d; continue; }
        if (t == 3) { list += 8 * (d + 1); continue; }
        list += 8;
        ht[n].ti_Tag = t;
        ht[n++].ti_Data = t == CYBRBIDTG_BoardName ? (IPTR)G(d) : (IPTR)d;
        if (gui(m)) {
            if (t == CYBRBIDTG_Depth) gui(m)->req_d = gui(m)->best_d = d;
            else if (t == CYBRBIDTG_NominalWidth) gui(m)->req_w = gui(m)->best_w = d;
            else if (t == CYBRBIDTG_NominalHeight) gui(m)->req_h = gui(m)->best_h = d;
        }
    }
    ht[n].ti_Tag = TAG_DONE;
    {
        /* SAGA programs ask for what a Vampire has (16 bits at 640x360, a board name...); the native
         * display may not: take the nearest mode there is, the program's pixels go through
         * qrx_mos_gui_saga in its own format anyway. Without board and monitor, then at 24 and 32
         * bits, then at any size, then the Workbench's mode. */
        ULONG id = BestCModeIDTagList(ht), k, depths[3] = { 0, 24, 32 };
        int pass;
        if (m->trace)
            for (k = 0; k < n; k++)
                qrx_mos_log(m, "BestCModeIDTagList: tag %08lx = %lu", (unsigned long)ht[k].ti_Tag, (unsigned long)ht[k].ti_Data);
        for (pass = 0; id == INVALID_ID && pass < 6; pass++) {
            struct TagItem t[4];
            ULONG c = 0, w = 0, h = 0, d = 0;
            for (k = 0; k < n; k++) {
                if (ht[k].ti_Tag == CYBRBIDTG_Depth) d = ht[k].ti_Data;
                else if (ht[k].ti_Tag == CYBRBIDTG_NominalWidth) w = ht[k].ti_Data;
                else if (ht[k].ti_Tag == CYBRBIDTG_NominalHeight) h = ht[k].ti_Data;
            }
            if (pass < 3 && depths[pass]) d = depths[pass];
            else if (pass >= 3) d = depths[pass - 3] ? depths[pass - 3] : d;
            if (d) { t[c].ti_Tag = CYBRBIDTG_Depth; t[c++].ti_Data = d; }
            if (pass < 3 && w) { t[c].ti_Tag = CYBRBIDTG_NominalWidth; t[c++].ti_Data = w; }
            if (pass < 3 && h) { t[c].ti_Tag = CYBRBIDTG_NominalHeight; t[c++].ti_Data = h; }
            t[c].ti_Tag = TAG_DONE;
            id = BestCModeIDTagList(t);
        }
        if (id == INVALID_ID) {
            struct Screen *wb = LockPubScreen(NULL);
            if (wb) {
                id = GetVPModeID(&wb->ViewPort);
                UnlockPubScreen(NULL, wb);
            }
        }
        if (m->trace)
            qrx_mos_log(m, "BestCModeIDTagList -> %08lx", (unsigned long)id);
        if (gui(m)) {
            gui(m)->best_id = (uint32_t)id;
            gui(m)->best_cgx = 1;
        }
        return (uint32_t)id;
    }
}
static uint32_t c_iscybermodeid(qrx_mos_t *m)
{
    return CyberGfxBase ? (uint32_t)IsCyberModeID((ULONG)QRX_D(0)) : 0;
}
static uint32_t c_getcyberidattr(qrx_mos_t *m)   /* GetCyberIDAttr(D0 attr, D1 id) */
{
    if (gui(m))
        gui(m)->queried = 1;
    /* the mode of an open 16-bit screen (see bm16): SDL builds its pixel masks from the mode's
     * format, not the bitmap's */
    if (bm16_scr && (uint32_t)QRX_D(1) == bm16_mode) {
        switch ((uint32_t)QRX_D(0)) {
        case CYBRIDATTR_PIXFMT: return PIXFMT_RGB16;
        case CYBRIDATTR_DEPTH:  return 16;
        case CYBRIDATTR_BPPIX:  return 2;
        }
    }
    return CyberGfxBase ? (uint32_t)GetCyberIDAttr((ULONG)QRX_D(0), (ULONG)QRX_D(1)) : 0;
}


/* ---------------------------------------------------- regions and layers
 * (QRXOS3: AmigaOS 3 programs clip their drawing with regions installed in a window's layer,
 * and draw off screen through layers of their own on a bitmap.)  A guest struct Region (12
 * bytes: bounds, RegionRectangle) stands for a host region; a guest struct Layer (200 bytes:
 * lr_rp at 12, lr_LayerInfo at 68, a RastPort at 100) for a host layer.  A window's WLayer is
 * the token behind its struct Window.  The region a program installed is kept at 48 of the
 * guest layer (lr_cr, which nothing reads here), for InstallClipRegion's result. */
#define LAYER_SAVED_REGION 48u

static struct Region *host_reg(qrx_mos_t *m, uint32_t gr)
{
    gobj_t *o = find_guest(m, K_REG, gr);
    return o ? (struct Region *)o->host : NULL;
}

static void sync_reg(qrx_mos_t *m, uint32_t gr, struct Region *r)
{
    WR16(gr + 0, r->bounds.MinX);
    WR16(gr + 2, r->bounds.MinY);
    WR16(gr + 4, r->bounds.MaxX);
    WR16(gr + 6, r->bounds.MaxY);
}

static uint32_t g_newregion(qrx_mos_t *m)
{
    struct Region *r;
    uint32_t g;
    if (!libs_ok(m) || !(r = NewRegion()))
        return 0;
    g = qrx_mos_alloc(m, 12, MEMF_CLEAR);
    if (!g || !add_obj(m, K_REG, g, r)) {
        DisposeRegion(r);
        if (g)
            qrx_mos_dealloc(m, g);
        return 0;
    }
    return g;
}

/* MUI_AddClipRegion takes the region over (MUI_RemoveClipRegion disposes it): the bridge
 * hands it the host region and forgets the guest struct. */
struct Region *qrx_mos_take_region(qrx_mos_t *m, uint32_t gr)
{
    gobj_t *o = find_guest(m, K_REG, gr);
    struct Region *r;
    if (!o)
        return NULL;
    r = (struct Region *)o->host;
    drop_obj(o);
    qrx_mos_dealloc(m, gr);
    return r;
}

static uint32_t g_disposeregion(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_REG, QRX_A(0));
    if (!o)
        return 0;
    DisposeRegion((struct Region *)o->host);
    drop_obj(o);
    qrx_mos_dealloc(m, QRX_A(0));
    return 0;
}

static uint32_t g_clearregion(qrx_mos_t *m)
{
    struct Region *r = host_reg(m, QRX_A(0));
    if (r) {
        ClearRegion(r);
        sync_reg(m, QRX_A(0), r);
    }
    return 0;
}

/* a guest struct Rectangle: four big endian WORDs, the host's layout */
static uint32_t g_orrectregion(qrx_mos_t *m)
{
    struct Region *r = host_reg(m, QRX_A(0));
    BOOL ok;
    if (!r || !QRX_A(1))
        return 0;
    ok = OrRectRegion(r, (struct Rectangle *)G(QRX_A(1)));
    sync_reg(m, QRX_A(0), r);
    return ok;
}

static uint32_t g_andrectregion(qrx_mos_t *m)
{
    struct Region *r = host_reg(m, QRX_A(0));
    if (!r || !QRX_A(1))
        return 0;
    AndRectRegion(r, (struct Rectangle *)G(QRX_A(1)));
    sync_reg(m, QRX_A(0), r);
    return 0;
}

static uint32_t g_clearrectregion(qrx_mos_t *m)
{
    struct Region *r = host_reg(m, QRX_A(0));
    BOOL ok;
    if (!r || !QRX_A(1))
        return 0;
    ok = ClearRectRegion(r, (struct Rectangle *)G(QRX_A(1)));
    sync_reg(m, QRX_A(0), r);
    return ok;
}

static uint32_t g_xorrectregion(qrx_mos_t *m)
{
    struct Region *r = host_reg(m, QRX_A(0));
    BOOL ok;
    if (!r || !QRX_A(1))
        return 0;
    ok = XorRectRegion(r, (struct Rectangle *)G(QRX_A(1)));
    sync_reg(m, QRX_A(0), r);
    return ok;
}

static uint32_t g_andregionregion(qrx_mos_t *m)
{
    struct Region *a = host_reg(m, QRX_A(0)), *b = host_reg(m, QRX_A(1));
    BOOL ok;
    if (!a || !b)
        return 0;
    ok = AndRegionRegion(a, b);
    sync_reg(m, QRX_A(1), b);
    return ok;
}

static uint32_t g_orregionregion(qrx_mos_t *m)
{
    struct Region *a = host_reg(m, QRX_A(0)), *b = host_reg(m, QRX_A(1));
    BOOL ok;
    if (!a || !b)
        return 0;
    ok = OrRegionRegion(a, b);
    sync_reg(m, QRX_A(1), b);
    return ok;
}

/* the host layer behind a guest layer: a window's WLayer token or a layer of the program's */
static struct Layer *host_layer(qrx_mos_t *m, uint32_t gl)
{
    gui_t *g = gui(m);
    uint32_t i;
    if (!g || !gl)
        return NULL;
    for (i = 0; i < g->top; i++) {
        gobj_t *o = &g->obj[i];
        if (o->kind == K_WIN && o->guest + 236u == gl)
            return ((struct Window *)o->host)->WLayer;
        if (o->kind == K_LAYER && o->guest == gl)
            return (struct Layer *)o->host;
    }
    return NULL;
}

static uint32_t l_installclipregion(qrx_mos_t *m)
{
    uint32_t gl = QRX_A(0), gr = QRX_A(1), old;
    struct Layer *l = host_layer(m, gl);
    if (!l || !LayersBase)
        return 0;
    old = RD32(gl + LAYER_SAVED_REGION);
    InstallClipRegion(l, gr ? host_reg(m, gr) : NULL);
    WR32(gl + LAYER_SAVED_REGION, gr);
    return old;
}

static uint32_t l_newlayerinfo(qrx_mos_t *m)
{
    struct Layer_Info *li;
    if (!libs_ok(m) || !LayersBase || !(li = NewLayerInfo()))
        return 0;
    return token(m, K_LI, li, 64);
}

static uint32_t l_disposelayerinfo(qrx_mos_t *m)
{
    gobj_t *o = find_guest(m, K_LI, QRX_A(0));
    if (!o)
        return 0;
    DisposeLayerInfo((struct Layer_Info *)o->host);
    drop_obj(o);
    qrx_mos_dealloc(m, QRX_A(0));
    return 0;
}

static uint32_t create_layer(qrx_mos_t *m, int behind)
{
    gobj_t *li = find_guest(m, K_LI, QRX_A(0)), *o;
    struct BitMap *bm = host_bm(m, QRX_A(1)), *super = QRX_A(2) ? host_bm(m, QRX_A(2)) : NULL;
    struct Layer *l;
    uint32_t gl, grp;
    if (!li || !bm || !LayersBase)
        return 0;
    l = behind ? CreateBehindLayer((struct Layer_Info *)li->host, bm, (LONG)QRX_D(0), (LONG)QRX_D(1),
                                   (LONG)QRX_D(2), (LONG)QRX_D(3), (LONG)QRX_D(4), super)
               : CreateUpfrontLayer((struct Layer_Info *)li->host, bm, (LONG)QRX_D(0), (LONG)QRX_D(1),
                                    (LONG)QRX_D(2), (LONG)QRX_D(3), (LONG)QRX_D(4), super);
    if (!l)
        return 0;
    gl = qrx_mos_alloc(m, 200, MEMF_CLEAR);
    if (!gl || !(o = add_obj(m, K_LAYER, gl, l))) {
        DeleteLayer(0, l);
        if (gl)
            qrx_mos_dealloc(m, gl);
        return 0;
    }
    grp = gl + 100u;
    WR32(gl + 12, grp);
    WR16(gl + 16, (uint16_t)QRX_D(0));
    WR16(gl + 18, (uint16_t)QRX_D(1));
    WR16(gl + 20, (uint16_t)QRX_D(2));
    WR16(gl + 22, (uint16_t)QRX_D(3));
    WR16(gl + 30, (uint16_t)QRX_D(4));
    WR32(gl + 68, QRX_A(0));
    WR32(grp + 0, gl);
    if (!add_obj(m, K_RP, grp, l->rp)) {
        drop_obj(o);
        DeleteLayer(0, l);
        qrx_mos_dealloc(m, gl);
        return 0;
    }
    sync_rp(m, grp, l->rp);
    return gl;
}

static uint32_t l_createupfrontlayer(qrx_mos_t *m) { return create_layer(m, 0); }
static uint32_t l_createbehindlayer(qrx_mos_t *m) { return create_layer(m, 1); }

static uint32_t l_deletelayer(qrx_mos_t *m)
{
    uint32_t gl = QRX_A(1);
    gobj_t *o = find_guest(m, K_LAYER, gl), *r = find_guest(m, K_RP, gl + 100u);
    if (!o)
        return 0;
    if (r)
        drop_obj(r);
    DeleteLayer(0, (struct Layer *)o->host);
    drop_obj(o);
    qrx_mos_dealloc(m, gl);
    return 1;
}

/* BitMapScale(A0 struct BitScaleArgs): 12 UWORDs, then the source and destination bitmaps */
static uint32_t g_bitmapscale(qrx_mos_t *m)
{
    uint32_t a = QRX_A(0);
    struct BitScaleArgs b;
    if (!a || !qrx_mos_valid(m, a, 48))
        return 0;
    memset(&b, 0, sizeof(b));
    b.bsa_SrcX = RD16(a + 0);
    b.bsa_SrcY = RD16(a + 2);
    b.bsa_SrcWidth = RD16(a + 4);
    b.bsa_SrcHeight = RD16(a + 6);
    b.bsa_XSrcFactor = RD16(a + 8);
    b.bsa_YSrcFactor = RD16(a + 10);
    b.bsa_DestX = RD16(a + 12);
    b.bsa_DestY = RD16(a + 14);
    b.bsa_XDestFactor = RD16(a + 20);
    b.bsa_YDestFactor = RD16(a + 22);
    b.bsa_SrcBitMap = host_bm(m, RD32(a + 24));
    b.bsa_DestBitMap = host_bm(m, RD32(a + 28));
    b.bsa_Flags = RD32(a + 32);
    if (!b.bsa_SrcBitMap || !b.bsa_DestBitMap)
        return 0;
    BitMapScale(&b);
    WR16(a + 16, b.bsa_DestWidth);
    WR16(a + 18, b.bsa_DestHeight);
    return 0;
}

/* TextFit(rp A1, string A0, count D0, extent A2, constraint A3, direction D1, width D2, height D3) */
static uint32_t g_textfit(qrx_mos_t *m)
{
    RP_TEXT_OR_RET(rp);
    return TextFit(rp, (CONST_STRPTR)G(QRX_A(0)), (UWORD)QRX_D(0), (struct TextExtent *)G(QRX_A(2)),
                   (struct TextExtent *)G(QRX_A(3)), (WORD)QRX_D(1), (UWORD)QRX_D(2), (UWORD)QRX_D(3));
}

static uint32_t g_setsoftstyle(qrx_mos_t *m)
{
    RP_TEXT_OR_RET(rp);
    return SetSoftStyle(rp, QRX_D(0), QRX_D(1));
}

static uint32_t g_asksoftstyle(qrx_mos_t *m)
{
    RP_TEXT_OR_RET(rp);
    return AskSoftStyle(rp);
}

#else /* no display on this host */

int qrx_mos_gui_pump(qrx_mos_t *m) { (void)m; return 0; }
int qrx_mos_gui_post(qrx_mos_t *m, uint32_t gwin, uint32_t cls, uint16_t code, const uint32_t *tags, unsigned n) { (void)m; (void)gwin; (void)cls; (void)code; (void)tags; (void)n; return 0; }
void qrx_mos_gui_window_port(qrx_mos_t *m, uint32_t guest_window, uint32_t port) { (void)m; (void)guest_window; (void)port; }
void qrx_mos_gui_saga(qrx_mos_t *m, uint32_t fb, unsigned gfxmode, int32_t modulo) { (void)m; (void)fb; (void)gfxmode; (void)modulo; }
void qrx_mos_gui_argb(qrx_mos_t *m, const uint8_t *buf, uint32_t w, uint32_t h) { (void)m; (void)buf; (void)w; (void)h; }
uint32_t qrx_mos_gui_bitmap_argb(qrx_mos_t *m, uint32_t argb, uint32_t w, uint32_t h) { (void)m; (void)argb; (void)w; (void)h; return 0; }
void qrx_mos_gui_bitmap_free(qrx_mos_t *m, uint32_t gbm) { (void)m; (void)gbm; }
int qrx_mos_gui_chip_key(qrx_mos_t *m, unsigned *buttons, int take) { (void)m; (void)take; *buttons = 0; return -1; }
void qrx_mos_gui_chip_mouse(int *dx, int *dy) { *dx = *dy = 0; }
void qrx_mos_gui_planar(qrx_mos_t *m) { (void)m; }
int qrx_mos_gui_wait(qrx_mos_t *m) { (void)m; return 0; }
void qrx_mos_gui_peek_foreign(qrx_mos_t *m) { (void)m; }
uint32_t qrx_mos_gui_argb_bitmap(qrx_mos_t *m, const uint8_t *argb, uint32_t w, uint32_t h) { (void)m; (void)argb; (void)w; (void)h; return 0; }
void qrx_mos_gui_cleanup(qrx_mos_t *m)
{
    free(m->gui);
    m->gui = NULL;
}

struct con_out {
    FILE *fp;
};

static void con_putc(void *ctx, char c)
{
    fputc(c, ((struct con_out *)ctx)->fp);
}

static uint32_t i_printitext(qrx_mos_t *m) { (void)m; return 0; }
static uint32_t i_drawimage(qrx_mos_t *m) { (void)m; return 0; }
static uint32_t i_intuitextlength(qrx_mos_t *m) { char b[256]; qrx_mos_str(m, qrx_mos_rd32(m, QRX_A(0) + 12), b, sizeof(b)); return 8u * (uint32_t)strlen(b); }
static uint32_t i_addgadget(qrx_mos_t *m) { (void)m; return (uint32_t)-1; }

static uint32_t i_easyrequestargs(qrx_mos_t *m)
{
    uint32_t es = QRX_A(1), args = QRX_A(3);
    char title[128];
    struct con_out o;
    o.fp = stderr;
    qrx_mos_str(m, RD32(es + 8), title, sizeof(title));
    fprintf(stderr, "\n[%s]\n", title[0] ? title : "Request");
    args = qrx_mos_rawfmt(m, RD32(es + 12), args, con_putc, &o);
    fputs("\n[ ", stderr);
    qrx_mos_rawfmt(m, RD32(es + 16), args, con_putc, &o);
    fputs(" ]\n", stderr);
    fflush(stderr);
    return 0; /* no user to ask: the rightmost gadget */
}

static uint32_t i_openwindowtaglist(qrx_mos_t *m)
{
    uint32_t tags = QRX_A(1), guard = 0;
    char title[128] = "";
    while (tags && guard++ < 256 && RD32(tags)) {
        if (RD32(tags) == 0x8000006Eu)
            qrx_mos_str(m, RD32(tags + 4), title, sizeof(title));
        tags += 8;
    }
    qrx_mos_log(m, "OpenWindowTagList(\"%s\"): no display on this host (windows open in QRX OS One)",
                title);
    return 0;
}

static uint32_t i_fail(qrx_mos_t *m)
{
    if (m->trace)
        qrx_mos_log(m, "intuition: no display on this host");
    return 0;
}

static uint32_t i_nop(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

static uint32_t i_displaybeep(qrx_mos_t *m)
{
    (void)m;
    fputc('\a', stderr);
    return 0;
}

#define i_openwindow i_fail
#define i_closewindow i_nop
#define i_modifyidcmp i_nop
#define i_setwindowtitles i_nop
#define i_activatewindow i_nop
#define i_windowtofront i_nop
#define i_windowtoback i_nop
#define i_movewindow i_nop
#define i_sizewindow i_nop
#define i_changewindowbox i_nop
#define i_windowlimits i_nop
#define i_beginrefresh i_nop
#define i_endrefresh i_nop
#define i_refreshwindowframe i_nop
#define i_lockpubscreen i_fail
#define i_lockpubscreenlist i_fail
#define i_lockibase i_nop
#define g_initrastport i_nop
#define i_unlockpubscreen i_nop
#define i_getscreendrawinfo i_fail
#define i_freescreendrawinfo i_nop
#define i_getdrawinfoattr i_fail
#define i_windowaction i_nop
#define i_doubleclick i_fail
#define g_setapen i_nop
#define g_setbpen i_nop
#define g_setdrmd i_nop
#define g_setabpendrmd i_nop
#define g_move i_nop
#define g_draw i_nop
#define g_rectfill i_nop
/* QRXOS3's regions and layers: nothing to clip without a display */
static uint32_t g_newregion(qrx_mos_t *m)
{
    return qrx_mos_alloc(m, 12, MEMF_CLEAR);
}
static uint32_t g_disposeregion(qrx_mos_t *m)
{
    if (QRX_A(0))
        qrx_mos_dealloc(m, QRX_A(0));
    return 0;
}
static uint32_t l_newlayerinfo(qrx_mos_t *m)
{
    return qrx_mos_alloc(m, 64, MEMF_CLEAR);
}
#define g_clearregion i_nop
static uint32_t g_true(qrx_mos_t *m)
{
    (void)m;
    return 1;
}
#define g_orrectregion g_true
#define g_andrectregion i_nop
#define g_clearrectregion g_true
#define g_xorrectregion g_true
#define g_andregionregion g_true
#define g_orregionregion g_true
#define g_bitmapscale i_nop
#define g_textfit i_nop
#define g_setsoftstyle i_nop
#define g_asksoftstyle i_nop
#define l_installclipregion i_nop
#define l_disposelayerinfo g_disposeregion
#define l_createupfrontlayer i_fail
#define l_createbehindlayer i_fail
#define l_deletelayer i_nop
#define g_eraserect i_nop
#define g_setrast i_nop
#define g_writepixel i_nop
#define g_readpixel i_nop
#define g_readpixelarray8 i_nop
#define g_blttemplate i_nop
#define g_readpixelline8 i_nop
#define g_writepixelarray8 i_nop
#define g_writepixelline8 i_nop
#define g_drawellipse i_nop
#define g_polydraw i_nop
#define g_scrollraster i_nop
#define g_text i_nop
#define g_textlength i_nop
#define g_textextent i_nop
#define g_openfont i_fail
#define g_closefont i_nop
#define g_setfont i_nop
#define g_waittof i_nop
#define g_nop i_nop
#define g_waitbovp i_nop
#define g_obtainbestpen i_nop
#define g_releasepen i_nop
#define g_findcolor i_nop
#define g_setrpattrs i_nop
#define g_getrpattrs i_nop
#define g_writechunkypixels i_nop
#define g_getbitmapattr i_nop
#define c_scalepixelarray i_nop
#define c_writepixelarray i_nop
#define c_writepixelarrayalpha i_nop
#define c_writelutpixelarray i_nop
#define c_readpixelarray i_nop
#define c_fillpixelarray i_nop
#define c_writergbpixel i_nop
#define c_readrgbpixel i_nop
#define c_getcybermapattr i_nop
/* no display: a 640x480 RTG mode at the asked depth for programs that only pick one */
static uint32_t c_bestcmodeidtaglist(qrx_mos_t *m) { (void)m; return 0x50001000u; }
static uint32_t c_iscybermodeid(qrx_mos_t *m) { return (QRX_D(0) & 0xF0000000u) == 0x50000000u; }
#define c_getcyberidattr i_nop
#define gt_createmenus i_fail
#define gt_freemenus i_nop
#define gt_getvisualinfo i_fail
#define gt_freevisualinfo i_nop
#define gt_layoutmenus i_fail
#define gt_createcontext i_fail
#define gt_creategadget i_fail
#define gt_freegadgets i_nop
#define gt_beginrefresh i_nop
#define gt_endrefresh i_nop
#define i_setmenustrip i_fail
#define i_resetmenustrip i_fail
#define i_clearmenustrip i_nop
#define i_itemaddress i_fail
#define i_onmenu i_nop
#define i_showtitle i_nop
#define i_offmenu i_nop
#define i_openscreen i_fail
#define i_openscreentaglist i_fail
#define i_closescreen i_nop
#define i_allocscreenbuffer i_fail
#define i_freescreenbuffer i_nop
#define i_changescreenbuffer i_nop
#define i_screentofront i_nop
#define i_screentoback i_nop
#define i_pubscreenstatus i_nop
#define g_setrgb32 i_nop
#define g_setrgb4 i_nop
#define g_loadrgb32 i_nop
#define g_loadrgb4 i_nop
#define g_getrgb32 i_nop
#define g_getrgb4 g_invalid_id
#define i_queryoverscan i_nop
static uint32_t g_bltclear(qrx_mos_t *m)
{
    uint32_t a = QRX_A(1), n = QRX_D(0);
    if (QRX_D(1) & 2u)
        n = (n >> 16) * (n & 0xFFFFu);
    if (a && n && qrx_mos_valid(m, a, n))
        memset(m->mem + a, 0, n);
    return 0;
}
#define g_setrgb32cm i_nop
#define g_obtainpen i_fail
#define g_getvpmodeid i_nop
static uint32_t g_invalid_id(qrx_mos_t *m) { (void)m; return 0xFFFFFFFFu; }   /* INVALID_ID: no display database here */
#define g_nextdisplayinfo g_invalid_id
#define g_finddisplayinfo i_nop
#define g_getdisplayinfodata i_nop
static uint32_t g_modenotavailable(qrx_mos_t *m) { (void)m; return 1; }
#define g_allocbitmap i_fail
#define g_freebitmap i_nop
#define g_initbitmap i_nop
#define g_allocraster i_fail
#define g_freeraster i_nop
#define g_bltbitmap i_nop
#define g_bltbitmaprastport i_nop
#define g_bltmaskbitmaprastport i_nop
#define g_clipblit i_nop
#define g_setwritemask i_nop
#define g_setoutlinepen i_nop
#define c_lockbitmap i_fail
#define c_unlockbitmap i_nop
#define gt_setgadgetattrs i_nop
#define gt_getgadgetattrs i_nop
#define gt_refreshwindow i_nop
#define gt_drawbevelbox i_nop
#define i_addglist i_nop
#define i_removeglist i_nop
#define i_refreshglist i_nop
#define i_refreshgadgets i_nop
#define i_ongadget i_nop
#define i_offgadget i_nop
#define i_activategadget i_nop
#define df_opendiskfont i_fail

static uint32_t df_availfonts(qrx_mos_t *m)
{
    if (QRX_A(0) && QRX_D(0) >= 2)
        WR16(QRX_A(0), 0);   /* no fonts without a display */
    return 0;
}

static uint32_t gt_getimsg(qrx_mos_t *m)
{
    uint32_t port = QRX_A(0), head = RD32(port + 20), succ;
    if (!head || !(succ = RD32(head)))
        return 0;
    WR32(port + 20, succ);
    WR32(succ + 4, port + 20);
    return head;
}

static uint32_t gt_replyimsg(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

#endif

/* BuildEasyRequestArgs(A0 window, A1 easystruct, D0 idcmp, A3 args): the requester is answered
 * here at once, as EasyRequestArgs does. 0 and 1 go back as they are (SysReqHandler passes
 * them on unchanged); another gadget's number goes back as a small stand-in window whose
 * UserPort is already signalled, so that a Wait() on it returns and SysReqHandler gives the
 * number (CrylicEdit's message requesters) */
static struct { uint32_t win, port; uint32_t r; } sysreq[8];

static uint32_t i_buildeasyrequestargs(qrx_mos_t *m)
{
    uint32_t r = i_easyrequestargs(m), w, port, k;
    if (r <= 1)
        return r;
    for (k = 0; k < 8 && sysreq[k].win; k++)
        ;
    w = k < 8 ? qrx_mos_alloc(m, 160, MEMF_CLEAR) : 0;
    port = w ? qrx_mos_alloc(m, 40, MEMF_CLEAR) : 0;
    if (!port)
        return w ? (qrx_mos_dealloc(m, w), 1u) : 1u;
    WR8(port + 8, 4);                   /* NT_MSGPORT */
    WR8(port + 15, 31);                 /* mp_SigBit */
    WR32(port + 16, m->process);        /* mp_SigTask */
    WR32(port + 20, port + 24);         /* an empty mp_MsgList */
    WR32(port + 28, port + 20);
    WR32(w + 86, port);                 /* wd_UserPort */
    sysreq[k].win = w;
    sysreq[k].port = port;
    sysreq[k].r = r;
    qrx_mos_signal(m, m->process, 1u << 31);
    return w;
}

/* SysReqHandler(A0 window, A1 idcmpflags pointer, D0 waitinput) */
static uint32_t i_sysreqhandler(qrx_mos_t *m)
{
    uint32_t w = QRX_A(0), k;
    if (QRX_A(1))
        WR32(QRX_A(1), 0);
    if (w <= 1)
        return w;
    for (k = 0; k < 8; k++)
        if (sysreq[k].win == w)
            return sysreq[k].r;
    return 0;
}

/* FreeSysRequest(A0 window) */
static uint32_t i_freesysrequest(qrx_mos_t *m)
{
    uint32_t w = QRX_A(0), k;
    for (k = 0; k < 8; k++)
        if (w > 1 && sysreq[k].win == w) {
            qrx_mos_dealloc(m, sysreq[k].port);
            qrx_mos_dealloc(m, w);
            sysreq[k].win = 0;
        }
    return 0;
}


/* AutoRequest(window A0, body A1, positive A2, negative A3, flags D0/D1, size D2/D3): the
 * AmigaOS 1.x requester with struct IntuiText chains (IText 12, NextText 16). Shown as an
 * EasyRequest: TRUE for the positive gadget, FALSE for the negative one. */
static void itext_cat(qrx_mos_t *m, uint32_t it, char *out, size_t size, const char *sep)
{
    size_t n = strlen(out);
    unsigned guard = 0;
    for (; it && guard < 32 && qrx_mos_valid(m, it, 20); it = RD32(it + 16), guard++) {
        char t[256], *p;
        qrx_mos_str(m, RD32(it + 12), t, sizeof(t));
        if (n && n + strlen(sep) < size) {
            strcpy(out + n, sep);
            n += strlen(sep);
        }
        for (p = t; *p && n + 2 < size; p++) {
            if (*p == '%' || *p == '|')
                out[n++] = *p == '%' ? '%' : '/';  /* EasyRequest formats again; '|' splits gadgets */
            if (*p != '|')
                out[n++] = *p;
        }
        out[n] = 0;
    }
}

static uint32_t i_autorequest(qrx_mos_t *m)
{
    char text[1024] = "", pos[128] = "", neg[128] = "", gads[260];
    itext_cat(m, QRX_A(1), text, sizeof(text), "\n");
    itext_cat(m, QRX_A(2), pos, sizeof(pos), " ");
    itext_cat(m, QRX_A(3), neg, sizeof(neg), " ");
    if (!neg[0])
        strcpy(neg, "Cancel");
    snprintf(gads, sizeof(gads), pos[0] ? "%s|%s" : "%s%s", pos, neg);
#if QRX_MOS_HAVE_GUI
    if (libs_ok(m)) {
        struct EasyStruct hes;
        memset(&hes, 0, sizeof(hes));
        hes.es_StructSize = sizeof(hes);
        hes.es_Title = (CONST_STRPTR)"Request";
        hes.es_TextFormat = (CONST_STRPTR)text;
        hes.es_GadgetFormat = (CONST_STRPTR)gads;
        return pos[0] && EasyRequestArgs(host_win(m, QRX_A(0)), &hes, NULL, NULL) == 1;
    }
#endif
    fprintf(stderr, "\n[AutoRequest]\n%s\n[ %s ]\n", text, gads);
    fflush(stderr);
    return 0;   /* no user to ask: the negative gadget */
}

/* BestModeIDA(A0 tags): the native display database's answer for the numeric BIDTAG_s (sizes,
 * depth, DIPF flags, monitor, colour bits); BIDTAG_ViewPort and BIDTAG_SourceID's mode stay out.
 * When nothing fits, the Workbench's mode. */
static uint32_t g_bestmodeida(qrx_mos_t *m)
{
#if QRX_MOS_HAVE_GUI
    struct TagItem ht[16];
    uint32_t list = QRX_A(0), n = 0, guard = 0;
    ULONG id;
    if (!libs_ok(m))
        return 0xFFFFFFFFu;
    while (list && guard++ < 64 && n + 1 < sizeof(ht) / sizeof(ht[0])) {
        uint32_t t = RD32(list), d = RD32(list + 4);
        if (t == 0) break;
        if (t == 1) { list += 8; continue; }
        if (t == 2) { list = d; continue; }
        if (t == 3) { list += 8 * (d + 1); continue; }
        list += 8;
        if (t == 0x80000003u)                    /* BIDTAG_ViewPort: a guest pointer */
            continue;
        if (t >= 0x80000001u && t <= 0x8000000Eu) {
            ht[n].ti_Tag = t;
            ht[n++].ti_Data = d;
        }
    }
    ht[n].ti_Tag = TAG_DONE;
    id = BestModeIDA(ht);
    if (id == INVALID_ID) {
        struct Screen *wb = LockPubScreen(NULL);
        if (wb) {
            id = GetVPModeID(&wb->ViewPort);
            UnlockPubScreen(NULL, wb);
        }
    }
    if (gui(m)) {   /* the size asked for: a screen on this mode is drawn in it (see open_screen) */
        gui_t *gg = gui(m);
        uint32_t k;
        gg->best_id = (uint32_t)id;
        gg->best_cgx = 0;
        gg->best_w = gg->best_h = gg->best_d = 0;
        for (k = 0; k < n; k++) {
            if (ht[k].ti_Tag == 0x80000004u || ht[k].ti_Tag == 0x80000006u) gg->best_w = (uint32_t)ht[k].ti_Data;
            else if (ht[k].ti_Tag == 0x80000005u || ht[k].ti_Tag == 0x80000007u) gg->best_h = (uint32_t)ht[k].ti_Data;
        }                                  /* (the depth: the screen's SA_Depth) */
    }
    if (m->trace)
        qrx_mos_log(m, "BestModeIDA -> %08lx", (unsigned long)id);
    return (uint32_t)id;
#else
    (void)m;
    return 0xFFFFFFFFu;                          /* INVALID_ID: no display database */
#endif
}

/* InitTmpRas(A0 tmpras, A1 buffer, D0 size): the guest's TmpRas; Flood brings its own on the host */
static uint32_t g_inittmpras(qrx_mos_t *m)
{
    uint32_t t = QRX_A(0);
    if (t && qrx_mos_valid(m, t, 8)) {
        qrx_mos_wr32(m, t, QRX_A(1));
        qrx_mos_wr32(m, t + 4, QRX_D(0));
    }
    return t;
}

/* Flood(A1 rp, D2 mode, D0 x, D1 y): on the native RastPort, with a TmpRas the size of its bitmap */
static uint32_t g_flood(qrx_mos_t *m)
{
#if QRX_MOS_HAVE_GUI
    RP_OR_RET(rp);
    {
        struct TmpRas tr, *old = rp->TmpRas;
        ULONG w = rp->BitMap ? GetBitMapAttr(rp->BitMap, BMA_WIDTH) : 0;
        ULONG h = rp->BitMap ? GetBitMapAttr(rp->BitMap, BMA_HEIGHT) : 0;
        ULONG sz = RASSIZE(w, h);
        PLANEPTR buf = sz ? AllocVec(sz, MEMF_CHIP | MEMF_CLEAR) : NULL;
        BOOL r = FALSE;
        if (!buf)
            return 0;
        InitTmpRas(&tr, buf, sz);
        rp->TmpRas = &tr;
        r = Flood(rp, QRX_D(2), (WORD)QRX_D(0), (WORD)QRX_D(1));
        rp->TmpRas = old;
        FreeVec(buf);
        return r;
    }
#else
    (void)m;
    return 0;
#endif
}

/* Area fill. InitArea(A0 areainfo, A1 buffer, D0 max): the guest's AreaInfo (VctrTbl 0, VctrPtr 4,
 * FlagTbl 8, FlagPtr 12, Count 16, MaxCount 18, FirstX 20, FirstY 22) keeps the vertices in the
 * guest's buffer (WORD x, y; one flag byte each after them: 0 draw, 1 move, 2/3 an ellipse's centre
 * and radii). AreaMove/AreaDraw/AreaEllipse(A1 rp, D0 x, D1 y[, D2 a, D3 b]) add to it through the
 * RastPort's AreaInfo (+16); AreaEnd(A1 rp) draws them on the native RastPort with the host's
 * area fill and a TmpRas the size of its bitmap, and empties the list. */
static uint32_t g_initarea(qrx_mos_t *m)
{
    uint32_t ai = QRX_A(0), max = QRX_D(0) & 0xffff;
    if (!ai || !qrx_mos_valid(m, ai, 24))
        return 0;
    WR32(ai, QRX_A(1));
    WR32(ai + 4, QRX_A(1));
    WR32(ai + 8, QRX_A(1) + max * 4);
    WR32(ai + 12, QRX_A(1) + max * 4);
    WR16(ai + 16, 0);
    WR16(ai + 18, max);
    return 0;
}

static int area_add(qrx_mos_t *m, uint32_t x, uint32_t y, int flag)
{
    uint32_t rp = QRX_A(1), ai = rp ? RD32(rp + 16) : 0, n, base;
    if (!ai || !qrx_mos_valid(m, ai, 24))
        return -1;
    n = RD16(ai + 16);
    base = RD32(ai);
    if (n >= RD16(ai + 18) || !qrx_mos_valid(m, base + n * 4, 4))
        return -1;
    WR16(base + n * 4, x);
    WR16(base + n * 4 + 2, y);
    qrx_mos_wr8(m, RD32(ai + 8) + n, (uint8_t)flag);
    WR16(ai + 16, n + 1);
    WR32(ai + 4, base + (n + 1) * 4);
    WR32(ai + 12, RD32(ai + 8) + n + 1);
    if (flag == 1) {
        WR16(ai + 20, x);
        WR16(ai + 22, y);
    }
    return 0;
}

static uint32_t g_areamove(qrx_mos_t *m) { return (uint32_t)area_add(m, QRX_D(0), QRX_D(1), 1); }
static uint32_t g_areadraw(qrx_mos_t *m) { return (uint32_t)area_add(m, QRX_D(0), QRX_D(1), 0); }

static uint32_t g_areaellipse(qrx_mos_t *m)
{
    uint32_t rp = QRX_A(1), ai = rp ? RD32(rp + 16) : 0;
    if (!ai || RD16(ai + 16) + 2u > RD16(ai + 18))
        return (uint32_t)-1;
    area_add(m, QRX_D(0), QRX_D(1), 2);
    return (uint32_t)area_add(m, QRX_D(2), QRX_D(3), 3);
}

static uint32_t g_areaend(qrx_mos_t *m)
{
    uint32_t grp = QRX_A(1), ai = grp ? RD32(grp + 16) : 0, n, i, base, flags;
    if (!ai || !qrx_mos_valid(m, ai, 24))
        return (uint32_t)-1;
    n = RD16(ai + 16);
    base = RD32(ai);
    flags = RD32(ai + 8);
#if QRX_MOS_HAVE_GUI
    {
        struct RastPort *rp = host_rp(m, grp);
        if (rp && n) {
            struct AreaInfo hai, *oai = rp->AreaInfo;
            struct TmpRas tr, *otr = rp->TmpRas;
            ULONG w = rp->BitMap ? GetBitMapAttr(rp->BitMap, BMA_WIDTH) : 0;
            ULONG h = rp->BitMap ? GetBitMapAttr(rp->BitMap, BMA_HEIGHT) : 0;
            ULONG sz = RASSIZE(w, h);
            PLANEPTR ras = sz ? AllocVec(sz, MEMF_CHIP | MEMF_CLEAR) : NULL;
            UBYTE *vec = AllocVec((n + 2) * 5 * 2, MEMF_CLEAR);
            if (ras && vec) {
                InitArea(&hai, vec, (WORD)((n + 2) * 2));
                InitTmpRas(&tr, ras, sz);
                rp->AreaInfo = &hai;
                rp->TmpRas = &tr;
                for (i = 0; i < n; i++) {
                    WORD x = (WORD)RD16(base + i * 4), y = (WORD)RD16(base + i * 4 + 2);
                    uint8_t f = qrx_mos_rd8(m, flags + i);
                    if (f == 2 && i + 1 < n) {
                        AreaEllipse(rp, x, y, (WORD)RD16(base + (i + 1) * 4), (WORD)RD16(base + (i + 1) * 4 + 2));
                        i++;
                    } else if (f == 1)
                        AreaMove(rp, x, y);
                    else
                        AreaDraw(rp, x, y);
                }
                AreaEnd(rp);
                rp->AreaInfo = oai;
                rp->TmpRas = otr;
            }
            if (ras)
                FreeVec(ras);
            if (vec)
                FreeVec(vec);
        }
    }
#endif
    WR16(ai + 16, 0);
    WR32(ai + 4, base);
    WR32(ai + 12, flags);
    return 0;
}

/* OwnBlitter/DisownBlitter: no shared blitter to arbitrate */

/* AttemptLockLayerRom(A5 layer): layers are not shared with another task here, always TRUE */
static uint32_t g_attemptlocklayerrom(qrx_mos_t *m)
{
    (void)m;
    return 1;
}

/* --------------------------------------------------------------- tables */

/* NextObject(objectPtrPtr A0): the object of the current node of a list of
 * BOOPSI objects (their MinNode is in front of the object, 12 bytes before
 * it), and on to the next node; NULL at the list's end */
static uint32_t i_nextobject(qrx_mos_t *m)
{
    uint32_t pp = QRX_A(0), node, succ;
    if (!pp || !qrx_mos_valid(m, pp, 4))
        return 0;
    node = qrx_mos_rd32(m, pp);
    if (!node || !qrx_mos_valid(m, node, 12))
        return 0;
    succ = qrx_mos_rd32(m, node);
    if (!succ)
        return 0;
    qrx_mos_wr32(m, pp, succ);
    return node + 12;
}

/* ViewPortAddress(A0 window): Window.WScreen (46) + Screen.ViewPort (44) */
static uint32_t i_viewportaddress(qrx_mos_t *m)
{
    uint32_t w = QRX_A(0), s;
    if (!w || !qrx_mos_valid(m, w + 46, 4))
        return 0;
    s = qrx_mos_rd32(m, w + 46);
    return s ? s + 44 : 0;
}

/* ObtainGIRPort(gadgetinfo A0): the GadgetInfo's RastPort (the window's) for a gadget class to
 * draw in; ReleaseGIRPort(rp A0) has nothing to give back */
static uint32_t i_obtaingirport(qrx_mos_t *m)
{
    uint32_t gi = QRX_A(0);
    return gi && qrx_mos_valid(m, gi, 16) ? qrx_mos_rd32(m, gi + 12) : 0;
}

/* SetGadgetAttrsA(gadget A0, window A1, requester A2, tags A3) of an object that is not one of
 * QRXOS3's ReAction objects (those are answered in qrx_os3_bridge.c): SetAttrsA(gadget, tags) */
static uint32_t i_setgadgetattrs(qrx_mos_t *m)
{
    uint32_t a1 = QRX_A(1), r;
    if (!QRX_A(0))
        return 0;
    qrx_mos_setreg(m, QRX_MOS_EH_A(1), QRX_A(3));
    r = qrx_mos_boopsi_setattrs(m);
    qrx_mos_setreg(m, QRX_MOS_EH_A(1), a1);
    return r;
}

/* GetDefaultPubScreen(nameBuffer A0): the default public screen's name (MAXPUBSCREENNAME 139) */
static uint32_t i_getdefaultpubscreen(qrx_mos_t *m)
{
    char name[140] = "Workbench";
    uint32_t b = QRX_A(0), k;
#if QRX_MOS_HAVE_GUI
    if (libs_ok(m)) {
        UBYTE hn[140];
        hn[0] = 0;
        GetDefaultPubScreen(hn);
        if (hn[0])
            snprintf(name, sizeof(name), "%s", (const char *)hn);
    }
#endif
    if (b && qrx_mos_valid(m, b, 1))
        for (k = 0; k < sizeof(name) && qrx_mos_valid(m, b + k, 1); k++) {
            qrx_mos_wr8(m, b + k, (uint8_t)name[k]);
            if (!name[k])
                break;
        }
    return 0;
}

/* CurrentTime(ULONG *seconds A0, ULONG *micros A1): the system time (seconds since 1978) */
static uint32_t i_currenttime(qrx_mos_t *m)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    if (QRX_A(0))
        qrx_mos_wr32(m, QRX_A(0), (uint32_t)(tv.tv_sec - 252460800L));
    if (QRX_A(1))
        qrx_mos_wr32(m, QRX_A(1), (uint32_t)tv.tv_usec);
    return 0;
}

/* GetPrefs / GetDefPrefs(prefs A0, size D0): the defaults of AmigaOS 3's struct Preferences
 * (FontHeight 0, BaudRate 2, KeyRptSpeed 4, KeyRptDelay 12, DoubleClick 20, PointerTicks 108,
 * EnableCLI 124): programs read the mouse speed and the double-click time from there */
static uint32_t i_getprefs(qrx_mos_t *m)
{
    uint8_t p[232];
    uint32_t dst = QRX_A(0), n = QRX_D(0) < sizeof(p) ? QRX_D(0) : (uint32_t)sizeof(p), i;
    if (!dst || !n || !qrx_mos_valid(m, dst, n))
        return dst;
    memset(p, 0, sizeof(p));
    p[0] = 8;                                       /* TOPAZ_EIGHTY */
    p[2] = 9600 >> 8; p[3] = 9600 & 255;            /* BaudRate */
    p[8] = 0x00; p[9] = 0x00; p[10] = 0x9C; p[11] = 0x40;    /* KeyRptSpeed 0 s 40000 us */
    p[16] = 0x00; p[17] = 0x07; p[18] = 0xA1; p[19] = 0x20;  /* KeyRptDelay 0 s 500000 us */
    p[24] = 0x00; p[25] = 0x07; p[26] = 0xA1; p[27] = 0x20;  /* DoubleClick 0 s 500000 us */
    p[109] = 1;                                     /* PointerTicks */
    p[124] = 0x40;                                  /* EnableCLI (SCREEN_DRAG) */
    for (i = 0; i < n; i++)
        qrx_mos_wr8(m, dst + i, p[i]);
    return dst;
}

/* MakeScreen(A0 screen), RemakeDisplay(), RethinkDisplay(): the host's screens are always up to
 * date; a planar screen's picture is made again from its planes now (FireFront after LoadRGB32) */
static uint32_t i_rethinkdisplay(qrx_mos_t *m)
{
    qrx_mos_gui_planar(m);
    return 0;
}

/* MakeClass: the program's own BOOPSI classes; only sub classes of Reggae's multimedia.class
 * (qrx_mos_reggae.c), others are logged and get 0 as before */
static uint32_t i_makeclass(qrx_mos_t *m)
{
    char id[64] = "", sup[64] = "";
    uint32_t c = qrx_mos_reggae_makeclass(m);
    if (c)
        return c;
    if (QRX_A(0))
        qrx_mos_str(m, QRX_A(0), id, sizeof(id));
    if (QRX_A(1))
        qrx_mos_str(m, QRX_A(1), sup, sizeof(sup));
    qrx_mos_log(m, "MakeClass(\"%s\", super \"%s\" / 0x%08x): not supported", id, sup, QRX_A(2));
    return 0;
}

/* AddClass: the class stays private to the program (NewObject finds it by pointer) */
static uint32_t i_addclass(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

static uint32_t i_freeclass(qrx_mos_t *m)
{
    return qrx_mos_reggae_is_class(QRX_A(0)) ? 1u : 0u;
}

static const qrx_mos_func_t intuition_funcs[] = {
    { -558, "ObtainGIRPort", i_obtaingirport, 0 },
    { -564, "ReleaseGIRPort", any_nop, 0 },
    { -300, "ViewPortAddress", i_viewportaddress, 0 },
    { -270, "SetPointer", any_nop, 0 },       /* (the host's pointer stays) */
    { -60, "ClearPointer", any_nop, 0 },
    { -768, "AllocScreenBuffer", i_allocscreenbuffer, 0 },
    { -774, "FreeScreenBuffer", i_freescreenbuffer, 0 },
    { -780, "ChangeScreenBuffer", i_changescreenbuffer, 0 },
    { -66, "CloseScreen", i_closescreen, 0 },
    { -174, "OffGadget", i_offgadget, 0 },
    { -186, "OnGadget", i_ongadget, 0 },
    { -222, "RefreshGadgets", i_refreshgadgets, 0 },
    { -246, "ScreenToBack", i_screentoback, 0 },
    { -252, "ScreenToFront", i_screentofront, 0 },
    { -282, "ShowTitle", i_showtitle, 0 },
    { -816, "SetWindowPointerA", any_nop, 0 },
    { -432, "RefreshGList", i_refreshglist, 0 },
    { -438, "AddGList", i_addglist, 0 },
    { -444, "RemoveGList", i_removeglist, 0 },
    { -462, "ActivateGadget", i_activategadget, 0 },
    { -552, "PubScreenStatus", i_pubscreenstatus, 0 },
    { -414, "LockIBase", i_lockibase, 0 },
    { -420, "UnlockIBase", any_nop, 0 },
    { -378, "MakeScreen", i_rethinkdisplay, 0 },
    { -384, "RemakeDisplay", i_rethinkdisplay, 0 },
    { -390, "RethinkDisplay", i_rethinkdisplay, 0 },
    { -522, "LockPubScreenList", i_lockpubscreenlist, 0 },
    { -528, "UnlockPubScreenList", any_nop, 0 },
    { -54, "ClearMenuStrip", i_clearmenustrip, 0 },
    { -72, "CloseWindow", i_closewindow, 0 },
    { -84, "CurrentTime", i_currenttime, 0 },
    { -96, "DisplayBeep", i_displaybeep, 0 },
    { -126, "GetDefPrefs", i_getprefs, 0 },
    { -132, "GetPrefs", i_getprefs, 0 },
    { -144, "ItemAddress", i_itemaddress, 0 },
    { -150, "ModifyIDCMP", i_modifyidcmp, 0 },
    { -168, "MoveWindow", i_movewindow, 0 },
    { -180, "OffMenu", i_offmenu, 0 },
    { -192, "OnMenu", i_onmenu, 0 },
    { -198, "OpenScreen", i_openscreen, 0 },
    { -204, "OpenWindow", i_openwindow, 0 },
    { -264, "SetMenuStrip", i_setmenustrip, 0 },
    { -276, "SetWindowTitles", i_setwindowtitles, 0 },
    { -288, "SizeWindow", i_sizewindow, 0 },
    { -306, "WindowToBack", i_windowtoback, 0 },
    { -312, "WindowToFront", i_windowtofront, 0 },
    { -318, "WindowLimits", i_windowlimits, 0 },
    { -354, "BeginRefresh", i_beginrefresh, 0 },
    { -366, "EndRefresh", i_endrefresh, 0 },
    { -450, "ActivateWindow", i_activatewindow, 0 },
    { -456, "RefreshWindowFrame", i_refreshwindowframe, 0 },
    { -486, "ChangeWindowBox", i_changewindowbox, 0 },
    { -510, "LockPubScreen", i_lockpubscreen, 0 },
    { -474, "QueryOverscan", i_queryoverscan, 0 },
    { -582, "GetDefaultPubScreen", i_getdefaultpubscreen, 0 },
    { -516, "UnlockPubScreen", i_unlockpubscreen, 0 },
    { -588, "EasyRequestArgs", i_easyrequestargs, 0 },
    { -594, "BuildEasyRequestArgs", i_buildeasyrequestargs, 0 },
    { -600, "SysReqHandler", i_sysreqhandler, 0 },
    { -372, "FreeSysRequest", i_freesysrequest, 0 },
    { -216, "PrintIText", i_printitext, 0 },
    { -330, "IntuiTextLength", i_intuitextlength, 0 },
    { -114, "DrawImage", i_drawimage, 0 },
    { -42, "AddGadget", i_addgadget, 0 },
    { -348, "AutoRequest", i_autorequest, 0 },
    { -606, "OpenWindowTagList", i_openwindowtaglist, 0 },
    { -612, "OpenScreenTagList", i_openscreentaglist, 0 },
    { -768, "AllocScreenBuffer", i_allocscreenbuffer, 0 },
    { -774, "FreeScreenBuffer", i_freescreenbuffer, 0 },
    { -780, "ChangeScreenBuffer", i_changescreenbuffer, 0 },
    { -636, "NewObjectA", qrx_mos_boopsi_newobject, 0 },
    { -642, "DisposeObject", qrx_mos_boopsi_dispose, 0 },
    { -648, "SetAttrsA", qrx_mos_boopsi_setattrs, 0 },
    { -660, "SetGadgetAttrsA", i_setgadgetattrs, 0 },
    { -654, "GetAttr", qrx_mos_boopsi_getattr, 0 },
    { -666, "NextObject", i_nextobject, 0 },
    { -678, "MakeClass", i_makeclass, 0 },
    { -684, "AddClass", i_addclass, 0 },
    { -714, "FreeClass", i_freeclass, 0 },
    { -690, "GetScreenDrawInfo", i_getscreendrawinfo, 0 },
    { -696, "FreeScreenDrawInfo", i_freescreendrawinfo, 0 },
    { -936, "GetDrawInfoAttr", i_getdrawinfoattr, 0 },
    { -942, "WindowAction", i_windowaction, 0 },
    { -918, "GetSkinInfoAttrA", g_nop, 0 },          /* no skins: 0 */
    { -102, "DoubleClick", i_doubleclick, 0 },
    { -702, "ResetMenuStrip", i_resetmenustrip, 0 },
};

const qrx_mos_libdef_t qrx_mos_intuition_lib = {
    "intuition.library", 51, 30, 128, intuition_funcs,
    sizeof(intuition_funcs) / sizeof(intuition_funcs[0])
};

/* VBeamPos(): the beam's line on a PAL display (312 lines, 50 frames a second) from the clock;
 * BitSkim and others take it as a little randomness */
static uint32_t g_vbeampos(qrx_mos_t *m)
{
    struct timespec ts;
    (void)m;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)(ts.tv_nsec / 1000 % 20000) * 312u / 20000u);
}

/* AskFont(rp A1, textAttr A0): the RastPort's font as a TextAttr (name, YSize, Style, Flags);
 * the font's guest TextFont holds them (ln_Name +10, tf_YSize +20, tf_Style +22, tf_Flags +23) */
static uint32_t g_askfont(qrx_mos_t *m)
{
    uint32_t rp = QRX_A(1), ta = QRX_A(0), f;
    if (!ta)
        return 0;
    f = rp ? qrx_mos_rd32(m, rp + 52u) : 0;
    if (!f) {
        qrx_mos_wr32(m, ta, 0);
        qrx_mos_wr16(m, ta + 4u, 8);
        qrx_mos_wr8(m, ta + 6u, 0);
        qrx_mos_wr8(m, ta + 7u, 0);
        return 0;
    }
    qrx_mos_wr32(m, ta, qrx_mos_rd32(m, f + 10u));
    qrx_mos_wr16(m, ta + 4u, qrx_mos_rd16(m, f + 20u));
    qrx_mos_wr8(m, ta + 6u, qrx_mos_rd8(m, f + 22u));
    qrx_mos_wr8(m, ta + 7u, qrx_mos_rd8(m, f + 23u));
    return 0;
}

static const qrx_mos_func_t graphics_funcs[] = {
    { -30, "BltBitMap", g_bltbitmap, 0 },
    { -54, "TextLength", g_textlength, 0 },
    { -60, "Text", g_text, 0 },
    { -66, "SetFont", g_setfont, 0 },
    { -72, "OpenFont", g_openfont, 0 },
    { -474, "AskFont", g_askfont, 0 },
    { -78, "CloseFont", g_closefont, 0 },
    { -180, "DrawEllipse", g_drawellipse, 0 },
    { -228, "WaitBlit", g_nop, 0 },
    { -234, "SetRast", g_setrast, 0 },
    { -198, "InitRastPort", g_initrastport, 0 },
    { -240, "Move", g_move, 0 },
    { -246, "Draw", g_draw, 0 },
    { -270, "WaitTOF", g_waittof, 0 },
    { -384, "VBeamPos", g_vbeampos, 0 },
    { -222, "LoadView", g_nop, 0 },          /* the chips' own display is the program's copper list (QRXOS3) */
    { -306, "RectFill", g_rectfill, 0 },
    { -36, "BltTemplate", g_blttemplate, 0 },
    { -318, "ReadPixel", g_readpixel, 0 },
    { -768, "ReadPixelLine8", g_readpixelline8, 0 },
    { -774, "WritePixelLine8", g_writepixelline8, 0 },
    { -780, "ReadPixelArray8", g_readpixelarray8, 0 },
    { -786, "WritePixelArray8", g_writepixelarray8, 0 },
    { -324, "WritePixel", g_writepixel, 0 },
    { -336, "PolyDraw", g_polydraw, 0 },
    { -342, "SetAPen", g_setapen, 0 },
    { -348, "SetBPen", g_setbpen, 0 },
    { -354, "SetDrMd", g_setdrmd, 0 },
    { -858, "GetAPen", g_getapen, 0 },
    { -864, "GetBPen", g_getbpen, 0 },
    { -870, "GetDrMd", g_getdrmd, 0 },
    { -876, "GetOutlinePen", g_getolpen, 0 },
    { -396, "ScrollRaster", g_scrollraster, 0 },
    { -402, "WaitBOVP", g_waitbovp, 0 },
    /* the guest's layers are drawn through the bridge one call at a time: nothing to lock */
    { -432, "LockLayerRom", g_nop, 0 },
    { -438, "UnlockLayerRom", g_nop, 0 },
    { -654, "AttemptLockLayerRom", g_attemptlocklayerrom, 0 },
    { -468, "InitTmpRas", g_inittmpras, 0 },
    { -330, "Flood", g_flood, 0 },
    { -186, "AreaEllipse", g_areaellipse, 0 },
    { -252, "AreaMove", g_areamove, 0 },
    { -258, "AreaDraw", g_areadraw, 0 },
    { -264, "AreaEnd", g_areaend, 0 },
    { -282, "InitArea", g_initarea, 0 },
    { -456, "OwnBlitter", g_nop, 0 },
    { -462, "DisownBlitter", g_nop, 0 },
    { -1050, "BestModeIDA", g_bestmodeida, 0 },
    { -690, "TextExtent", g_textextent, 0 },
    { -810, "EraseRect", g_eraserect, 0 },
    { -840, "ObtainBestPenA", g_obtainbestpen, 0 },
    { -894, "SetABPenDrMd", g_setabpendrmd, 0 },
    { -948, "ReleasePen", g_releasepen, 0 },
    { -1008, "FindColor", g_findcolor, 0 },
    { -960, "GetBitMapAttr", g_getbitmapattr, 0 },
    { -1038, "SetRPAttrsA", g_setrpattrs, 0 },
    { -1044, "GetRPAttrsA", g_getrpattrs, 0 },
    { -1056, "WriteChunkyPixels", g_writechunkypixels, 0 },
    { -192, "LoadRGB4", g_loadrgb4, 0 },
    { -288, "SetRGB4", g_setrgb4, 0 },
    { -390, "InitBitMap", g_initbitmap, 0 },
    { -492, "AllocRaster", g_allocraster, 0 },
    { -498, "FreeRaster", g_freeraster, 0 },
    { -552, "ClipBlit", g_clipblit, 0 },
    { -606, "BltBitMapRastPort", g_bltbitmaprastport, 0 },
    { -636, "BltMaskBitMapRastPort", g_bltmaskbitmaprastport, 0 },
    { -792, "GetVPModeID", g_getvpmodeid, 0 },
    { -726, "FindDisplayInfo", g_finddisplayinfo, 0 },
    { -732, "NextDisplayInfo", g_nextdisplayinfo, 0 },
    { -756, "GetDisplayInfoData", g_getdisplayinfodata, 0 },
    { -798, "ModeNotAvailable", g_modenotavailable, 0 },
    { -852, "SetRGB32", g_setrgb32, 0 },
    { -882, "LoadRGB32", g_loadrgb32, 0 },
    { -900, "GetRGB32", g_getrgb32, 0 },
    { -582, "GetRGB4", g_getrgb4, 0 },
    { -300, "BltClear", g_bltclear, 0 },
    { -918, "AllocBitMap", g_allocbitmap, 0 },
    { -924, "FreeBitMap", g_freebitmap, 0 },
    { -954, "ObtainPen", g_obtainpen, 0 },
    { -978, "SetOutlinePen", g_setoutlinepen, 0 },
    { -984, "SetWriteMask", g_setwritemask, 0 },
    { -996, "SetRGB32CM", g_setrgb32cm, 0 },
    /* QRXOS3 (AmigaOS 3 programs) */
    { -504, "AndRectRegion", g_andrectregion, 0 },
    { -510, "OrRectRegion", g_orrectregion, 0 },
    { -516, "NewRegion", g_newregion, 0 },
    { -522, "ClearRectRegion", g_clearrectregion, 0 },
    { -558, "XorRectRegion", g_xorrectregion, 0 },
    { -528, "ClearRegion", g_clearregion, 0 },
    { -534, "DisposeRegion", g_disposeregion, 0 },
    { -612, "OrRegionRegion", g_orregionregion, 0 },
    { -624, "AndRegionRegion", g_andregionregion, 0 },
    { -678, "BitMapScale", g_bitmapscale, 0 },
    { -696, "TextFit", g_textfit, 0 },
    { -90, "SetSoftStyle", g_setsoftstyle, 0 },
    { -84, "AskSoftStyle", g_asksoftstyle, 0 },
};

static const qrx_mos_func_t layers_funcs[] = {
    { -36, "CreateUpfrontLayer", l_createupfrontlayer, 0 },
    { -42, "CreateBehindLayer", l_createbehindlayer, 0 },
    { -90, "DeleteLayer", l_deletelayer, 0 },
    { -96, "LockLayer", any_nop, 0 },
    { -102, "UnlockLayer", any_nop, 0 },
    { -120, "LockLayerInfo", any_nop, 0 },
    { -138, "UnlockLayerInfo", any_nop, 0 },
    { -144, "NewLayerInfo", l_newlayerinfo, 0 },
    { -150, "DisposeLayerInfo", l_disposelayerinfo, 0 },
    { -174, "InstallClipRegion", l_installclipregion, 0 },
    /* the host layers fill backgrounds themselves; the old hook is the default one */
    { -198, "InstallLayerHook", any_nop, 0 },
    { -204, "InstallLayerInfoHook", any_nop, 0 },   /* the old hook: none (LAYERS_BACKFILL) */
};

const qrx_mos_libdef_t qrx_mos_layers_lib = {
    "layers.library", 51, 1, 64, layers_funcs,
    sizeof(layers_funcs) / sizeof(layers_funcs[0])
};

const qrx_mos_libdef_t qrx_mos_graphics_lib = {
    "graphics.library", 51, 30, 256, graphics_funcs,
    sizeof(graphics_funcs) / sizeof(graphics_funcs[0])
};

static const qrx_mos_func_t cgx_funcs[] = {
    { -54, "IsCyberModeID", c_iscybermodeid, 0 },
    { -60, "BestCModeIDTagList", c_bestcmodeidtaglist, 0 },
    { -90, "ScalePixelArray", c_scalepixelarray, 0 },
    { -96, "GetCyberMapAttr", c_getcybermapattr, 0 },
    { -102, "GetCyberIDAttr", c_getcyberidattr, 0 },
    { -108, "ReadRGBPixel", c_readrgbpixel, 0 },
    { -114, "WriteRGBPixel", c_writergbpixel, 0 },
    { -120, "ReadPixelArray", c_readpixelarray, 0 },
    { -126, "WritePixelArray", c_writepixelarray, 0 },
    { -150, "FillPixelArray", c_fillpixelarray, 0 },
    { -168, "LockBitMapTagList", c_lockbitmap, 0 },
    { -174, "UnLockBitMap", c_unlockbitmap, 0 },
    { -180, "UnLockBitMapTagList", c_unlockbitmap, 0 },
    { -198, "WriteLUTPixelArray", c_writelutpixelarray, 0 },
    { -216, "WritePixelArrayAlpha", c_writepixelarrayalpha, 0 },
};

const qrx_mos_libdef_t qrx_mos_cybergraphics_lib = {
    "cybergraphics.library", 50, 22, 64, cgx_funcs,
    sizeof(cgx_funcs) / sizeof(cgx_funcs[0])
};

static const qrx_mos_func_t gadtools_funcs[] = {
    { -30, "CreateGadgetA", gt_creategadget, 0 },
    { -36, "FreeGadgets", gt_freegadgets, 0 },
    { -42, "GT_SetGadgetAttrsA", gt_setgadgetattrs, 0 },
    { -120, "DrawBevelBoxA", gt_drawbevelbox, 0 },
    { -174, "GT_GetGadgetAttrsA", gt_getgadgetattrs, 0 },
    { -48, "CreateMenusA", gt_createmenus, 0 },
    { -54, "FreeMenus", gt_freemenus, 0 },
    { -66, "LayoutMenusA", gt_layoutmenus, 0 },
    { -72, "GT_GetIMsg", gt_getimsg, 0 },
    { -78, "GT_ReplyIMsg", gt_replyimsg, 0 },
    { -84, "GT_RefreshWindow", gt_refreshwindow, 0 },
    { -90, "GT_BeginRefresh", gt_beginrefresh, 0 },
    { -96, "GT_EndRefresh", gt_endrefresh, 0 },
    { -114, "CreateContext", gt_createcontext, 0 },
    { -126, "GetVisualInfoA", gt_getvisualinfo, 0 },
    { -132, "FreeVisualInfo", gt_freevisualinfo, 0 },
};

const qrx_mos_libdef_t qrx_mos_gadtools_lib = {
    "gadtools.library", 50, 1, 64, gadtools_funcs,
    sizeof(gadtools_funcs) / sizeof(gadtools_funcs[0])
};

static const qrx_mos_func_t diskfont_funcs[] = {
    { -30, "OpenDiskFont", df_opendiskfont, 0 },
    { -36, "AvailFonts", df_availfonts, 0 },
};

const qrx_mos_libdef_t qrx_mos_diskfont_lib = {
    "diskfont.library", 51, 1, 64, diskfont_funcs,
    sizeof(diskfont_funcs) / sizeof(diskfont_funcs[0])
};

/* ------------------------------------------------------------ keymap.library
 * MapRawKey(event A0, buffer A1, length D1, keymap A2) and MapRawKeyUCS4
 * (V51, the same with 32-bit characters) on the host's keymap: the guest's
 * InputEvent (class 4, subclass 5, code 6, qualifier 8, the dead-key bytes
 * 10..13) becomes a host one.  AROS' keymaps give Latin-1 bytes, which the
 * UCS4 form widens. */
#ifdef __AROS__
#include <proto/keymap.h>
#include <devices/inputevent.h>
static int raw_map(qrx_mos_t *m, char *out, int room)
{
    struct InputEvent ie;
    uint32_t g = QRX_A(0);
    if (!g || !qrx_mos_valid(m, g, 14) || room <= 0)
        return 0;
    memset(&ie, 0, sizeof(ie));
    ie.ie_Class = qrx_mos_rd8(m, g + 4);
    ie.ie_SubClass = qrx_mos_rd8(m, g + 5);
    ie.ie_Code = qrx_mos_rd16(m, g + 6);
    ie.ie_Qualifier = qrx_mos_rd16(m, g + 8);
    ie.ie_position.ie_dead.ie_prev1DownCode = qrx_mos_rd8(m, g + 10);
    ie.ie_position.ie_dead.ie_prev1DownQual = qrx_mos_rd8(m, g + 11);
    ie.ie_position.ie_dead.ie_prev2DownCode = qrx_mos_rd8(m, g + 12);
    ie.ie_position.ie_dead.ie_prev2DownQual = qrx_mos_rd8(m, g + 13);
    if (!KeymapBase)
        KeymapBase = OpenLibrary((CONST_STRPTR)"keymap.library", 36);
    if (!KeymapBase)
        return 0;
    return (int)MapRawKey(&ie, (STRPTR)out, room, NULL);
}
#else
/* no host keymap: the US layout's printable keys (raw codes 0x00-0x3F) */
static int raw_map(qrx_mos_t *m, char *out, int room)
{
    static const char lower[] = "`1234567890-=\\ 0qwertyuiop[] 123asdfghjkl;'  456 zxcvbnm,./ .789";
    static const char upper[] = "~!@#$%^&*()_+| 0QWERTYUIOP{} 123ASDFGHJKL:\"  456 ZXCVBNM<>? .789";
    uint32_t g = QRX_A(0);
    unsigned code, qual;
    if (!g || !qrx_mos_valid(m, g, 10) || room <= 0 || qrx_mos_rd8(m, g + 4) != 1)
        return 0;
    code = qrx_mos_rd16(m, g + 6);
    qual = qrx_mos_rd16(m, g + 8);
    if (code & 0x80)
        return 0;                       /* key up */
    if (code == 0x40) { out[0] = ' '; return 1; }
    if (code == 0x44 || code == 0x43) { out[0] = '\r'; return 1; }
    if (code == 0x41) { out[0] = 8; return 1; }
    if (code == 0x42) { out[0] = 9; return 1; }
    if (code == 0x45) { out[0] = 27; return 1; }
    if (code >= 0x40)
        return 0;
    out[0] = (qual & 3) ? upper[code] : lower[code];
    return out[0] != ' ' ? 1 : 0;
}
#endif

static uint32_t k_maprawkey(qrx_mos_t *m)
{
    char buf[64];
    int n = raw_map(m, buf, (int)(QRX_D(1) < sizeof(buf) ? QRX_D(1) : sizeof(buf)));
    if (n > 0 && qrx_mos_valid(m, QRX_A(1), (uint32_t)n))
        memcpy(m->mem + QRX_A(1), buf, (size_t)n);
    return (uint32_t)(int32_t)n;
}

static uint32_t k_maprawkeyucs4(qrx_mos_t *m)
{
    char buf[64];
    int k, n = raw_map(m, buf, (int)(QRX_D(1) < sizeof(buf) ? QRX_D(1) : sizeof(buf)));
    if (n > 0 && qrx_mos_valid(m, QRX_A(1), 4u * (uint32_t)n))
        for (k = 0; k < n; k++)
            qrx_mos_wr32(m, QRX_A(1) + 4u * (uint32_t)k, (uint8_t)buf[k]);
    return (uint32_t)(int32_t)n;
}

/* MapANSI(string A0, count D0, buffer A1, length D1, keyMap A2): for each character the raw key
 * and qualifier (byte pairs, dead keys first) that type it; D0 = pairs, 0 none, -1 no room */
static uint32_t k_mapansi(qrx_mos_t *m)
{
    uint32_t str = QRX_A(0), cnt = QRX_D(0), buf = QRX_A(1), len = QRX_D(1);
    if (!cnt || !qrx_mos_valid(m, str, cnt) || !buf || !qrx_mos_valid(m, buf, len))
        return 0;
#ifdef __AROS__
    if (!KeymapBase)
        KeymapBase = OpenLibrary((CONST_STRPTR)"keymap.library", 36);
    if (!KeymapBase)
        return 0;
    return (uint32_t)(int32_t)MapANSI((CONST_STRPTR)(m->mem + str), (LONG)cnt, (STRPTR)(m->mem + buf),
                                      (LONG)len, NULL);
#else
    {
        static const char lower[] = "`1234567890-=\\ 0qwertyuiop[] 123asdfghjkl;'  456 zxcvbnm,./ .789";
        static const char upper[] = "~!@#$%^&*()_+| 0QWERTYUIOP{} 123ASDFGHJKL:\"  456 ZXCVBNM<>? .789";
        uint32_t i, n = 0;
        for (i = 0; i < cnt; i++) {
            char c = (char)qrx_mos_rd8(m, str + i);
            int code = -1, qual = 0, k;
            if (c == ' ') code = 0x40;
            else if (c == '\r' || c == '\n') code = 0x44;
            else if (c == 9) code = 0x42;
            else if (c == 8) code = 0x41;
            else if (c == 27) code = 0x45;
            for (k = 0; code < 0 && k < 0x40; k++) {
                if (lower[k] == c && c != ' ' && !(c >= '0' && c <= '9' && k > 0x0a))
                    code = k;
                else if (upper[k] == c && c != ' ' && !(c >= '0' && c <= '9' && k > 0x0a))
                    code = k, qual = 1;   /* IEQUALIFIER_LSHIFT */
            }
            if (code < 0)
                return 0;
            if (2 * n + 2 > len)
                return (uint32_t)-1;
            qrx_mos_wr8(m, buf + 2 * n, (uint8_t)code);
            qrx_mos_wr8(m, buf + 2 * n + 1, (uint8_t)qual);
            n++;
        }
        return n;
    }
#endif
}

/* AskKeyMapDefault(): a KeyMap of eight NULL tables (the keys go through MapRawKey/MapANSI on
 * the host's keymap); GetKeyMapCodePage(keymap A0): "ISO-8859-1", the code page of AROS'
 * keymaps. codesets.library for MorphOS asks both while it starts. */
static qrx_mos_t *km_m;
static uint32_t km_default, km_codepage;
static void km_init(qrx_mos_t *m)
{
    if (km_m == m && km_default)
        return;
    km_m = m;
    km_default = qrx_mos_perm(m, 32, 4);
    km_codepage = qrx_mos_perm_str(m, "ISO-8859-1");
}

static uint32_t k_askkeymapdefault(qrx_mos_t *m)
{
    km_init(m);
    return km_default;
}

static uint32_t k_getkeymapcodepage(qrx_mos_t *m)
{
    km_init(m);
    return km_codepage;
}

/* ToUCS4(character A0, keymap A1): the keymaps' code page is ISO-8859-1, so the byte itself */
static uint32_t k_toucs4(qrx_mos_t *m)
{
    return QRX_A(0) & 0xFFu;
}

static const qrx_mos_func_t keymap_funcs[] = {
    { -36, "AskKeyMapDefault", k_askkeymapdefault, 0 },
    { -42, "MapRawKey", k_maprawkey, 0 },
    { -48, "MapANSI", k_mapansi, 0 },
    { -54, "MapRawKeyUCS4", k_maprawkeyucs4, 0 },
    { -72, "ToUCS4", k_toucs4, 0 },
    { -78, "GetKeyMapCodePage", k_getkeymapcodepage, 0 },
    { -84, "", 0, 0 },
};

const qrx_mos_libdef_t qrx_mos_keymap_lib = {
    "keymap.library", 51, 10, 256, keymap_funcs, sizeof(keymap_funcs) / sizeof(keymap_funcs[0])
};

/* ------------------------------------------------------------ input.device */

/* input.device's commands from a program that feeds input (asynergyc: the keyboard and mouse of a
 * Synergy server; commodities that type text): IND_WRITEEVENT and IND_ADDEVENT put the guest's
 * InputEvents into AROS' input.device, so they reach whatever window is active in QRX OS One, the
 * program's own as well as native ones.  struct InputEvent (68k): ie_NextEvent 0, ie_Class 4,
 * ie_SubClass 5, ie_Code 6, ie_Qualifier 8, ie_X/ie_EventAddress 10, ie_Y 12, ie_TimeStamp 14.
 * IECLASS_NEWPOINTERPOS with IESUBCLASS_PIXEL points at an IEPointerPixel (screen 0, X 4, Y 6).
 * Handlers (IND_ADDHANDLER) are kept for QRXOS3 (qrx_os3.c, keyboard_run); the settings are accepted. */
#ifdef __AROS__
#include <devices/input.h>
#include <devices/inputevent.h>

static void input_write(qrx_mos_t *m, uint32_t ev, int chain)
{
    static struct MsgPort *port;
    static struct IOStdReq *req;
    static int tried;
    int guard = 0;
    if (!tried) {
        tried = 1;
        if ((port = CreateMsgPort()) != NULL &&
            (req = (struct IOStdReq *)CreateIORequest(port, sizeof(*req))) != NULL &&
            OpenDevice((CONST_STRPTR)"input.device", 0, (struct IORequest *)req, 0) != 0) {
            DeleteIORequest((struct IORequest *)req);
            req = NULL;
        }
        if (!req)
            qrx_mos_log(m, "input.device: AROS' input.device does not open, events are dropped");
    }
    while (req && ev && guard++ < 64 && qrx_mos_valid(m, ev, 22)) {
        struct InputEvent ie;
        struct IEPointerPixel pp;
        memset(&ie, 0, sizeof(ie));
        ie.ie_Class = qrx_mos_rd8(m, ev + 4);
        ie.ie_SubClass = qrx_mos_rd8(m, ev + 5);
        ie.ie_Code = qrx_mos_rd16(m, ev + 6);
        ie.ie_Qualifier = qrx_mos_rd16(m, ev + 8);
        if (ie.ie_Class == IECLASS_NEWPOINTERPOS && ie.ie_SubClass == IESUBCLASS_PIXEL) {
            uint32_t gp = qrx_mos_rd32(m, ev + 10);
            if (!gp || !qrx_mos_valid(m, gp, 8))
                goto next;
            pp.iepp_Screen = host_scr(m, qrx_mos_rd32(m, gp));
            if (!pp.iepp_Screen && libs_ok(m))
                pp.iepp_Screen = IntuitionBase->FirstScreen;
            pp.iepp_Position.X = (WORD)qrx_mos_rd16(m, gp + 4);
            pp.iepp_Position.Y = (WORD)qrx_mos_rd16(m, gp + 6);
            ie.ie_EventAddress = &pp;
        } else if (ie.ie_Class == IECLASS_NEWPOINTERPOS) {
            goto next;          /* tablets: not here */
        } else {
            ie.ie_X = (WORD)qrx_mos_rd16(m, ev + 10);
            ie.ie_Y = (WORD)qrx_mos_rd16(m, ev + 12);
        }
        if (m->trace || qrx_mos_env_on("QRX_INPUT_LOG"))
            qrx_mos_log(m, "input.device: event class %u sub %u code %04x qual %04x x %d y %d", ie.ie_Class,
                        ie.ie_SubClass, ie.ie_Code, ie.ie_Qualifier, ie.ie_X, ie.ie_Y);
        req->io_Command = IND_WRITEEVENT;
        req->io_Data = &ie;
        req->io_Length = sizeof(ie);
        req->io_Flags = 0;
        DoIO((struct IORequest *)req);
        if (libs_ok(m)) {
            /* where the pointer is now, for a program that reads IntuitionBase's MouseX/MouseY
             * (asynergyc checks where a relative move landed) */
            uint32_t gib = qrx_mos_find_lib(m, "intuition.library", 0);
            struct Screen *hs;
            if (gib && qrx_mos_valid(m, gib, 72)) {
                qrx_mos_wr16(m, gib + 68, (uint16_t)IntuitionBase->MouseY);
                qrx_mos_wr16(m, gib + 70, (uint16_t)IntuitionBase->MouseX);
            }
            for (hs = IntuitionBase->FirstScreen; hs; hs = hs->NextScreen) {
                gobj_t *o = find_host(m, K_SCR, hs);   /* Screen.MouseY 16, MouseX 18 */
                if (o) {
                    qrx_mos_wr16(m, o->guest + 16, (uint16_t)hs->MouseY);
                    qrx_mos_wr16(m, o->guest + 18, (uint16_t)hs->MouseX);
                }
            }
        }
next:
        if (!chain)
            break;
        ev = qrx_mos_rd32(m, ev);
    }
}
#else
static void input_write(qrx_mos_t *m, uint32_t ev, int chain)
{
    int guard = 0;
    while (ev && guard++ < 64 && qrx_mos_valid(m, ev, 22)) {
        if (m->trace || qrx_mos_env_on("QRX_INPUT_LOG"))
            qrx_mos_log(m, "input.device: event class %u sub %u code %04x qual %04x x %d y %d",
                        qrx_mos_rd8(m, ev + 4), qrx_mos_rd8(m, ev + 5), qrx_mos_rd16(m, ev + 6),
                        qrx_mos_rd16(m, ev + 8), (int16_t)qrx_mos_rd16(m, ev + 10),
                        (int16_t)qrx_mos_rd16(m, ev + 12));
        if (!chain)
            break;
        ev = qrx_mos_rd32(m, ev);
    }
}
#endif

int qrx_mos_inputdev_io(qrx_mos_t *m, uint32_t io)
{
    uint16_t cmd = qrx_mos_rd16(m, io + 28);
    if (m->trace)
        qrx_mos_log(m, "input.device: command %u, data %08x", cmd, qrx_mos_rd32(m, io + 40));
    qrx_mos_wr8(m, io + 31, 0);
    switch (cmd) {
    case 11:            /* IND_WRITEEVENT: one event */
        input_write(m, qrx_mos_rd32(m, io + 40), 0);
        return 1;
    case 24:            /* IND_ADDEVENT (V50): a chain, timestamps filled in */
        input_write(m, qrx_mos_rd32(m, io + 40), 1);
        return 1;
    case 9: {           /* IND_ADDHANDLER: by its priority (ln_Pri) */
        uint32_t is = qrx_mos_rd32(m, io + 40), i, k;
        if (!is || !qrx_mos_valid(m, is, 22) || m->n_in_handlers >= 8)
            return 1;
        for (i = 0; i < m->n_in_handlers && (int8_t)qrx_mos_rd8(m, m->in_handler[i] + 9) >= (int8_t)qrx_mos_rd8(m, is + 9); i++)
            ;
        for (k = m->n_in_handlers; k > i; k--)
            m->in_handler[k] = m->in_handler[k - 1];
        m->in_handler[i] = is;
        m->n_in_handlers++;
        return 1;
    }
    case 10: {          /* IND_REMHANDLER */
        uint32_t is = qrx_mos_rd32(m, io + 40), i, k;
        for (i = 0; i < m->n_in_handlers; i++)
            if (m->in_handler[i] == is) {
                for (k = i; k + 1 < m->n_in_handlers; k++)
                    m->in_handler[k] = m->in_handler[k + 1];
                m->n_in_handlers--;
                break;
            }
        return 1;
    }
    case 12: case 13: case 14: case 15: case 16:
        return 1;       /* settings */
    }
    return 0;
}
