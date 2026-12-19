/*
 * QRXMorphOS: MUI (muimaster.library) and BOOPSI objects on Zune.
 *
 * A MorphOS MUI program gets proxy objects in guest memory.  Each proxy has
 * the usual BOOPSI header in front of it (MinNode, then the class at
 * obj[-4]); the class is a guest IClass whose dispatcher hook is an
 * EmulLibEntry trap pointing into the reserved address window.  So when the
 * guest runs DoMethod() - which on MorphOS is CallHookPkt() on OCLASS(obj),
 * or a call of h_Entry through EmulCallDirect68k - QRXMorphOS takes the
 * message, translates it and sends it to the Zune object behind the proxy.
 *
 * Translation is driven by qrx_mos_mui_tab.h (generated from AROS' mui.h by
 * gen_mos_mui.py): every attribute is a number, a string, an object, a
 * string array, a hook or an opaque pointer.  Strings and byte data are
 * passed in place (guest memory is host memory, both big endian); objects
 * become proxies or Zune objects; string arrays and hooks get host copies
 * that live as long as the program.
 *
 * Signals: MUIM_Application_NewInput returns host signals; the guest gets a
 * guest signal bit for its application instead and Wait()s for it, which
 * makes the host wait for the Zune signals (qrx_mos_gui_wait).
 *
 * This needs an AROS 64 with the big-endian STACKED fix (see
 * docs/QRXMORPHOS.md); without it Zune itself cannot run.
 */
#include "qrx_mos.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define RD16(a) qrx_mos_rd16(m, (a))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define MEMF_CLEAR (1u << 16)

enum { MT_UINT = 0, MT_SINT, MT_STR, MT_OBJ, MT_STRARR, MT_HOOK, MT_PTR, MT_MIXED };
#include "qrx_mos_mui_tab.h"

#define DISPATCH_PC QRX_MOS_MAGIC_LIB(QRX_MOS_BOOPSI_LIB, 0)

/* Listtree.mcc (AROS mui/Listtree_mcc.h; not in libraries/mui.h) */
#define LT_A_Active 0x80020020u
#define LT_A_ConstructHook 0x80020016u
#define LT_A_DestructHook 0x80020017u
#define LT_A_DisplayHook 0x80020018u
#define LT_A_SortHook 0x80020010u
#define LT_A_Format 0x80020014u
#define LT_M_FindName 0x8002003Cu
#define LT_M_GetEntry 0x8002002Bu
#define LT_M_GetNr 0x8002000Eu
#define LT_M_Remove 0x80020012u
#define LT_M_Insert 0x80020011u
#define LT_M_Rename 0x8002000Cu
#define LT_M_Open 0x8002001Eu
#define LT_M_Close 0x8002001Fu
/* NListtree.mcc (AmiScord's channel tree): its nodes have the 32-bit layout of Listtree's
 * (MinNode, tn_Name 8, tn_Flags 12, tn_User 14), so they get the same mirrors */
/* NList.mcc (mui/NList_mcc.h): the classic hooks take List's arguments (MUIA_List_*), and
 * InsertSingle/Insert/GetEntry List's messages (Insert with flags after Pos) */
#define NL_A_CompareHook 0x9d510050u
#define NL_A_ConstructHook 0x9d510051u
#define NL_A_DestructHook 0x9d510052u
#define NL_A_DisplayHook 0x9d510053u
#define NL_A_CompareHook2 0x9d5100fbu   /* the ...Hook2 forms: A1 a struct NList_...Message */
#define NL_A_ConstructHook2 0x9d5100fcu
#define NL_A_DestructHook2 0x9d5100fdu
#define NL_A_DisplayHook2 0x9d5100feu
#define NL_A_Format 0x9d510058u
#define NL_M_GetEntry 0x9d510074u
#define NL_M_Insert 0x9d510075u
#define NL_M_InsertSingle 0x9d510076u
#define NL_M_Construct 0x9d5100a1u    /* Entry, Pool: returns the entry to keep */
#define NL_M_Display 0x9d5100a4u      /* Entry, EntryPos, Strings, Preparses */
#define NLT_M_Display 0xfec81122u     /* TreeNode, EntryPos, Array, Preparse */
#define NLT_A_Active 0xfec81201u
#define NLT_A_ActiveList 0xfec81202u
#define NLT_A_CloseHook 0xfec81203u
#define NLT_A_ConstructHook 0xfec81204u
#define NLT_A_DestructHook 0xfec81205u
#define NLT_A_DisplayHook 0xfec81206u
#define NLT_A_Format 0xfec8120bu
#define NLT_A_OpenHook 0xfec8120cu
#define NLT_A_CompareHook 0xfec8120eu
#define NLT_A_FindNameHook 0xfec81212u
#define NLT_A_MultiTestHook 0xfec81214u
#define NLT_A_CopyToClipHook 0xfec81217u
#define NLT_A_DropTarget 0xfec81219u
#define NLT_A_FindUserDataHook 0xfec8121bu
#define NLT_M_Open 0xfec81101u
#define NLT_M_Close 0xfec81102u
#define NLT_M_Insert 0xfec81103u
#define NLT_M_Remove 0xfec81104u
#define NLT_M_Exchange 0xfec81105u
#define NLT_M_Move 0xfec81106u
#define NLT_M_Rename 0xfec81107u
#define NLT_M_FindName 0xfec81108u
#define NLT_M_GetEntry 0xfec81109u
#define NLT_M_GetNr 0xfec8110au
#define NLT_M_Sort 0xfec8110bu
#define NLT_M_Redraw 0xfec8110du
#define NLT_M_NextSelected 0xfec81110u
#define NLT_M_Select 0xfec81112u
#define NLT_M_Active 0xfec81115u
#define NLT_M_PrevSelected 0xfec81118u
#define NLT_M_FindUserData 0xfec8111au
#define NLT_M_Clear 0xfec8111bu

static int __attribute__((unused)) attr_kind(uint32_t id)
{
    int lo = 0, hi = (int)(sizeof(qrx_mos_mui_attrs) / sizeof(qrx_mos_mui_attrs[0])) - 1;
    switch (id) {
    case LT_A_ConstructHook: case LT_A_DestructHook: case LT_A_DisplayHook: case LT_A_SortHook:
    case NLT_A_CloseHook: case NLT_A_ConstructHook: case NLT_A_DestructHook: case NLT_A_DisplayHook:
    case NLT_A_OpenHook: case NLT_A_CompareHook: case NLT_A_FindNameHook: case NLT_A_MultiTestHook:
    case NLT_A_CopyToClipHook: case NLT_A_FindUserDataHook:
    case NL_A_CompareHook: case NL_A_ConstructHook: case NL_A_DestructHook: case NL_A_DisplayHook:
    case NL_A_CompareHook2: case NL_A_ConstructHook2: case NL_A_DestructHook2: case NL_A_DisplayHook2:
        return MT_HOOK;
    case LT_A_Format: case NLT_A_Format: case NL_A_Format:
        return MT_STR;
    }
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (qrx_mos_mui_attrs[mid].id == id)
            return qrx_mos_mui_attrs[mid].kind;
        if (qrx_mos_mui_attrs[mid].id < id)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}

#ifdef __AROS__

#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/muimaster.h>
#include <proto/utility.h>
#include <libraries/mui.h>
#include <intuition/classusr.h>
#include <aros/asmcall.h>
#include <proto/alib.h>
#include <dos/dos.h>

#define G(p) ((p) ? (void *)(m->mem + (p)) : NULL)

#ifndef MADF_SETUP
#define MADF_SETUP (1 << 28)   /* Zune: between MUIM_Setup and MUIM_Cleanup (area.h, private) */
#endif

struct Library *MUIMasterBase;
extern struct IntuitionBase *IntuitionBase;   /* qrx_mos_gui.c, opened on demand */

typedef struct {
    uint32_t guest;   /* proxy (guest object pointer) */
    Object *host;
} mobj_t;

typedef struct {
    Object *app;
    uint32_t guest_bit;   /* signal number in the guest task */
    ULONG host_mask;      /* what NewInput asked to wait for */
    ULONG received;       /* host signals that arrived since */
} mapp_t;

struct ghook {
    struct Hook hook;
    qrx_mos_t *m;
    uint32_t guest;       /* guest struct Hook */
    int callhook;         /* MUIM_CallHook style: msg is an argument array */
    uint32_t attr;        /* the attribute it was given with (MUIA_List_DisplayHook...), or 0 */
    uint32_t pool;        /* Construct/DestructHook: the guest pool the program allocates entries from */
};

#define MAX_MOBJ 4096
#define MAX_MAPP 8
#define MAX_KEEP 1024

/* A custom class of the program (MUI_CreateCustomClass): a Zune class on
 * the host whose dispatcher calls the guest's, and a guest IClass whose
 * dispatcher is the guest's own.  cl_Super of the guest class is either the
 * guest class of a custom super class, or "super_proxy", a guest IClass whose
 * dispatcher comes back here (DoSuperMethod -> the Zune super class). */
typedef struct {
    struct MUI_CustomClass *host;
    uint32_t guest_mcc;         /* struct MUI_CustomClass */
    uint32_t guest_cls;         /* struct IClass */
    uint32_t super_proxy;       /* 0 when the super class is a guest one */
    uint32_t inst_offset, inst_size;   /* the guest instance data */
    int process;                /* a sub class of Process.mui (run here, see proc_t) */
} gcls_t;

/* Process.mui: Zune runs MUIM_Process_Process on an AROS task of its own, where the guest's
 * code cannot run (it runs only on the interpreter's task).  So a Process object is a Zune
 * Semaphore object and this record; MUIM_Process_Launch starts an emulated task that enters
 * the guest dispatcher of the source object's class with MUIM_Process_Process(&kill, proc)
 * (qrx_mos_mui_process_entry), Kill sets kill, sends CTRL-C and waits, Signal signals. */
typedef struct {
    Object *o;                  /* the host object, 0: slot free */
    uint32_t gobj;              /* its guest proxy */
    uint32_t src, srccls;       /* MUIA_Process_SourceObject / SourceClass (guest) */
    uint32_t name, pri, stack;
    uint32_t kill, msg;         /* guest: the kill word, the MUIM_Process_Process message */
    uint32_t task;              /* the running task's Process, 0: none */
    int killing;
    uint64_t kill_until;        /* 0: wait as long as it takes */
} proc_t;
#define MAX_PROC 32

/* a message Zune sent to a custom class, while the guest dispatcher has it */
typedef struct {
    uint32_t gmsg;
    Msg hmsg;
    int super_called;
} pend_t;

#define MAX_GCLS 256   /* Odyssey (OS4) makes more than 64 custom classes */
#define MAX_PEND 48
#define MAX_TMP 512
#define MAX_EHN 64
#define MAX_MRI 16
#define MAX_CLIP 32
/* notify and area data in front of a custom object's instance data */
#define AREA_RESERVE 128u

typedef struct {
    mobj_t obj[MAX_MOBJ];
    mapp_t app[MAX_MAPP];
    void *keep[MAX_KEEP];       /* host copies that live as long as the program */
    uint32_t nkeep;
    uint32_t class_proxy;       /* the one guest IClass of all proxies */
    uint32_t gate;              /* EmulLibEntry trap into qrx_mos_boopsi_dispatch */
    int warned;
    gcls_t cls[MAX_GCLS];
    int ncls;                   /* the slots in use lie below this */
    pend_t pend[MAX_PEND];
    int npend;
    uint32_t tmp[MAX_TMP];      /* guest copies freed after a dispatch */
    int ntmp;
    struct { uint32_t guest; struct MUI_EventHandlerNode *host; } ehn[MAX_EHN];
    struct { uint32_t guest; struct MUI_RenderInfo *host; } mri[MAX_MRI];
    struct { uint32_t guest; APTR host; } clip[MAX_CLIP];
    uint32_t gi;                /* struct MUI_GlobalInfo of the guest */
    proc_t proc[MAX_PROC];
    struct { void *host; uint32_t guest, name; } ltn[4096];   /* Listtree nodes and their mirrors */
    int nltn;
    struct MUI_CustomClass *ltcls;   /* Listtree.mcc for the program (lt_class) */
    struct MUI_CustomClass *pianocls; /* Piano.mcc (piano_class) */
    uint32_t proc_stub;         /* EmulLibEntry of the process tasks: into qrx_mos_mui_process_entry */
} mui_t;

static qrx_mos_t *cur_m;        /* for the host dispatcher of custom classes */

static mui_t *state(qrx_mos_t *m)
{
    if (!m->mui) {
        mui_t *s = (mui_t *)calloc(1, sizeof(mui_t));
        uint32_t cls, gate;
        if (!s)
            return NULL;
        m->mui = s;
        cur_m = m;
        /* struct IClass: cl_Dispatcher (struct Hook) first */
        cls = qrx_mos_alloc(m, 64, MEMF_CLEAR);
        gate = qrx_mos_alloc(m, 16, MEMF_CLEAR);
        WR16(gate, 0xFF00);                /* TRAP_LIB */
        WR32(gate + 4, DISPATCH_PC);
        WR32(cls + 8, gate);               /* h_Entry */
        WR32(cls + 12, DISPATCH_PC);       /* h_SubEntry */
        s->class_proxy = cls;
        s->gate = gate;
    }
    return (mui_t *)m->mui;
}

static int libs(qrx_mos_t *m)
{
    static int tried;
    if (!tried) {
        tried = 1;
        /* SetAttrsA, GetAttr, NewObjectA... go through IntuitionBase: a MUI
         * program may never touch the window layer that opens it */
        if (!IntuitionBase)
            IntuitionBase = (struct IntuitionBase *)OpenLibrary((CONST_STRPTR)"intuition.library", 39);
        MUIMasterBase = OpenLibrary((CONST_STRPTR)"muimaster.library", 19);
        if (!MUIMasterBase)
            qrx_mos_log(m, "muimaster.library (Zune) is not installed: no MUI");
    }
    return MUIMasterBase != NULL && IntuitionBase != NULL;
}

static void *keep(qrx_mos_t *m, size_t size)
{
    mui_t *s = state(m);
    void *p;
    if (!s || s->nkeep >= MAX_KEEP)
        return NULL;
    p = calloc(1, size);
    if (p)
        s->keep[s->nkeep++] = p;
    return p;
}

static Object *host_obj(qrx_mos_t *m, uint32_t g)
{
    mui_t *s = (mui_t *)m->mui;
    uint32_t i;
    if (!s || !g)
        return NULL;
    for (i = 0; i < MAX_MOBJ; i++)
        if (s->obj[i].guest == g)
            return s->obj[i].host;
    return NULL;
}

static gcls_t *cls_of_host(qrx_mos_t *m, struct IClass *cl)
{
    mui_t *s = (mui_t *)m->mui;
    int i;
    for (i = 0; s && cl && i < s->ncls; i++)
        if (s->cls[i].host && s->cls[i].host->mcc_Class == cl)
            return &s->cls[i];
    return NULL;
}

static gcls_t *cls_of_guest(qrx_mos_t *m, uint32_t gcl)
{
    mui_t *s = (mui_t *)m->mui;
    int i;
    for (i = 0; s && gcl && i < s->ncls; i++)
        if (s->cls[i].host && s->cls[i].guest_cls == gcl)
            return &s->cls[i];
    return NULL;
}

static gcls_t *cls_of_super_proxy(qrx_mos_t *m, uint32_t gcl)
{
    mui_t *s = (mui_t *)m->mui;
    int i;
    for (i = 0; s && gcl && i < s->ncls; i++)
        if (s->cls[i].host && s->cls[i].super_proxy == gcl)
            return &s->cls[i];
    return NULL;
}

static uint32_t proxy(qrx_mos_t *m, Object *h)
{
    mui_t *s = state(m);
    /* MinNode and class (12), then MUI_NotifyData and MUI_AreaData (68), which
     * sync_area mirrors for every object the guest calls (_app(obj), _mleft(obj)...) */
    uint32_t i, free_i = MAX_MOBJ, b, size = 12 + 68, gcl;
    gcls_t *c;
    if (!s || !h)
        return 0;
    for (i = 0; i < MAX_MOBJ; i++) {
        if (s->obj[i].host == h)
            return s->obj[i].guest;
        if (!s->obj[i].host && free_i == MAX_MOBJ)
            free_i = i;
    }
    if (free_i == MAX_MOBJ)
        return 0;
    gcl = s->class_proxy;
    if ((c = cls_of_host(m, OCLASS(h))) != NULL) {
        /* an object of a custom class: room for the notify and area data
         * the guest reads (_mleft(obj)...) and for its instance data */
        if (12 + c->inst_offset + c->inst_size > size)
            size = 12 + c->inst_offset + c->inst_size;
        gcl = c->guest_cls;
    }
    b = qrx_mos_alloc(m, size, MEMF_CLEAR);   /* MinNode, class, then the object */
    if (!b)
        return 0;
    WR32(b + 8, gcl);
    if (s->gi)   /* mnd_GlobalInfo: one per application, so _app(obj) works before the
                  * object was called after its MUIM_ConnectParent (added at run time) */
        WR32(b + 12, s->gi);
    s->obj[free_i].guest = b + 12;
    s->obj[free_i].host = h;
    return b + 12;
}

static void forget(qrx_mos_t *m, Object *h)
{
    mui_t *s = (mui_t *)m->mui;
    uint32_t i;
    if (!s)
        return;
    for (i = 0; i < MAX_MOBJ; i++) {
        if (s->obj[i].host == h) {
            qrx_mos_dealloc(m, s->obj[i].guest - 12);
            s->obj[i].guest = 0;
            s->obj[i].host = NULL;
        }
    }
}

/* the guest's struct MUI_GlobalInfo (mgi_ApplicationObject at +4), made with the first
 * application and set as mnd_GlobalInfo in every object mirror that has none yet */
static void gi_fill(qrx_mos_t *m, Object *app)
{
    mui_t *s = (mui_t *)m->mui;
    uint32_t i;
    if (!s)
        return;
    if (!s->gi) {
        if (!(s->gi = qrx_mos_alloc(m, 32, MEMF_CLEAR)))
            return;
        WR32(s->gi + 4, proxy(m, app));
    }
    for (i = 0; i < MAX_MOBJ; i++)
        if (s->obj[i].host && !RD32(s->obj[i].guest))
            WR32(s->obj[i].guest, s->gi);
}

/* an application object: the guest signal bit its Wait() gets for the Zune signals */
static mapp_t *register_app(qrx_mos_t *m, Object *o)
{
    mui_t *s = state(m);
    uint32_t i, k;
    for (i = 0; s && i < MAX_MAPP; i++) {
        if (!s->app[i].app) {
            s->app[i].app = o;
            s->app[i].guest_bit = 0;
            gi_fill(m, o);
            for (k = 31; k >= 16; k--) {
                if (!(m->sig_alloc & (1u << k))) {
                    m->sig_alloc |= 1u << k;
                    s->app[i].guest_bit = k;
                    break;
                }
            }
            return &s->app[i];
        }
    }
    return NULL;
}

static mapp_t *app_of(qrx_mos_t *m, Object *h)
{
    mui_t *s = (mui_t *)m->mui;
    uint32_t i;
    if (!s)
        return NULL;
    for (i = 0; i < MAX_MAPP; i++)
        if (s->app[i].app == h)
            return &s->app[i];
    return NULL;
}

/* ------------------------------------------------------------------ hooks */

/* a host value the guest can use: a pointer into guest memory as its guest address, an object
 * as its proxy, anything else (an entry the program inserted as a guest pointer) as it is */
/* "\33A[address]" in a string for Zune's text engine (MUI 4): a struct MUI_AlphaData (width,
 * height, two LONGs, then ARGB LONGs; the same layout in the guest).  RapaGUI (Vault) writes
 * "\33A[address,length]" with the picture file itself (PNG) in its list entries.  The guest's
 * address means nothing to Zune: the bridge gives Zune a copy of the string with a host address,
 * of the guest's struct or of the picture decoded (cached; Zune's text keeps the pointer). */
/* QRXOS4's decoders (qrx_os4_png.c, qrx_os4_jpeg.c); QRXMorphOS alone has none */
__attribute__((weak)) uint8_t *qrx_os4_png_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h)
{
    (void)d; (void)n; (void)w; (void)h;
    return NULL;
}
__attribute__((weak)) uint8_t *qrx_os4_jpeg_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h)
{
    (void)d; (void)n; (void)w; (void)h;
    return NULL;
}
#define AD_MAX 512
static struct { uint32_t addr, len, sum; struct MUI_AlphaData *ad; } ad_cache[AD_MAX];
static unsigned ad_next;
#define AS_MAX 512
static char *as_ring[AS_MAX];
static unsigned as_next;

static struct MUI_AlphaData *ad_decode(qrx_mos_t *m, uint32_t addr, uint32_t len)
{
    const uint8_t *d = m->mem + addr;
    uint32_t sum = 2166136261u, w = 0, h = 0, i;
    uint8_t *pix = NULL;
    struct MUI_AlphaData *ad;
    for (i = 0; i < len; i++)
        sum = (sum ^ d[i]) * 16777619u;
    for (i = 0; i < AD_MAX; i++)
        if (ad_cache[i].ad && ad_cache[i].addr == addr && ad_cache[i].len == len && ad_cache[i].sum == sum)
            return ad_cache[i].ad;
    if (len > 8 && d[0] == 0x89 && d[1] == 'P')
        pix = qrx_os4_png_decode(d, len, &w, &h);
    else if (len > 3 && d[0] == 0xFF && d[1] == 0xD8)
        pix = qrx_os4_jpeg_decode(d, len, &w, &h);
    if (!pix || !w || !h || w > 4096 || h > 4096) {
        free(pix);
        return NULL;
    }
    ad = (struct MUI_AlphaData *)AllocVec(sizeof(*ad) + (IPTR)w * h * 4, MEMF_ANY | MEMF_CLEAR);
    if (ad) {
        ad->width = (LONG)w;
        ad->height = (LONG)h;
        memcpy(ad->data, pix, (size_t)w * h * 4);   /* A,R,G,B bytes: big-endian ARGB LONGs */
        /* the oldest entry is not freed: Zune's text may still point at it */
        ad_cache[ad_next].addr = addr;
        ad_cache[ad_next].len = len;
        ad_cache[ad_next].sum = sum;
        ad_cache[ad_next].ad = ad;
        ad_next = (ad_next + 1) % AD_MAX;
    }
    free(pix);
    return ad;
}

/* a guest string with "\33A[" -> a host copy for Zune, or NULL when there is none */
static char *alpha_escapes(qrx_mos_t *m, uint32_t g)
{
    char in[1024], *out, *o;
    const char *p;
    size_t n;
    if (!g || !qrx_mos_valid(m, g, 1))
        return NULL;
    qrx_mos_str(m, g, in, sizeof(in));
    if (!strstr(in, "\33A["))
        return NULL;
    n = strlen(in);
    if (!(out = (char *)malloc(n + 64)))
        return NULL;
    for (p = in, o = out; *p; ) {
        if (p[0] == '\33' && p[1] == 'A' && p[2] == '[') {
            char *e;
            unsigned long a = strtoul(p + 3, &e, 16), len = 0;
            IPTR host = 0;
            if (*e == ',')
                len = strtoul(e + 1, &e, 10);
            if (*e == ']' && (size_t)(o - out) + 24 < n + 64) {
                if (a && len && a + len <= m->mem_size)
                    host = (IPTR)ad_decode(m, (uint32_t)a, (uint32_t)len);
                if (!host && a && qrx_mos_valid(m, (uint32_t)a, 16)) {
                    uint32_t w = RD32((uint32_t)a), h = RD32((uint32_t)a + 4);
                    if (w && h && w <= 4096 && h <= 4096 && qrx_mos_valid(m, (uint32_t)a, 16 + w * h * 4))
                        host = (IPTR)G((uint32_t)a);    /* a MUI_AlphaData in guest memory */
                }
                if (qrx_mos_env_on("QRX_MOS_MUILOG"))   /* debugging: what the picture is */
                    qrx_mos_log(m, "MUI: \\33A[%lx,%lu]: %08x %08x %08x %08x -> %p", a, len,
                                qrx_mos_valid(m, (uint32_t)a, 16) ? RD32((uint32_t)a) : 0,
                                qrx_mos_valid(m, (uint32_t)a, 16) ? RD32((uint32_t)a + 4) : 0,
                                qrx_mos_valid(m, (uint32_t)a, 16) ? RD32((uint32_t)a + 8) : 0,
                                qrx_mos_valid(m, (uint32_t)a, 16) ? RD32((uint32_t)a + 12) : 0, (void *)host);
                o += sprintf(o, "\33A[%lx]", (unsigned long)host);
                p = e + 1;
                continue;
            }
        }
        *o++ = *p++;
    }
    *o = 0;
    free(as_ring[as_next]);   /* Zune parses a display string while it shows the entry */
    as_ring[as_next] = out;
    as_next = (as_next + 1) % AS_MAX;
    return out;
}

/* a string the program wrote for Zune's list: its host address, with "\33A[]" translated; an
 * object of the program's (a column with ISOBJECT in its format) goes to Zune as the host object */
static STRPTR list_str_to_host(qrx_mos_t *m, uint32_t v)
{
    char *t;
    Object *o;
    if (!v)
        return NULL;
    if ((o = host_obj(m, v)) != NULL)
        return (STRPTR)o;
    t = alpha_escapes(m, v);
    return t ? (STRPTR)t : (STRPTR)G(v);
}

static uint32_t hook_arg(qrx_mos_t *m, IPTR v)
{
    uint8_t *p = (uint8_t *)v;
    mui_t *s = (mui_t *)m->mui;
    uint32_t k;
    if (!v)
        return 0;
    if (p >= m->mem && p < m->mem + m->mem_size)
        return (uint32_t)(p - m->mem);
    for (k = 0; s && k < MAX_MOBJ; k++)
        if (s->obj[k].host && (IPTR)s->obj[k].host == v)
            return s->obj[k].guest;
    return (uint32_t)v;
}

/* Listtree nodes: Zune's struct MUIS_Listtree_TreeNode lives in host memory; the guest gets a
 * mirror of 18 bytes (the 32-bit layout: two private longs, tn_Name 8, tn_Flags 12, tn_User 14)
 * that is brought up to date whenever the node passes. MUIV_* values (0, -1 ... -5) stay. */
struct lt_node { SIPTR p1, p2; STRPTR name; UWORD flags; APTR user; };

static uint32_t lt_to_guest(qrx_mos_t *m, IPTR v)
{
    mui_t *s = (mui_t *)m->mui;
    struct lt_node *h = (struct lt_node *)v;
    int i, k = -1;
    uint32_t g;
    if (!v || v >= (IPTR)-0x1000)
        return (uint32_t)v;
    if ((uint8_t *)h >= m->mem && (uint8_t *)h < m->mem + m->mem_size)
        return hook_arg(m, v);                 /* not one of Zune's nodes: the program's own data */
    if (!s)
        return 0;
    for (i = 0; i < s->nltn; i++)
        if (s->ltn[i].host == h) {
            k = i;
            break;
        }
    if (k < 0) {
        for (i = 0; i < s->nltn; i++)          /* a free slot (a node that went) */
            if (!s->ltn[i].host)
                break;
        if (i == (int)(sizeof(s->ltn) / sizeof(s->ltn[0])))
            return 0;
        g = qrx_mos_alloc(m, 20, MEMF_CLEAR);
        if (!g)
            return 0;
        s->ltn[i].host = h;
        s->ltn[i].guest = g;
        s->ltn[i].name = 0;
        if (i >= s->nltn)
            s->nltn = i + 1;
        k = i;
    }
    g = s->ltn[k].guest;
    if (h->name && !((uint8_t *)h->name >= m->mem && (uint8_t *)h->name < m->mem + m->mem_size)) {
        /* Zune's copy of the name: a guest copy, made again when the name changed */
        uint32_t gn = s->ltn[k].name;
        size_t n = strlen((const char *)h->name);
        if (!gn || strncmp((const char *)m->mem + gn, (const char *)h->name, n + 1) != 0) {
            if (gn)
                qrx_mos_dealloc(m, gn);
            gn = qrx_mos_alloc(m, (uint32_t)n + 1u, MEMF_CLEAR);
            if (gn)
                qrx_mos_put(m, gn, h->name, (uint32_t)n);
            s->ltn[k].name = gn;
        }
        WR32(g + 8, gn);
    } else {
        WR32(g + 8, hook_arg(m, (IPTR)h->name));
    }
    WR16(g + 12, h->flags);
    WR32(g + 14, hook_arg(m, (IPTR)h->user));
    return g;
}

/* AROS's Listtree answers OM_GET of MUIA_Listtree_Active with NListtree's node, not its own
 * (its notification is right). That node's tn_User is the Listtree node, whose ref (after the
 * public part) points back: then the Listtree node. Zune's nodes are outside guest memory. */
static IPTR lt_active(qrx_mos_t *m, IPTR v)
{
    mui_t *s = (mui_t *)m->mui;
    struct lt_node *h = (struct lt_node *)v, *u;
    int i;
    if (!v || v >= (IPTR)-0x1000 || ((uint8_t *)h >= m->mem && (uint8_t *)h < m->mem + m->mem_size))
        return v;
    for (i = 0; s && i < s->nltn; i++)
        if (s->ltn[i].host == h)
            return v;
    u = (struct lt_node *)h->user;
    if (!u || (IPTR)u < 0x1000 || ((uint8_t *)u >= m->mem && (uint8_t *)u < m->mem + m->mem_size))
        return v;
    return *(IPTR *)(u + 1) == v ? (IPTR)u : v;
}

static IPTR lt_to_host(qrx_mos_t *m, uint32_t g)
{
    mui_t *s = (mui_t *)m->mui;
    int i;
    if (!g || g >= 0xFFFFF000u)
        return (IPTR)(SIPTR)(int32_t)g;
    for (i = 0; s && i < s->nltn; i++)
        if (s->ltn[i].host && s->ltn[i].guest == g)
            return (IPTR)s->ltn[i].host;
    return (IPTR)g;
}

static int lt_returns_node(uint32_t id)
{
    return id == LT_M_FindName || id == LT_M_GetEntry || id == LT_M_Insert || id == LT_M_Rename ||
           id == NLT_M_FindName || id == NLT_M_GetEntry || id == NLT_M_Insert || id == NLT_M_Rename ||
           id == NLT_M_FindUserData;
}

uint32_t qrx_mos_pool_new(qrx_mos_t *m, uint32_t flags, uint32_t puddle);

/* a host value that is a tree node the guest has a mirror of */
static int lt_known(qrx_mos_t *m, IPTR v)
{
    mui_t *s = (mui_t *)m->mui;
    int i;
    for (i = 0; s && v && i < s->nltn; i++)
        if ((IPTR)s->ltn[i].host == v)
            return 1;
    return 0;
}

/* the guest's copy of a host string array (a display hook's columns), n entries from index -1 */
static uint32_t nlt_arr_in(qrx_mos_t *m, STRPTR *ha, uint32_t *before, int n)
{
    uint32_t ga = qrx_mos_alloc(m, (uint32_t)(n + 1) * 4u, MEMF_CLEAR);
    int i;
    if (!ga || !ha)
        return ga;
    for (i = -1; i < n; i++) {
        before[i + 1] = hook_arg(m, (IPTR)ha[i]);
        WR32(ga + 4u * (uint32_t)(i + 1), before[i + 1]);
    }
    return ga;
}

static void nlt_arr_out(qrx_mos_t *m, STRPTR *ha, uint32_t ga, const uint32_t *before, int n)
{
    int i;
    if (!ga)
        return;
    for (i = -1; ha && i < n; i++) {
        uint32_t v = RD32(ga + 4u * (uint32_t)(i + 1));
        if (v != before[i + 1])
            ha[i] = (STRPTR)(v ? (IPTR)G(v) : 0);
    }
    qrx_mos_dealloc(m, ga);
}

/* NListtree's hooks: (hook A0, object A2, A1 a message { HookID, arguments... }) */
static IPTR nlt_hook(struct ghook *gh, IPTR a2, IPTR a1)
{
    enum { N = 32 };
    qrx_mos_t *m = gh->m;
    IPTR *a = (IPTR *)a1, hr;
    uint32_t gm = qrx_mos_alloc(m, 8 * 4, MEMF_CLEAR), r, before[N + 1], before2[N + 1], ga = 0, gp = 0;
    int k;
    if (!gm || !a)
        return 0;
    WR32(gm, (uint32_t)a[0]);
    switch (gh->attr) {
    case NLT_A_ConstructHook:
    case NLT_A_DestructHook:        /* Name, UserData, MemPool, Flags */
        if (!gh->pool)
            gh->pool = qrx_mos_pool_new(m, 0x10000u /* MEMF_CLEAR */, 4096);
        WR32(gm + 4, hook_arg(m, a[1]));
        WR32(gm + 8, hook_arg(m, a[2]));
        WR32(gm + 12, gh->pool);
        WR32(gm + 16, (uint32_t)a[4]);
        break;
    case NLT_A_DisplayHook:         /* TreeNode, EntryPos, Array, Preparse */
        WR32(gm + 4, lt_to_guest(m, a[1]));
        WR32(gm + 8, (uint32_t)a[2]);
        ga = nlt_arr_in(m, (STRPTR *)a[3], before, N);
        gp = nlt_arr_in(m, (STRPTR *)a[4], before2, N);
        WR32(gm + 12, ga ? ga + 4u : 0);
        WR32(gm + 16, gp ? gp + 4u : 0);
        break;
    case NLT_A_CompareHook:         /* TreeNode1, TreeNode2, SortType */
        WR32(gm + 4, lt_to_guest(m, a[1]));
        WR32(gm + 8, lt_to_guest(m, a[2]));
        WR32(gm + 12, (uint32_t)a[3]);
        break;
    case NLT_A_OpenHook:
    case NLT_A_CloseHook:           /* TreeNode */
    case NLT_A_MultiTestHook:       /* TreeNode, SelType, SelFlags, CurrType */
    case NLT_A_CopyToClipHook:      /* TreeNode, Pos, Unit */
        WR32(gm + 4, lt_to_guest(m, a[1]));
        for (k = 2; k < 5; k++)
            WR32(gm + 4u * (uint32_t)k, (uint32_t)a[k]);
        break;
    default:                        /* FindName: Name, NodeName, UserData, Flags;
                                     * FindUserData: User, UserData, NodeName, Flags */
        for (k = 1; k < 4; k++)
            WR32(gm + 4u * (uint32_t)k, hook_arg(m, a[k]));
        WR32(gm + 16, (uint32_t)a[4]);
        break;
    }
    if (qrx_mos_env_on("QRX_MOS_MUILOG"))
        qrx_mos_log(m, "MUI: NListtree hook 0x%08x (attr %08x, entry %08x) id %08x", gh->guest, gh->attr,
                    RD32(gh->guest + 8), (uint32_t)a[0]);
    r = qrx_mos_call_hook(m, gh->guest, proxy(m, (Object *)a2), gm);
    if (gh->attr == NLT_A_DisplayHook) {
        nlt_arr_out(m, (STRPTR *)a[3], ga, before, N);
        nlt_arr_out(m, (STRPTR *)a[4], gp, before2, N);
    }
    qrx_mos_dealloc(m, gm);
    switch (gh->attr) {
    case NLT_A_ConstructHook:       /* the new user data: as Insert passes guest pointers */
    case NLT_A_CopyToClipHook:
        hr = (r >= 0x1000u && r < m->mem_size) ? (IPTR)G(r) : (IPTR)(SIPTR)(int32_t)r;
        break;
    default:
        hr = (IPTR)(SIPTR)(int32_t)r;
        break;
    }
    return hr;
}

uint32_t qrx_mos_pool_new(qrx_mos_t *m, uint32_t flags, uint32_t puddle);

/* Hooks given as attributes, called by Zune with its own arguments (hook A0, object A2,
 * message A1), as MUI documents them per attribute */
static uint32_t guest_object_list(qrx_mos_t *m, struct List *l);

static IPTR attr_hook(struct ghook *gh, IPTR a2, IPTR a1)
{
    qrx_mos_t *m = gh->m;
    if (qrx_mos_env_on("QRX_MOS_MUILOG"))
        qrx_mos_log(m, "MUI: attribute hook %08x (attr %08x) a2 %p a1 %p", gh->guest, gh->attr,
                    (void *)a2, (void *)a1);
    if (!gh->guest) {          /* Listtree's own hooks (lt_class) while the program has set none */
        switch (gh->attr) {
        case LT_A_ConstructHook:
            return a1;
        case LT_A_DisplayHook:
            if (a2 && a1)
                ((STRPTR *)a2)[0] = ((struct lt_node *)a1)->name;
            return 0;
        default:
            return 0;
        }
    }
    switch (gh->attr) {
    case QRX_MUIA_List_DisplayHook:
    case NL_A_DisplayHook: {
        /* (array A2, entry A1): the hook fills array[column] (and array[-1], the preparse) with
         * strings; a guest array of 32-bit pointers, copied in and back where it changed */
        enum { N = 32 };
        STRPTR *ha = (STRPTR *)a2;
        uint32_t ga = qrx_mos_alloc(m, (N + 1) * 4u, MEMF_CLEAR), before[N + 1], ecopy = 0, elen = 0;
        IPTR r;
        int i;
        if (!ga || !ha)
            return 0;
        /* array[-1]: the entry's position, which Zune's List writes as a ULONG
         * (*(ULONG *)(array - 1)): on the big-endian 64-bit host the slot's upper half */
        before[0] = gh->attr == NL_A_DisplayHook ? (uint32_t)(IPTR)ha[-1]   /* NList: an IPTR */
                                                 : *(ULONG *)(ha - 1);
        WR32(ga, before[0]);
        for (i = 0; i < N; i++) {
            before[i + 1] = hook_arg(m, (IPTR)ha[i]);
            WR32(ga + 4u * (uint32_t)(i + 1), before[i + 1]);
        }
        {
            /* an entry Zune made itself (MUIV_List_ConstructHook_String: a host copy of the
             * string, Resonance's MIDI list): the hook gets a guest copy, and pointers into
             * that copy (FilePart of it) come back as pointers into the host entry */
            uint8_t *he = (uint8_t *)a1;
            if (he && (he < m->mem || he >= m->mem + m->mem_size)) {
                size_t len = strnlen((const char *)he, 4096);
                ecopy = qrx_mos_alloc(m, (uint32_t)len + 1u, MEMF_CLEAR);
                if (ecopy) {
                    memcpy(m->mem + ecopy, he, len);
                    elen = (uint32_t)len;
                }
            }
        }
        r = qrx_mos_call_hook(m, gh->guest, ga + 4u, ecopy ? ecopy : hook_arg(m, a1));
        if (qrx_mos_env_on("QRX_MOS_MUILOG")) {   /* debugging: what the hook wrote */
            char t0[24] = "", t1[24] = "";
            if (RD32(ga + 4) && qrx_mos_valid(m, RD32(ga + 4), 1))
                qrx_mos_str(m, RD32(ga + 4), t0, sizeof(t0));
            if (RD32(ga + 8) && qrx_mos_valid(m, RD32(ga + 8), 1))
                qrx_mos_str(m, RD32(ga + 8), t1, sizeof(t1));
            qrx_mos_log(m, "MUI: display hook (position %ld, host array %p) -> %08x \"%s\" %08x \"%s\"",
                        (long)(int32_t)before[0], (void *)ha, RD32(ga + 4), t0, RD32(ga + 8), t1);
        }
        for (i = 0; i < N; i++) {
            uint32_t v = RD32(ga + 4u * (uint32_t)(i + 1));
            if (v != before[i + 1])                    /* (only what the hook wrote: the
                                                         * host array has as many columns) */
                ha[i] = ecopy && v >= ecopy && v <= ecopy + elen ? (STRPTR)a1 + (v - ecopy)
                                                                 : list_str_to_host(m, v);
        }
        if (ecopy)
            qrx_mos_dealloc(m, ecopy);
        qrx_mos_dealloc(m, ga);
        return r;
    }
    case QRX_MUIA_Group_LayoutHook: {
        /* (group A2, struct MUI_LayoutMsg A1): MUILM_MINMAX fills lm_MinMax, MUILM_LAYOUT places
         * the children (MUI_Layout) in lm_Layout's size. The guest's message has the 32-bit
         * layout: lm_Type 0, lm_Children 4 (a MinList of proxies, as MUIA_Group_ChildList),
         * lm_MinMax 8 (six WORDs), lm_Layout 20 (Width, Height, two private LONGs) */
        struct MUI_LayoutMsg *lm = (struct MUI_LayoutMsg *)a1;
        uint32_t g = lm ? qrx_mos_alloc(m, 40, MEMF_CLEAR) : 0, r;
        if (!g)
            return (IPTR)MUILM_UNKNOWN;
        WR32(g, (uint32_t)lm->lm_Type);
        WR32(g + 4, guest_object_list(m, (struct List *)lm->lm_Children));
        WR16(g + 8, (uint16_t)lm->lm_MinMax.MinWidth);
        WR16(g + 10, (uint16_t)lm->lm_MinMax.MinHeight);
        WR16(g + 12, (uint16_t)lm->lm_MinMax.MaxWidth);
        WR16(g + 14, (uint16_t)lm->lm_MinMax.MaxHeight);
        WR16(g + 16, (uint16_t)lm->lm_MinMax.DefWidth);
        WR16(g + 18, (uint16_t)lm->lm_MinMax.DefHeight);
        WR32(g + 20, (uint32_t)lm->lm_Layout.Width);
        WR32(g + 24, (uint32_t)lm->lm_Layout.Height);
        r = qrx_mos_call_hook(m, gh->guest, proxy(m, (Object *)a2), g);
        lm->lm_MinMax.MinWidth = (WORD)qrx_mos_rd16(m, g + 8);
        lm->lm_MinMax.MinHeight = (WORD)qrx_mos_rd16(m, g + 10);
        lm->lm_MinMax.MaxWidth = (WORD)qrx_mos_rd16(m, g + 12);
        lm->lm_MinMax.MaxHeight = (WORD)qrx_mos_rd16(m, g + 14);
        lm->lm_MinMax.DefWidth = (WORD)qrx_mos_rd16(m, g + 16);
        lm->lm_MinMax.DefHeight = (WORD)qrx_mos_rd16(m, g + 18);
        lm->lm_Layout.Width = (LONG)RD32(g + 20);
        lm->lm_Layout.Height = (LONG)RD32(g + 24);
        qrx_mos_dealloc(m, g);
        return (IPTR)(SIPTR)(int32_t)r;
    }
    case QRX_MUIA_List_ConstructHook:
    case QRX_MUIA_List_DestructHook:
    case NL_A_ConstructHook:
    case NL_A_DestructHook: {
        /* (pool A2, entry A1): the program's pool must be a guest one; the new entry goes to
         * Zune as a host pointer, as the bridge passes inserted entries */
        uint32_t r;
        if (!gh->pool)
            gh->pool = qrx_mos_pool_new(m, 0x10000u /* MEMF_CLEAR */, 4096);
        r = qrx_mos_call_hook(m, gh->guest, gh->pool, hook_arg(m, a1));
        return (gh->attr == QRX_MUIA_List_ConstructHook || gh->attr == NL_A_ConstructHook) && r ? (IPTR)G(r)
                                                                                                 : (IPTR)r;
    }
    case LT_A_DisplayHook: {
        /* (array A2, MUIS node A1): as List's display hook, with the node's mirror */
        enum { N = 32 };
        STRPTR *ha = (STRPTR *)a2;
        uint32_t ga = qrx_mos_alloc(m, (N + 1) * 4u, MEMF_CLEAR), before[N + 1];
        IPTR r;
        int i;
        if (!ga || !ha)
            return 0;
        for (i = -1; i < N; i++) {
            before[i + 1] = hook_arg(m, (IPTR)ha[i]);
            WR32(ga + 4u * (uint32_t)(i + 1), before[i + 1]);
        }
        r = qrx_mos_call_hook(m, gh->guest, ga + 4u, lt_to_guest(m, a1));
        for (i = -1; i < N; i++) {
            uint32_t v = RD32(ga + 4u * (uint32_t)(i + 1));
            if (v != before[i + 1])
                ha[i] = (STRPTR)(v ? (IPTR)G(v) : 0);
        }
        qrx_mos_dealloc(m, ga);
        return r;
    }
    case LT_A_SortHook:
        /* (node 1 A2, node 2 A1) -> LONG (lt_to_guest leaves a program's own pointers as they are) */
        return (IPTR)(SIPTR)(int32_t)qrx_mos_call_hook(m, gh->guest, lt_to_guest(m, a2), lt_to_guest(m, a1));
    case LT_A_ConstructHook:
    case LT_A_DestructHook: {
        uint32_t r;
        if (!gh->pool)
            gh->pool = qrx_mos_pool_new(m, 0x10000u /* MEMF_CLEAR */, 4096);
        r = qrx_mos_call_hook(m, gh->guest, gh->pool, hook_arg(m, a1));
        if (qrx_mos_env_on("QRX_MOS_LTDEBUG"))
            qrx_mos_log(m, "Listtree %s hook %08x(pool %08x, %08x) -> %08x",
                        gh->attr == LT_A_ConstructHook ? "construct" : "destruct", gh->guest, gh->pool,
                        hook_arg(m, a1), r);
        return gh->attr == LT_A_ConstructHook && r ? (IPTR)G(r) : (IPTR)r;
    }
    case NLT_A_CloseHook: case NLT_A_ConstructHook: case NLT_A_DestructHook: case NLT_A_DisplayHook:
    case NLT_A_OpenHook: case NLT_A_CompareHook: case NLT_A_FindNameHook: case NLT_A_MultiTestHook:
    case NLT_A_CopyToClipHook: case NLT_A_FindUserDataHook:
        return nlt_hook(gh, a2, a1);
    case NL_A_ConstructHook2:
    case NL_A_DestructHook2: {
        /* (object A2, struct NList_ConstructMessage { entry, pool } A1): a guest message with
         * the program's guest pool; the new entry goes to NList as a host pointer */
        IPTR *hm = (IPTR *)a1;
        uint32_t gm = hm ? qrx_mos_alloc(m, 8, MEMF_CLEAR) : 0, r;
        if (!gm)
            return 0;
        if (!gh->pool)
            gh->pool = qrx_mos_pool_new(m, 0x10000u /* MEMF_CLEAR */, 4096);
        WR32(gm, hook_arg(m, hm[0]));
        WR32(gm + 4, gh->pool);
        r = qrx_mos_call_hook(m, gh->guest, proxy(m, (Object *)a2), gm);
        qrx_mos_dealloc(m, gm);
        return gh->attr == NL_A_ConstructHook2 && r ? (IPTR)G(r) : (IPTR)r;
    }
    case NL_A_CompareHook2: {
        /* struct NList_CompareMessage { entry1, entry2, sort_type, sort_type2 } -> LONG */
        IPTR *hm = (IPTR *)a1;
        uint32_t gm = hm ? qrx_mos_alloc(m, 16, MEMF_CLEAR) : 0, r;
        if (!gm)
            return 0;
        WR32(gm, hook_arg(m, hm[0]));
        WR32(gm + 4, hook_arg(m, hm[1]));
        WR32(gm + 8, (uint32_t)hm[2]);
        WR32(gm + 12, (uint32_t)hm[3]);
        r = qrx_mos_call_hook(m, gh->guest, proxy(m, (Object *)a2), gm);
        qrx_mos_dealloc(m, gm);
        return (IPTR)(SIPTR)(int32_t)r;
    }
    case NL_A_DisplayHook2: {
        /* struct NList_DisplayMessage { entry, entry_pos, strings[64], preparses[64] }: a guest
         * copy of 32-bit pointers; what the hook wrote comes back as host strings */
        enum { N = 64 };
        IPTR *hm = (IPTR *)a1;
        uint32_t gm = hm ? qrx_mos_alloc(m, 8u + 2u * N * 4u, MEMF_CLEAR) : 0, before[2 * N], r;
        int i;
        if (!gm)
            return 0;
        WR32(gm, hook_arg(m, hm[0]));
        WR32(gm + 4, (uint32_t)hm[1]);
        for (i = 0; i < 2 * N; i++) {
            before[i] = hook_arg(m, hm[2 + i]);
            WR32(gm + 8u + 4u * (uint32_t)i, before[i]);
        }
        r = qrx_mos_call_hook(m, gh->guest, proxy(m, (Object *)a2), gm);
        if (qrx_mos_env_on("QRX_MOS_MUILOG")) {   /* debugging: what the hook wrote */
            char t0[32] = "", t1[32] = "";
            if (RD32(gm + 8) && qrx_mos_valid(m, RD32(gm + 8), 1))
                qrx_mos_str(m, RD32(gm + 8), t0, sizeof(t0));
            if (RD32(gm + 12) && qrx_mos_valid(m, RD32(gm + 12), 1))
                qrx_mos_str(m, RD32(gm + 12), t1, sizeof(t1));
            qrx_mos_log(m, "MUI: display hook2 (position %ld) -> %08x \"%s\" %08x \"%s\"", (long)(SIPTR)hm[1],
                        RD32(gm + 8), t0, RD32(gm + 12), t1);
        }
        for (i = 0; i < 2 * N; i++) {
            uint32_t v = RD32(gm + 8u + 4u * (uint32_t)i);
            if (v != before[i])
                hm[2 + i] = (IPTR)list_str_to_host(m, v);
        }
        qrx_mos_dealloc(m, gm);
        return (IPTR)(SIPTR)(int32_t)r;
    }
    case QRX_MUIA_List_CompareHook:
    case NL_A_CompareHook:
        /* (entry 2 A2, entry 1 A1) -> LONG */
        return (IPTR)(SIPTR)(int32_t)qrx_mos_call_hook(m, gh->guest, hook_arg(m, a2), hook_arg(m, a1));
    default:
        /* MultiTestHook (entry A1), Popobject/Popstring hooks (objects): mapped as they come */
        return (IPTR)qrx_mos_call_hook(m, gh->guest, hook_arg(m, a2), hook_arg(m, a1));
    }
}

AROS_UFH3(IPTR, ghook_entry,
          AROS_UFHA(struct Hook *, h, A0),
          AROS_UFHA(Object *, obj, A2),
          AROS_UFHA(APTR, msg, A1))
{
    AROS_USERFUNC_INIT

    struct ghook *gh = (struct ghook *)h;
    qrx_mos_t *m = gh->m;
    uint32_t gmsg = 0, r;
    if (gh->callhook && msg) {
        /* MUIM_CallHook: msg points at the hook's arguments */
        IPTR *a = (IPTR *)msg;
        int i;
        gmsg = qrx_mos_alloc(m, 16 * 4, MEMF_CLEAR);
        for (i = 0; i < 16 && gmsg; i++) {
            Object *o = (Object *)a[i];
            uint32_t p = 0, k;
            mui_t *s = (mui_t *)m->mui;
            for (k = 0; s && k < MAX_MOBJ; k++)
                if (s->obj[k].host && s->obj[k].host == o) {
                    p = s->obj[k].guest;
                    break;
                }
            if (!p && lt_known(m, a[i]))
                p = lt_to_guest(m, a[i]);
            WR32(gmsg + (uint32_t)i * 4u, p ? p : (uint32_t)a[i]);
        }
    } else if (!gh->callhook) {
        return attr_hook(gh, (IPTR)obj, (IPTR)msg);
    }
    if (qrx_mos_env_on("QRX_MOS_MUILOG"))
        qrx_mos_log(m, "MUI: CallHook hook 0x%08x obj 0x%08x args %08x %08x", gh->guest, proxy(m, obj),
                    gmsg ? RD32(gmsg) : 0, gmsg ? RD32(gmsg + 4) : 0);
    r = qrx_mos_call_hook(m, gh->guest, proxy(m, obj), gmsg);
    if (gmsg)
        qrx_mos_dealloc(m, gmsg);
    return r;

    AROS_USERFUNC_EXIT
}

static struct Hook *host_hook(qrx_mos_t *m, uint32_t g, int callhook, uint32_t attr)
{
    struct ghook *gh;
    if (!g)
        return NULL;
    gh = (struct ghook *)keep(m, sizeof(*gh));
    if (!gh)
        return NULL;
    gh->hook.h_Entry = (HOOKFUNC)ghook_entry;
    gh->m = m;
    gh->guest = g;
    gh->callhook = callhook;
    gh->attr = attr;
    if (qrx_mos_env_on("QRX_MOS_MUILOG"))
        qrx_mos_log(m, "MUI: guest hook %08x for attribute %08x -> %p", g, attr, (void *)&gh->hook);
    return &gh->hook;
}

/* --------------------------------------------------------- translation */

/* a guest pointer to readable text, as far as one can tell */
static int looks_like_string(qrx_mos_t *m, uint32_t g)
{
    uint32_t i;
    if (g < 0x100000u || g >= m->mem_size)
        return 0;
    for (i = 0; i < 1024 && g + i < m->mem_size; i++) {
        uint8_t c = m->mem[g + i];
        if (c == 0)
            return i > 0;
        if (c < 9 || (c > 13 && c < 32 && c != 27))
            return 0;
    }
    return 0;
}

static IPTR str_array(qrx_mos_t *m, uint32_t g)
{
    uint32_t n = 0, i;
    STRPTR *a;
    if (!g)
        return 0;
    while (n < 1024 && RD32(g + n * 4))
        n++;
    a = (STRPTR *)keep(m, (n + 1) * sizeof(STRPTR));
    if (!a)
        return 0;
    for (i = 0; i < n; i++)
        a[i] = (STRPTR)G(RD32(g + i * 4));
    return (IPTR)a;
}

/* a 32-bit guest number for a 64-bit slot: small negative numbers keep
 * their sign, everything else (IDs, masks, flags) is zero-extended */
static IPTR num(uint32_t v)
{
    return v >= 0xFFFF0000u ? (IPTR)(SIPTR)(int32_t)v : (IPTR)v;
}

static IPTR value_to_host(qrx_mos_t *m, uint32_t attr, uint32_t v)
{
    Object *o;
    if (attr == LT_A_Active || attr == NLT_A_Active)
        return lt_to_host(m, v);
    /* Process.mui's source class: the guest's custom class -> its Zune class */
    if (attr == QRX_MUIA_Process_SourceClass) {
        gcls_t *c = cls_of_guest(m, v);
        if (c)
            return (IPTR)c->host->mcc_Class;
    }
    /* Bitmap.mui's picture (Medusa's splash: a datatype's PDTA_DestBitMap): Zune blits from the
     * host bitmap behind the guest's struct BitMap, not from the guest's copy of its fields */
    if (attr == QRX_MUIA_Bitmap_Bitmap)
        return v ? (IPTR)qrx_mos_gui_host_of(m, v, 3) : 0;
    /* a mirror of a host window, screen or font: the host object itself */
    if (attr == QRX_MUIA_Window_Window || attr == QRX_MUIA_Window_Screen || attr == QRX_MUIA_Font) {
        void *h = qrx_mos_gui_host_of(m, v, attr == QRX_MUIA_Window_Window ? 0 :
                                            attr == QRX_MUIA_Window_Screen ? 1 : 2);
        if (h)
            return (IPTR)h;
    }
    switch (attr_kind(attr)) {
    case MT_SINT:
        return (IPTR)(SIPTR)(int32_t)v;
    case MT_UINT:
        return (IPTR)v;
    case MT_STR:
    case MT_PTR:
        if (v == 0xFFFFFFFFu)
            return (IPTR)-1;            /* NM_BARLABEL and other -1 markers: no pointer */
        return (IPTR)G(v);
    case MT_OBJ:
        return (IPTR)host_obj(m, v);
    case MT_STRARR:
        return str_array(m, v);
    case MT_HOOK:
        /* special values (MUIV_List_ConstructHook_String = -1 ...) are no hooks */
        if (v < 0x1000u || v >= 0xFFFFF000u)
            return num(v);
        return (IPTR)host_hook(m, v, 0, attr);
    case MT_MIXED:
        return (v >= 0x100000u && v < m->mem_size) ? (IPTR)G(v) : num(v);
    default: /* not a MUI attribute we know: guess */
        if ((o = host_obj(m, v)) != NULL)
            return (IPTR)o;
        if (looks_like_string(m, v))
            return (IPTR)G(v);
        return num(v);
    }
}

/* guest tag list -> host tag list (calloc'ed, the caller frees it) */
/* the guest path in a file name (or in an image spec "5:name") as a host path, kept for the
 * object's lifetime; the value as it was when it is no file of the program */
static IPTR host_file_arg(qrx_mos_t *m, uint32_t g, IPTR v)
{
    char name[512], host[1024], *k;
    int spec;
    qrx_mos_str(m, g, name, sizeof(name));
    spec = name[0] == '5' && name[1] == ':';
    if (!strchr(name + (spec ? 2 : 0), ':') && !strchr(name, '/'))
        return v;
    if (!qrx_mos_dos_host_path(m, name + (spec ? 2 : 0), host + (spec ? 2 : 0), sizeof(host) - 2))
        return v;
    if (spec)
        host[0] = '5', host[1] = ':';
    if (!strcmp(host + (spec ? 2 : 0), name + (spec ? 2 : 0)))
        return v;
    k = (char *)keep(m, strlen(host) + 1);
    if (!k)
        return v;
    strcpy(k, host);
    return (IPTR)k;
}

/* ------------------------------------------------ TheBar.mcc's structures (TBTAGBASE 0xF76B022C) */

#define TB_A(n) (0xF76B022Cu + (n))

/* struct MUIS_TheBar_Brush: in the guest APTR data, 7 UWORDs, ULONG *colors (at 18 on 68k,
 * 20 on PPC), 4+4 ULONGs; the bytes it points to are big-endian on both sides and stay where they are */
static IPTR tb_brush(qrx_mos_t *m, uint32_t g)
{
    uint8_t *h;
    uint32_t i, c;
    if (!g || !qrx_mos_valid(m, g, 48))
        return 0;
    h = (uint8_t *)keep(m, sizeof(IPTR) * 2 + 16 + 8 * 4);
    if (!h)
        return 0;
    /* host: data 0, UWORDs 8..21, colors 24, numColors 32, trColor 36, compressedSize 40,
     * flags 44, reserved 48..63 */
    *(IPTR *)h = RD32(g) ? (IPTR)G(RD32(g)) : 0;
    for (i = 0; i < 7; i++)
        *(UWORD *)(h + 8 + i * 2) = (UWORD)RD16(g + 4 + i * 2);
    c = m->cpu68 ? 18u : 20u;         /* 68k aligns the pointer to 2 bytes, PPC to 4 */
    *(IPTR *)(h + 24) = RD32(g + c) ? (IPTR)G(RD32(g + c)) : 0;
    for (i = 0; i < 8; i++)
        *(ULONG *)(h + 32 + i * 4) = RD32(g + c + 4 + i * 4);
    return (IPTR)h;
}

/* struct MUIS_TheBar_Brush **: NULL-terminated */
static IPTR tb_brushes(qrx_mos_t *m, uint32_t g)
{
    uint32_t n = 0, i;
    IPTR *a;
    if (!g)
        return 0;
    while (n < 256 && RD32(g + n * 4))
        n++;
    a = (IPTR *)keep(m, (n + 1) * sizeof(IPTR));
    for (i = 0; a && i < n; i++)
        a[i] = tb_brush(m, RD32(g + i * 4));
    return (IPTR)a;
}

/* struct MUIS_TheBar_Button[]: img, ID, text, help, flags, exclude, _class, obj (32 bytes in
 * the guest), up to img MUIV_TheBar_End */
static IPTR tb_buttons(qrx_mos_t *m, uint32_t g)
{
    struct hb { ULONG img, id; IPTR text, help; ULONG flags, exclude; IPTR cls, obj; } *a;
    uint32_t n = 0, i;
    if (!g)
        return 0;
    while (n < 512 && RD32(g + n * 32) != 0xFFFFFFFFu)
        n++;
    a = (struct hb *)keep(m, (n + 1) * sizeof(*a));
    if (!a)
        return 0;
    for (i = 0; i < n; i++) {
        uint32_t b = g + i * 32, c = RD32(b + 24);
        gcls_t *gc = c ? cls_of_guest(m, c) : NULL;
        a[i].img = RD32(b);
        a[i].id = RD32(b + 4);
        a[i].text = RD32(b + 8) ? (IPTR)G(RD32(b + 8)) : 0;
        a[i].help = RD32(b + 12) ? (IPTR)G(RD32(b + 12)) : 0;
        a[i].flags = RD32(b + 16);
        a[i].exclude = RD32(b + 20);
        a[i].cls = gc ? (IPTR)gc->host->mcc_Class : 0;
        a[i].obj = 0;
    }
    a[n].img = 0xFFFFFFFFu;
    return (IPTR)a;
}

/* a TheBar attribute with a structure or a file name: 1 and *out, else 0 */
static int tb_value(qrx_mos_t *m, uint32_t tag, uint32_t d, IPTR *out)
{
    uint32_t i, n = 0;
    switch (tag) {
    case TB_A(11):                              /* Buttons */
        *out = tb_buttons(m, d);
        return 1;
    case TB_A(12): case TB_A(39): case TB_A(40): /* Images, SelImages, DisImages */
        *out = tb_brushes(m, d);
        return 1;
    case TB_A(22): case TB_A(45): case TB_A(46): /* StripBrush, SelStripBrush, DisStripBrush */
        *out = tb_brush(m, d);
        return 1;
    case TB_A(13): case TB_A(41): case TB_A(42): { /* Pics, SelPics, DisPics: names, NULL-ended */
        IPTR *a;
        if (!d) { *out = 0; return 1; }
        while (n < 256 && RD32(d + n * 4))
            n++;
        a = (IPTR *)keep(m, (n + 1) * sizeof(IPTR));
        for (i = 0; a && i < n; i++)
            a[i] = host_file_arg(m, RD32(d + i * 4), (IPTR)G(RD32(d + i * 4)));
        *out = (IPTR)a;
        return 1;
    }
    case TB_A(14): case TB_A(21): case TB_A(43): case TB_A(44): /* PicsDrawer, Strips */
        *out = d ? host_file_arg(m, d, (IPTR)G(d)) : 0;
        return 1;
    }
    return 0;
}

/* Textinput.mcc (MCC_TI_ID(1914)) and TextEditor.mcc's attributes the bridge translates */
#define QRX_MUIA_Textinput_Contents   0x851b077au
#define QRX_MUIA_TextEditor_Contents  0xad000002u
#define QRX_MUIM_TextEditor_ExportText 0xad000025u

static struct TagItem *tags_to_host(qrx_mos_t *m, uint32_t list)
{
    struct TagItem *t;
    uint32_t n = 0, cap = 64, guard = 0;
    t = (struct TagItem *)calloc(cap, sizeof(*t));
    while (t && list && guard++ < 4096) {
        uint32_t tag = RD32(list), d = RD32(list + 4);
        if (tag == TAG_DONE)
            break;
        if (tag == TAG_IGNORE) { list += 8; continue; }
        if (tag == TAG_MORE) { list = d; continue; }
        if (tag == TAG_SKIP) { list += 8 * (d + 1); continue; }
        list += 8;
        if (n + 2 >= cap) {
            struct TagItem *nt = (struct TagItem *)realloc(t, cap * 2 * sizeof(*t));
            if (!nt)
                break;
            t = nt;
            cap *= 2;
        }
        t[n].ti_Tag = tag;
        if (tag == 0x804218beu && d == 0xFFFFFFFFu)   /* MUIA_Menuitem_Title NM_BARLABEL */
            t[n].ti_Data = (IPTR)NM_BARLABEL;
        else if (!tb_value(m, tag, d, &t[n].ti_Data))
            t[n].ti_Data = value_to_host(m, tag, d);
        if (tag == QRX_MUIA_Window_PublicScreen &&
            !qrx_mos_pubscreen_name((const char *)t[n].ti_Data))
            t[n].ti_Tag = TAG_IGNORE;   /* "Workbench": the default public screen */
        /* the program's own memory pool (MorphOS CreatePool, OS4 AllocSysObject) is no AROS pool:
         * Zune's Dataspace called AllocPooled on it (Odyssey: "Memory header not located").
         * Without the tag the Dataspace makes a pool of its own. */
        if (tag == QRX_MUIA_Dataspace_Pool)
            t[n].ti_Tag = TAG_IGNORE;
        /* Textinput.mcc's MUIA_Textinput_Contents: the bridge makes Textinput a String and
         * Textinputscroll a TextEditor, the text goes to whichever of the two it is */
        if (tag == QRX_MUIA_Textinput_Contents) {
            t[n].ti_Tag = MUIA_String_Contents;
            t[n].ti_Data = d && qrx_mos_valid(m, d, 1) ? (IPTR)(m->mem + d) : (IPTR)"";
            n++;
            t[n].ti_Tag = QRX_MUIA_TextEditor_Contents;
            t[n].ti_Data = t[n - 1].ti_Data;
        }
        /* a picture file of the program (Dtpic.mui "PROGDIR:Icons/play.png", an image spec
         * "5:PROGDIR:..."): Zune opens it as QRXMorphOS, so the path goes as the host has it */
        if ((tag == 0x80423d72u || tag == 0x804233d5u) && d && qrx_mos_valid(m, d, 1))
            t[n].ti_Data = host_file_arg(m, d, t[n].ti_Data);
        n++;
    }
    if (t) {
        t[n].ti_Tag = TAG_DONE;
        t[n].ti_Data = 0;
    }
    return t;
}

static void sync_area(qrx_mos_t *m, Object *h, uint32_t g);

/* A host list of objects (MUIA_Group_ChildList, MUIA_Family_List,
 * MUIA_Application_WindowList) as a guest MinList of their proxies, linked
 * through the MinNode in front of each proxy (as BOOPSI's _Object): the
 * program walks it with NextObject.  One list head per host list. */
static uint32_t guest_object_list(qrx_mos_t *m, struct List *l)
{
    static struct { qrx_mos_t *m; struct List *host; uint32_t head; } heads[64];
    static unsigned next_slot;
    uint32_t head = 0, prev, i;
    APTR state;
    Object *o;
    if (!l)
        return 0;
    for (i = 0; i < 64; i++)
        if (heads[i].m == m && heads[i].host == l)
            head = heads[i].head;
    if (!head) {
        head = qrx_mos_alloc(m, 12, MEMF_CLEAR);
        if (!head)
            return 0;
        i = next_slot++ % 64u;
        heads[i].m = m;
        heads[i].host = l;
        heads[i].head = head;
    }
    /* MinList: mlh_Head 0, mlh_Tail 4 (0), mlh_TailPred 8 */
    prev = head;
    state = (APTR)l->lh_Head;
    while ((o = NextObject(&state)) != NULL) {
        uint32_t g = proxy(m, o);
        if (!g)
            continue;
        /* the children's MinMax and box as Zune has them now: a layout hook (MUILM_MINMAX runs
         * after the children's AskMinMax) reads _minwidth(child), _maxheight(child)... */
        sync_area(m, o, g);
        WR32(prev, g - 12);                 /* prev->mln_Succ */
        WR32(g - 12 + 4, prev);             /* node->mln_Pred */
        prev = g - 12;
    }
    WR32(prev, head + 4);                   /* the last one's successor: the tail */
    WR32(head + 4, 0);
    WR32(head + 8, prev);
    return head;
}

/* host attribute value -> guest */
static uint32_t value_to_guest(qrx_mos_t *m, uint32_t attr, IPTR v)
{
    uint8_t *p = (uint8_t *)v;
    if (attr == LT_A_Active)
        return lt_to_guest(m, lt_active(m, v));
    if (attr == NLT_A_Active || attr == NLT_A_ActiveList || attr == NLT_A_DropTarget)
        return lt_to_guest(m, v);
    /* Zune's intuition objects: the guest gets its mirror (a program reads Window->LeftEdge) */
    if (attr == QRX_MUIA_Window_Window)
        return v ? qrx_mos_gui_window(m, (void *)v) : 0;
    if (attr == QRX_MUIA_Window_Screen)
        return v ? qrx_mos_gui_screen(m, (void *)v) : 0;
    if (attr == QRX_MUIA_Font && v >= 0x100000u && v < (IPTR)-0x100000 &&
        !(p >= m->mem && p < m->mem + m->mem_size))
        return qrx_mos_gui_font(m, (void *)v);   /* a struct TextFont *, not a MUIV_Font_* */
    if (attr == QRX_MUIA_Group_ChildList || attr == QRX_MUIA_Family_List ||
        attr == QRX_MUIA_Application_WindowList)
        return guest_object_list(m, (struct List *)v);
    switch (attr_kind(attr)) {
    case MT_OBJ:
        return proxy(m, (Object *)v);
    case MT_STRARR:
        /* a host array str_array() made (MUIA_Cycle_Entries...): the guest's dispatcher of a
         * subclass gets an array of guest strings again, its DoSuperNew() passes it on (RapaGUI's
         * cycles in Image2PDF had no labels: the host pointer read as an empty array) */
        if (v && !(p >= m->mem && p < m->mem + m->mem_size)) {
            const char *const *a = (const char *const *)v;
            uint32_t n = 0, g, i;
            mui_t *s = (mui_t *)m->mui;
            while (n < 1024 && a[n])
                n++;
            g = qrx_mos_alloc(m, (n + 1) * 4, MEMF_CLEAR);
            if (!g)
                return 0;
            for (i = 0; i < n; i++)
                WR32(g + i * 4, value_to_guest(m, QRX_MUIA_Text_Contents, (IPTR)a[i]));
            if (s && s->npend > 0 && s->ntmp < MAX_TMP)
                s->tmp[s->ntmp++] = g;   /* inside a dispatch: freed after it */
            return g;
        }
        return v && p >= m->mem && p < m->mem + m->mem_size ? (uint32_t)(p - m->mem) : (uint32_t)v;
    case MT_STR:
    case MT_MIXED:
    case MT_PTR:
        if (!v)
            return 0;
        if (v == (IPTR)-1)
            return 0xFFFFFFFFu;         /* NM_BARLABEL */
        if (p >= m->mem && p < m->mem + m->mem_size)
            return (uint32_t)(p - m->mem);
        /* MT_MIXED: small numbers either way (MUIA_Font's MUIV_Font_Button is -7: on a 64-bit
         * host 0xfffffffffffffff9, which strlen() took for a host string) */
        if (attr_kind(attr) == MT_PTR || (attr_kind(attr) == MT_MIXED &&
                                          (v < 0x100000u || v >= (IPTR)-0x100000)))
            return (uint32_t)v;
        {   /* a string in host memory: copy it to the guest */
            size_t n = strlen((const char *)p);
            uint32_t g = qrx_mos_alloc(m, (uint32_t)n + 1u, MEMF_CLEAR);
            mui_t *s = (mui_t *)m->mui;
            if (g)
                qrx_mos_put(m, g, p, (uint32_t)n);
            if (g && s && s->npend > 0 && s->ntmp < MAX_TMP)
                s->tmp[s->ntmp++] = g;   /* inside a dispatch: freed after it */
            return g;
        }
    default:
        return (uint32_t)v;
    }
}

/* ------------------------------------------------------------- methods */

static struct MUI_EventHandlerNode *host_ehn(qrx_mos_t *m, uint32_t g, int create);
static uint32_t proxy_if_known(qrx_mos_t *m, Object *h);
static void log_new_tags(qrx_mos_t *m, const char *how, const char *cls, Object *o, struct TagItem *t);
static void sync_area(qrx_mos_t *m, Object *h, uint32_t g);

/* the message to the object, or with super set to super's dispatcher
 * (DoSuperMethodA from a custom class of the guest) */
static IPTR send(Object *o, struct IClass *super, Msg msg)
{
    return super ? DoSuperMethodA(super, o, msg) : DoMethodA(o, msg);
}

/* MUIM_Application_AddInputHandler: the program's struct MUI_InputHandlerNode (68k/PPC layout:
 * MinNode 0, ihn_Object 8, ihn_Signals 12 or ihn_Millis 12 (UWORD), ihn_Flags 16, ihn_Method 20)
 * stays with us; Zune never sees it. Signal handlers: NewInput gives their signals to the program
 * to Wait() for, and calls the method when the program passes them back; timer handlers: the
 * windows' wait wakes the program at the next due time (qrx_mos_mui_timer_ms). */
#define MAX_IHN 64
#define MUIIHNF_TIMER_ 1u
static struct ihn_rec {
    qrx_mos_t *m;
    Object *app;
    uint32_t ihn;
    uint64_t next;
} ihns[MAX_IHN];

static uint32_t ihn_sigs(qrx_mos_t *m, Object *app, int *timers)
{
    uint32_t i, sig = 0;
    for (i = 0; i < MAX_IHN; i++)
        if (ihns[i].m == m && ihns[i].app == app) {
            if (RD32(ihns[i].ihn + 16) & MUIIHNF_TIMER_)
                *timers = 1;
            else
                sig |= RD32(ihns[i].ihn + 12);
        }
    return sig;
}

static void ihn_call(qrx_mos_t *m, uint32_t ihn)
{
    Object *h = host_obj(m, RD32(ihn + 8));
    if (h)
        DoMethod(h, (IPTR)RD32(ihn + 20));
}

/* the handlers of app whose signals came (got) or whose time is due */
static void ihn_run(qrx_mos_t *m, Object *app, uint32_t got)
{
    uint64_t now = qrx_mos_now_ms();
    uint32_t i;
    for (i = 0; i < MAX_IHN; i++) {
        uint32_t ihn = ihns[i].ihn;
        if (ihns[i].m != m || ihns[i].app != app || !ihn)
            continue;
        if (RD32(ihn + 16) & MUIIHNF_TIMER_) {
            if (now >= ihns[i].next) {
                uint32_t ms = qrx_mos_rd16(m, ihn + 12);
                ihns[i].next = now + (ms ? ms : 1u);
                ihn_call(m, ihn);
            }
        } else if (got & RD32(ihn + 12))
            ihn_call(m, ihn);
    }
}

static IPTR ihn_add(qrx_mos_t *m, Object *app, uint32_t ihn)
{
    uint32_t i;
    if (!ihn)
        return 0;
    for (i = 0; i < MAX_IHN; i++)
        if (!ihns[i].m) {
            ihns[i].m = m;
            ihns[i].app = app;
            ihns[i].ihn = ihn;
            ihns[i].next = qrx_mos_now_ms() + qrx_mos_rd16(m, ihn + 12);
            if (qrx_mos_env_on("QRX_MOS_MUILOG"))
                qrx_mos_log(m, "MUI: input handler 0x%08x: object 0x%08x, %s %08x, method %08x", ihn,
                            RD32(ihn + 8), (RD32(ihn + 16) & MUIIHNF_TIMER_) ? "timer" : "signals",
                            RD32(ihn + 12), RD32(ihn + 20));
            return 1;
        }
    qrx_mos_log(m, "MUIM_Application_AddInputHandler: more than %d handlers", MAX_IHN);
    return 0;
}

static IPTR ihn_rem(qrx_mos_t *m, uint32_t ihn)
{
    uint32_t i;
    for (i = 0; i < MAX_IHN; i++)
        if (ihns[i].m == m && ihns[i].ihn == ihn)
            memset(&ihns[i], 0, sizeof(ihns[i]));
    return 1;
}

/* the windows' wait: ms until the next timer handler is due (0: now), -1 for none */
int64_t qrx_mos_mui_timer_ms(qrx_mos_t *m)
{
    uint64_t now = qrx_mos_now_ms(), best = 0;
    uint32_t i;
    for (i = 0; i < MAX_IHN; i++)
        if (ihns[i].m == m && ihns[i].ihn && (RD32(ihns[i].ihn + 16) & MUIIHNF_TIMER_) &&
            (!best || ihns[i].next < best))
            best = ihns[i].next;
    if (!best)
        return -1;
    return best <= now ? 0 : (int64_t)(best - now);
}

/* a timer handler is due: the program's application signal, so it calls NewInput */
void qrx_mos_mui_timer_wake(qrx_mos_t *m)
{
    mui_t *s = (mui_t *)m->mui;
    uint32_t i;
    for (i = 0; s && i < MAX_MAPP; i++)
        if (s->app[i].app && s->app[i].guest_bit)
            qrx_mos_signal(m, m->tasks[0].process, 1u << s->app[i].guest_bit);
}

static IPTR send(Object *o, struct IClass *super, Msg msg);

/* a guest pointer that may be text or a program's own pointer: a host pointer into guest memory */
static IPTR lt_ptr(qrx_mos_t *m, uint32_t v)
{
    return (v >= 0x1000u && v < m->mem_size) ? (IPTR)G(v) : (IPTR)(SIPTR)(int32_t)v;
}

/* Listtree.mcc's methods from the guest (DoMethod, DoSuperMethod): nodes to Zune's and back.
 * 1 when handled, the guest's result in *r */
static int lt_method(qrx_mos_t *m, Object *o, uint32_t msg, struct IClass *super, uint32_t *r)
{
    uint32_t id = RD32(msg);
    IPTR a[8], hr;
    memset(a, 0, sizeof(a));
    a[0] = id;
    switch (id) {
    case LT_M_Insert:       /* Name, User, ListNode, PrevNode, Flags */
        a[1] = lt_ptr(m, RD32(msg + 4));
        a[2] = lt_ptr(m, RD32(msg + 8));
        a[3] = lt_to_host(m, RD32(msg + 12));
        a[4] = lt_to_host(m, RD32(msg + 16));
        a[5] = RD32(msg + 20);
        break;
    case LT_M_GetEntry:     /* Node, Position, Flags */
        a[1] = lt_to_host(m, RD32(msg + 4));
        a[2] = (IPTR)(SIPTR)(int32_t)RD32(msg + 8);
        a[3] = RD32(msg + 12);
        break;
    case LT_M_FindName:     /* ListNode, Name, Flags */
        a[1] = lt_to_host(m, RD32(msg + 4));
        a[2] = lt_ptr(m, RD32(msg + 8));
        a[3] = RD32(msg + 12);
        break;
    case LT_M_GetNr:        /* TreeNode, Flags */
        a[1] = lt_to_host(m, RD32(msg + 4));
        a[2] = RD32(msg + 8);
        break;
    case LT_M_Remove:       /* ListNode, TreeNode, Flags */
    case LT_M_Open:
    case LT_M_Close:
        a[1] = lt_to_host(m, RD32(msg + 4));
        a[2] = lt_to_host(m, RD32(msg + 8));
        a[3] = RD32(msg + 12);
        break;
    case LT_M_Rename:       /* TreeNode, NewName (with Flags_User: the user data), Flags */
        a[1] = lt_to_host(m, RD32(msg + 4));
        a[2] = lt_ptr(m, RD32(msg + 8));
        a[3] = RD32(msg + 12);
        break;
    case NLT_M_Insert:      /* Name, User, ListNode, PrevNode, Flags */
        a[1] = lt_ptr(m, RD32(msg + 4));
        a[2] = lt_ptr(m, RD32(msg + 8));
        a[3] = lt_to_host(m, RD32(msg + 12));
        a[4] = lt_to_host(m, RD32(msg + 16));
        a[5] = RD32(msg + 20);
        break;
    case NLT_M_Open: case NLT_M_Close: case NLT_M_Remove:   /* ListNode, TreeNode, Flags */
        a[1] = lt_to_host(m, RD32(msg + 4));
        a[2] = lt_to_host(m, RD32(msg + 8));
        a[3] = RD32(msg + 12);
        break;
    case NLT_M_Exchange: case NLT_M_Move:   /* ListNode1, TreeNode1, ListNode2, TreeNode2, Flags */
        a[1] = lt_to_host(m, RD32(msg + 4));
        a[2] = lt_to_host(m, RD32(msg + 8));
        a[3] = lt_to_host(m, RD32(msg + 12));
        a[4] = lt_to_host(m, RD32(msg + 16));
        a[5] = RD32(msg + 20);
        break;
    case NLT_M_Rename:      /* TreeNode, NewName, Flags */
    case NLT_M_FindName:    /* ListNode, Name, Flags */
    case NLT_M_FindUserData:  /* ListNode, User, Flags */
        a[1] = lt_to_host(m, RD32(msg + 4));
        a[2] = lt_ptr(m, RD32(msg + 8));
        a[3] = RD32(msg + 12);
        break;
    case NLT_M_GetEntry:    /* Node, Position, Flags */
        a[1] = lt_to_host(m, RD32(msg + 4));
        a[2] = (IPTR)(SIPTR)(int32_t)RD32(msg + 8);
        a[3] = RD32(msg + 12);
        break;
    case NLT_M_GetNr: case NLT_M_Sort: case NLT_M_Redraw: case NLT_M_Clear:   /* Node, Flags */
        a[1] = lt_to_host(m, RD32(msg + 4));
        a[2] = RD32(msg + 8);
        break;
    case NLT_M_Active:      /* Pos, ActiveNode */
        a[1] = (IPTR)(SIPTR)(int32_t)RD32(msg + 4);
        a[2] = lt_to_host(m, RD32(msg + 8));
        break;
    case NLT_M_Select: {    /* TreeNode, SelType, SelFlags, LONG *State */
        LONG st = 0;
        uint32_t gs = RD32(msg + 16);
        a[1] = lt_to_host(m, RD32(msg + 4));
        a[2] = (IPTR)(SIPTR)(int32_t)RD32(msg + 8);
        a[3] = RD32(msg + 12);
        a[4] = gs ? (IPTR)&st : 0;
        hr = send(o, super, (Msg)a);
        if (gs)
            WR32(gs, (uint32_t)st);
        *r = (uint32_t)hr;
        return 1;
    }
    case NLT_M_NextSelected: case NLT_M_PrevSelected: {   /* struct MUI_NListtree_TreeNode **TreeNode */
        uint32_t gp = RD32(msg + 4);
        IPTR node = gp ? lt_to_host(m, RD32(gp)) : 0;
        a[1] = (IPTR)&node;
        hr = send(o, super, (Msg)a);
        if (gp)
            WR32(gp, lt_to_guest(m, node));
        *r = (uint32_t)hr;
        return 1;
    }
    default:
        return 0;
    }
    hr = send(o, super, (Msg)a);
    *r = lt_returns_node(id) ? lt_to_guest(m, hr) : (uint32_t)hr;
    if (qrx_mos_env_on("QRX_MOS_LTDEBUG"))
    {
        int node = lt_returns_node(id) && *r && *r < 0xFFFFF000u;
        qrx_mos_log(m, "Listtree %08x(%08x %08x %08x %08x %08x)%s -> %08x%s%s (tn_User %08x)", id, RD32(msg + 4),
                    RD32(msg + 8), RD32(msg + 12), RD32(msg + 16), RD32(msg + 20), super ? " (super)" : "", *r,
                    node ? " name " : "", node && RD32(*r + 8) ? (const char *)m->mem + RD32(*r + 8) : "",
                    node ? RD32(*r + 14) : 0u);
    }
    return 1;
}

/* a method message the guest gives to MUIM_Notify or MUIM_Application_PushMethod
 * (n longs at mp: MethodID, then its arguments) as host values, for Zune to send later */
static void method_to_host(qrx_mos_t *m, uint32_t mp, uint32_t n, IPTR *out)
{
    uint32_t i, method = RD32(mp);
    if (n > 16)
        n = 16;
    if (method == QRX_MUIM_Application_PushMethod && n >= 3) {
        /* a notification that pushes a method (LumiSMB: PushMethod, app, 3, MUIM_CallHook,
         * hook, arg): the pushed method's own arguments are translated as such, else Zune
         * later calls the guest's Hook as a host one */
        uint32_t dest = RD32(mp + 4);
        out[0] = method;
        out[1] = host_obj(m, dest) ? (IPTR)host_obj(m, dest) : (IPTR)(SIPTR)(int32_t)dest;
        out[2] = RD32(mp + 8);
        method_to_host(m, mp + 12, n - 3, out + 3);
        return;
    }
    for (i = 0; i < n; i++) {
        uint32_t v = RD32(mp + i * 4);
        IPTR h;
        if (i == 0)
            h = v;
        else if (method == QRX_MUIM_CallHook && i == 1)
            h = (IPTR)host_hook(m, v, 1, 0);
        else if ((method == QRX_MUIM_Set || method == QRX_MUIM_NoNotifySet) && i == 2)
            h = (v == MUIV_TriggerValue || v == MUIV_NotTriggerValue)
                    ? (IPTR)v : value_to_host(m, RD32(mp + 4), v);
        else if (v == MUIV_TriggerValue || v == MUIV_NotTriggerValue)
            h = v;
        else if (host_obj(m, v))
            h = (IPTR)host_obj(m, v);
        else if (method == QRX_MUIM_CallHook)
            h = v;        /* back to the guest hook as they are (ghook_entry) */
        else if (looks_like_string(m, v))
            h = (IPTR)G(v);
        else
            h = num(v);
        out[i] = h;
    }
}

static int is_area(Object *h);

/* QRX_MOS_MUITREE=n: n seconds after the first MUIM_Application_NewInput, the objects of every window
 * with their class, box and MinMax (layout debugging) */
static void tree_dump(qrx_mos_t *m, Object *o, int depth)
{
    struct IClass *cl;
    const char *name = "?";
    struct List *l = NULL;
    Object *c;
    APTR st;
    for (cl = OCLASS(o); cl; cl = cl->cl_Super)
        if (cl->cl_ID) {
            name = (const char *)cl->cl_ID;
            break;
        }
    if (is_area(o)) {
        struct MUI_AreaData *ad = muiAreaData(o);
        qrx_mos_log(m, "MUI tree: %*s%s %p box %d,%d %dx%d min %dx%d max %dx%d flags %08lx input %d", depth * 2, "", name,
                    (void *)o, ad->mad_Box.Left, ad->mad_Box.Top, ad->mad_Box.Width, ad->mad_Box.Height,
                    ad->mad_MinMax.MinWidth, ad->mad_MinMax.MinHeight, ad->mad_MinMax.MaxWidth,
                    ad->mad_MinMax.MaxHeight, (unsigned long)ad->mad_Flags, (int)ad->mad_InputMode);
    } else {
        qrx_mos_log(m, "MUI tree: %*s%s %p", depth * 2, "", name, (void *)o);
    }
    if (depth > 30 || !GetAttr(MUIA_Group_ChildList, o, (IPTR *)&l) || !l)
        return;
    st = l->lh_Head;
    while ((c = NextObject(&st)) != NULL)
        tree_dump(m, c, depth + 1);
}

static void tree_dump_app(qrx_mos_t *m, Object *app)
{
    static time_t first;
    static int done;
    const char *e = getenv("QRX_MOS_MUITREE");
    struct List *l = NULL;
    Object *w, *root;
    APTR st;
    if (!e || done || !strcmp(e, "exit"))
        return;
    if (!first)
        first = time(NULL);
    if (time(NULL) - first < atoi(e))
        return;
    done = 1;
    if (!GetAttr(MUIA_Application_WindowList, app, (IPTR *)&l) || !l)
        return;
    st = l->lh_Head;
    while ((w = NextObject(&st)) != NULL) {
        root = NULL;
        GetAttr(MUIA_Window_RootObject, w, (IPTR *)&root);
        qrx_mos_log(m, "MUI tree: window %p", (void *)w);
        if (root)
            tree_dump(m, root, 1);
    }
}

/* Zune's Scrollgroup.mui built as an external class has no OM_GET in its dispatcher (an AROS
 * bug: OM_GET is missing from scrollgroup.conf's method list; aros-5b5fd4c-qrx-zune-scrollgroup.patch
 * fixes it), so MUIA_Scrollgroup_Contents, _VertBar and _HorizBar read as 0.  Scrollgroup's
 * OM_NEW makes one group with the contents, the vertical bar, the horizontal bar and the button,
 * in that order: the bridge answers from there when Zune does not. */
#define SG_CONTENTS 0x80421261u
#define SG_VERTBAR 0x8042cdc0u
#define SG_HORIZBAR 0x8042b63du
static int sg_get(Object *o, uint32_t attr, IPTR *v)
{
    struct IClass *k;
    struct List *l = NULL;
    Object *grp, *c;
    APTR st;
    int want = attr == SG_CONTENTS ? 0 : attr == SG_VERTBAR ? 1 : attr == SG_HORIZBAR ? 2 : -1, n;
    if (want < 0 || !o)
        return 0;
    for (k = OCLASS(o); k; k = k->cl_Super)
        if (k->cl_ID && !strcmp((const char *)k->cl_ID, "Scrollgroup.mui"))
            break;
    if (!k || !GetAttr(MUIA_Group_ChildList, o, (IPTR *)&l) || !l)
        return 0;
    st = l->lh_Head;
    if (!(grp = NextObject(&st)) || !GetAttr(MUIA_Group_ChildList, grp, (IPTR *)&l) || !l)
        return 0;
    st = l->lh_Head;
    for (n = 0; (c = NextObject(&st)) != NULL; n++)
        if (n == want) {
            *v = (IPTR)c;
            return 1;
        }
    return 0;
}

/* MUIM_List_Display (entry, array, entry_pos, preparses): the arrays hold string pointers, one a
 * column; array[-1] is the entry's position (an integer, never copied back).  The guest sees
 * arrays of 32-bit pointers, Zune arrays of host pointers; each side gets its own and what the
 * other side wrote is copied back.  Zune's preparses have room for the columns and 10 more, its
 * strings array for the columns only: Zune's own strings (format preparses) are copied from the
 * first LD_SAFE preparses, strings outside guest memory in the strings array are not followed. */
#define LD_N 32
#define LD_SAFE 10
static uint32_t tmp_alloc(qrx_mos_t *m, uint32_t size);

static uint32_t ld_str_to_guest(qrx_mos_t *m, IPTR v, int col)
{
    const char *p = (const char *)v;
    uint32_t g, n;
    if (col < 0)
        return (uint32_t)v;
    if (!v || col >= LD_SAFE || ((const uint8_t *)p >= m->mem && (const uint8_t *)p < m->mem + m->mem_size))
        return hook_arg(m, v);
    n = (uint32_t)strlen(p) + 1;          /* a string of Zune's own: copied for the call */
    if (!(g = tmp_alloc(m, n)))
        return 0;
    memcpy(m->mem + g, p, n);
    return g;
}

/* guest array (pointing at column 0, 4 bytes before it the preparse) -> host array */
static void ld_in(qrx_mos_t *m, uint32_t ga, IPTR *h)
{
    int i;
    for (i = -1; i < LD_N; i++) {
        uint32_t v = ga && qrx_mos_valid(m, ga + 4u * (uint32_t)i, 4) ? RD32(ga + 4u * (uint32_t)i) : 0;
        h[i + 1] = i < 0 ? (IPTR)v : v ? (IPTR)G(v) : 0;
    }
}

static IPTR ld_do(qrx_mos_t *m, Object *o, struct IClass *super, uint32_t msg)
{
    IPTR ha[LD_N + 1], hp[LD_N + 1], ha0[LD_N + 1], hp0[LD_N + 1], a[5], r;
    uint32_t ge = RD32(msg + 4), ga = RD32(msg + 8), gp = RD32(msg + 16);
    int i;
    ld_in(m, ga, ha);
    ld_in(m, gp, hp);
    memcpy(ha0, ha, sizeof(ha));
    memcpy(hp0, hp, sizeof(hp));
    a[0] = QRX_MUIM_List_Display;
    a[1] = ge >= 0x1000u ? (IPTR)G(ge) : ge;   /* entries go to Zune as host pointers */
    a[2] = ga ? (IPTR)&ha[1] : 0;
    a[3] = (IPTR)(SIPTR)(int32_t)RD32(msg + 12);
    a[4] = gp ? (IPTR)&hp[1] : 0;
    r = send(o, super, (Msg)a);
    for (i = 0; i < LD_N; i++) {   /* only what Zune wrote: strings in guest memory or its own */
        if (ga && ha[i + 1] != ha0[i + 1] && qrx_mos_valid(m, ga + 4u * (uint32_t)i, 4))
            WR32(ga + 4u * (uint32_t)i, ld_str_to_guest(m, ha[i + 1], i));
        if (gp && hp[i + 1] != hp0[i + 1] && qrx_mos_valid(m, gp + 4u * (uint32_t)i, 4))
            WR32(gp + 4u * (uint32_t)i, ld_str_to_guest(m, hp[i + 1], i));
    }
    return r;
}

/* Zune's message -> the guest's: guest copies of both arrays (with the preparse slot before
 * column 0), and the values they started with, to see what the program wrote */
static uint32_t ld_arr_to_guest(qrx_mos_t *m, IPTR *h, int with_pos)
{
    uint32_t g = tmp_alloc(m, 2u * (LD_N + 1) * 4u);
    int i;
    if (!g || !h)
        return 0;
    for (i = -1; i < LD_N; i++) {
        /* Zune's strings array has room for the columns only (data->strings is 10 into its
         * memory): past them the values are not Zune's, so they are never followed */
        uint32_t v = i < 0 ? (with_pos ? (uint32_t)h[-1] : 0) : ld_str_to_guest(m, h[i], with_pos ? LD_SAFE : i);
        WR32(g + 4u * (uint32_t)(i + 1), v);
        WR32(g + 4u * (LD_N + 1) + 4u * (uint32_t)(i + 1), v);
    }
    return g + 4u;
}

static void ld_arr_back(qrx_mos_t *m, uint32_t g, IPTR *h)
{
    int i;
    if (!g || !h)
        return;
    for (i = 0; i < LD_N; i++) {
        uint32_t v = RD32(g + 4u * (uint32_t)i), v0 = RD32(g + 4u * (LD_N + 1) + 4u * (uint32_t)i);
        if (v != v0)
            h[i] = (IPTR)list_str_to_host(m, v);
    }
}

/* after Zune worked on its own arrays: the guest's copies (and the values they are compared
 * with) follow, so only what the program writes afterwards goes back */
static void ld_arr_sync(qrx_mos_t *m, uint32_t g, IPTR *h, int strings)
{
    int i;
    if (!g || !h)
        return;
    for (i = 0; i < LD_N; i++) {
        uint32_t v0 = RD32(g + 4u * (LD_N + 1) + 4u * (uint32_t)i), v;
        if (h[i] == (v0 ? (IPTR)G(v0) : 0))
            continue;
        v = ld_str_to_guest(m, h[i], strings ? LD_SAFE : i);
        WR32(g + 4u * (uint32_t)i, v);
        WR32(g + 4u * (LD_N + 1) + 4u * (uint32_t)i, v);
    }
}

/* MUIM_Dataspace_Find's result for the program: the data (Zune keeps its length in the ULONG
 * before it) copied into guest memory.  The copies stay (a program may keep the pointer while the
 * dataspace lives); one of the same address and length is reused. */
#define DS_COPIES 64
static uint32_t ds_copy(qrx_mos_t *m, const uint8_t *data)
{
    static struct { const uint8_t *h; uint32_t len, g; } c[DS_COPIES];
    static unsigned next;
    uint32_t len = ((const ULONG *)data)[-1], g;
    unsigned i;
    if (!len || len > (16u << 20))
        return 0;
    for (i = 0; i < DS_COPIES; i++)
        if (c[i].h == data && c[i].len == len && c[i].g)
            break;
    if (i < DS_COPIES) {
        g = c[i].g;
    } else {
        if (!(g = qrx_mos_alloc(m, len, 0)))
            return 0;
        i = next++ % DS_COPIES;
        c[i].h = data;
        c[i].len = len;
        c[i].g = g;
    }
    memcpy(G(g), data, len);
    return g;
}

static IPTR do_method(qrx_mos_t *m, Object *o, uint32_t msg, struct IClass *super)
{
    uint32_t id = RD32(msg), i;
    IPTR a[24];

    memset(a, 0, sizeof(a));
    a[0] = id;
    switch (id) {
    case 0x105u:   /* OM_ADDTAIL(opat_List): the guest list takes the proxy's MinNode, as
                    * rootclass links an object's own node (DOpus 5 keeps its images so) */
    case 0x106u: { /* OM_REMOVE */
        uint32_t node = proxy(m, o), list = RD32(msg + 4), succ, pred;
        if (!node)
            return 0;
        node -= 12u;
        if (id == 0x105u) {
            if (!qrx_mos_valid(m, list, 12))
                return 0;
            pred = RD32(list + 8);
            WR32(node, list + 4);
            WR32(node + 4, pred);
            WR32(pred, node);
            WR32(list + 8, node);
        } else if ((succ = RD32(node)) != 0 && (pred = RD32(node + 4)) != 0) {
            WR32(pred, succ);
            WR32(succ + 4, pred);
            WR32(node, 0);
            WR32(node + 4, 0);
        }
        return 0;
    }
    case OM_NEW:
    case OM_SET:
    case OM_UPDATE: {
        /* opSet: MethodID, ops_AttrList, ops_GInfo (opUpdate: opu_Flags) */
        struct TagItem *t = tags_to_host(m, RD32(msg + 4));
        IPTR r;
        if (!t)
            return 0;
        a[1] = (IPTR)t;
        a[2] = 0;
        a[3] = id == OM_UPDATE ? RD32(msg + 12) : 0;
        r = send(o, super, (Msg)a);
        free(t);
        return r;
    }
    case OM_GET: {
        uint32_t attr = RD32(msg + 4), store = RD32(msg + 8);
        IPTR v = 0, r;
        a[1] = attr;
        a[2] = (IPTR)&v;
        r = send(o, super, (Msg)a);
        if (!r)
            r = sg_get(o, attr, &v);
        if (store && r)
            WR32(store, value_to_guest(m, attr, v));
        return r;
    }
    case OM_DISPOSE:
        return send(o, super, (Msg)a);
    case QRX_MUIM_List_Display:
        return ld_do(m, o, super, msg);
    case QRX_MUIM_Window_AddEventHandler:
    case QRX_MUIM_Window_RemEventHandler:
        a[1] = (IPTR)host_ehn(m, RD32(msg + 4), id == QRX_MUIM_Window_AddEventHandler);
        if (!a[1])
            return 0;
        break;
    case OM_ADDMEMBER:
    case OM_REMMEMBER:
        a[1] = (IPTR)host_obj(m, RD32(msg + 4));
        break;
    case QRX_MUIM_Set:
    case QRX_MUIM_NoNotifySet:
        a[1] = RD32(msg + 4);
        a[2] = value_to_host(m, (uint32_t)a[1], RD32(msg + 8));
        break;
    case QRX_MUIM_Notify: {
        /* TrigAttr, TrigVal, DestObj, FollowParams, then the method */
        uint32_t attr = RD32(msg + 4), val = RD32(msg + 8), dest = RD32(msg + 12);
        uint32_t n = RD32(msg + 16);
        a[1] = attr;
        a[2] = (val == MUIV_EveryTime) ? (IPTR)MUIV_EveryTime : value_to_host(m, attr, val);
        a[3] = (dest >= 0x1000u) ? (IPTR)host_obj(m, dest) : (IPTR)(SIPTR)(int32_t)dest;
        a[4] = n;
        if (n > 16)
            n = 16;
        if (qrx_mos_env_on("QRX_MOS_MUILOG"))
            qrx_mos_log(m, "MUI: Notify attr %08x val %08x dest %08x n %u: %08x %08x %08x %08x", attr, val,
                        dest, n, RD32(msg + 20), RD32(msg + 24), RD32(msg + 28), RD32(msg + 32));
        method_to_host(m, msg + 20, n, a + 5);
        break;
    }
    case 0xF76B0239u: {        /* MUIM_TheBar_Notify(ID, TrigAttr, TrigVal, DestObj, FollowParams, ...) */
        /* TheBar does a MUIM_Notify on the button: done here, so the destination and the
         * method are translated like any other notification (LumiSnap's toolbar did nothing) */
        uint32_t attr = RD32(msg + 8), val = RD32(msg + 12), dest = RD32(msg + 16), n = RD32(msg + 20);
        Object *b = (Object *)DoMethod(o, 0xF76B0231u, (IPTR)RD32(msg + 4));   /* GetObject */
        if (qrx_mos_env_on("QRX_MOS_MUILOG"))
            qrx_mos_log(m, "MUI: TheBar_Notify button %u -> %p, dest %08x n %u: %08x %08x %08x", RD32(msg + 4),
                        (void *)b, dest, n, RD32(msg + 24), RD32(msg + 28), RD32(msg + 32));
        if (!b)
            return 0;
        if (n > 16)
            n = 16;
        a[0] = QRX_MUIM_Notify;
        a[1] = attr;
        a[2] = (val == MUIV_EveryTime) ? (IPTR)MUIV_EveryTime : value_to_host(m, attr, val);
        a[3] = (dest >= 0x1000u) ? (IPTR)host_obj(m, dest) : (IPTR)(SIPTR)(int32_t)dest;
        a[4] = n;
        method_to_host(m, msg + 24, n, a + 5);
        return DoMethodA(b, (Msg)a);
    }
    case 0xF76B023Au: {        /* MUIM_TheBar_KillNotify(ID, TrigAttr, DestObj) */
        uint32_t dest = RD32(msg + 12);
        Object *b = (Object *)DoMethod(o, 0xF76B0231u, (IPTR)RD32(msg + 4));
        if (!b)
            return 0;
        if (!dest)
            return DoMethod(b, 0x8042d240u, (IPTR)RD32(msg + 8));               /* KillNotify */
        return DoMethod(b, 0x8042b145u, (IPTR)RD32(msg + 8), (IPTR)host_obj(m, dest)); /* KillNotifyObj */
    }
    case QRX_MUIM_Application_PushMethod: {
        /* DestObj, Count (low 4 bits; MUIV_PushMethod_Delay and flags above), then the
         * method: Zune keeps a copy and sends it later, so it must be all host values */
        uint32_t dest = RD32(msg + 4), cnt = RD32(msg + 8), n = cnt & 0xFu;
        a[1] = (IPTR)host_obj(m, dest);
        if (!a[1])
            return 0;
        a[2] = cnt;
        method_to_host(m, msg + 12, n, a + 3);
        break;
    }
    case QRX_MUIM_CallHook:
        a[1] = (IPTR)host_hook(m, RD32(msg + 4), 1, 0);
        for (i = 2; i < 10; i++)
            a[i] = RD32(msg + i * 4);
        break;
    case 0x8042f099u:          /* MUIM_Application_AddInputHandler(ihnode) */
        return ihn_add(m, o, RD32(msg + 4));
    case 0x8042e7afu:          /* MUIM_Application_RemInputHandler(ihnode) */
        return ihn_rem(m, RD32(msg + 4));
    case 0x8042d0f5u:          /* MUIM_Application_Input(&sigs): NewInput's older form, sigs only out */
    case QRX_MUIM_Application_NewInput: {
        uint32_t sp = RD32(msg + 4), hsig;
        uint32_t in = sp && id == QRX_MUIM_Application_NewInput ? RD32(sp) : 0;
        mapp_t *ap = app_of(m, o);
        ULONG hs = 0;
        IPTR r;
        int timers = 0;
        if (!ap)        /* an application of a custom class (OWB's): made with NewObject */
            ap = register_app(m, o);
        if (ap) {
            hs = ap->received;
            ap->received = 0;
        }
        a[1] = (IPTR)&hs;
        if (qrx_mos_env_on("QRX_MOS_MUISIGLOG") && hs) {
            qrx_mos_log(m, "MUI: NewInput with host signals %08lx", (unsigned long)hs);
            qrx_mos_gui_peek_foreign(m);
        }
        r = send(o, super, (Msg)a);
        tree_dump_app(m, o);
        if (r && qrx_mos_env_on("QRX_MOS_MUILOG"))
            qrx_mos_log(m, "MUI: NewInput returns 0x%08lx", (unsigned long)r);
        if (qrx_mos_env_on("QRX_MOS_MUISIGLOG"))
            qrx_mos_log(m, "MUI: NewInput -> wait for %08lx (task %08lx)", (unsigned long)hs,
                        (unsigned long)FindTask(NULL)->tc_SigRecvd);
        ihn_run(m, o, in);
        hsig = ihn_sigs(m, o, &timers);
        if (ap) {
            ap->host_mask = hs;
            if (sp)
                WR32(sp, (hs || timers ? (1u << ap->guest_bit) : 0u) | hsig);
        }
        return r;
    }
    case QRX_MUIM_Window_SetCycleChain:
        for (i = 1; i < 23; i++) {
            uint32_t v = RD32(msg + i * 4);
            a[i] = (IPTR)host_obj(m, v);
            if (!v)
                break;
        }
        break;
    case QRX_MUIM_List_InsertSingle:   /* Entry, Pos */
    case NL_M_InsertSingle:
        a[1] = (IPTR)G(RD32(msg + 4));
        a[2] = (IPTR)(SIPTR)(int32_t)RD32(msg + 8);
        if (qrx_mos_env_on("QRX_MOS_MUILOG")) {
            char t[40] = "";
            IPTR r, n = 0;
            if (RD32(msg + 4) && qrx_mos_valid(m, RD32(msg + 4), 1))
                qrx_mos_str(m, RD32(msg + 4), t, sizeof(t));
            r = send(o, super, (Msg)a);
            GetAttr(MUIA_List_Entries, o, &n);
            qrx_mos_log(m, "MUI: InsertSingle \"%s\" at %ld -> %ld, %ld entries", t, (long)(SIPTR)a[2],
                        (long)r, (long)n);
            return r;
        }
        break;
    case QRX_MUIM_List_Insert:         /* Entries, Count, Pos */
    case NL_M_Insert: {                /* (NList: and Flags) */
        uint32_t ents = RD32(msg + 4);
        int32_t cnt = (int32_t)RD32(msg + 8);
        uint32_t k, n = cnt < 0 ? 0 : (uint32_t)cnt;
        IPTR *arr;
        if (cnt < 0)
            while (n < 65536 && RD32(ents + n * 4))
                n++;
        arr = (IPTR *)keep(m, (n + 1) * sizeof(IPTR));
        for (k = 0; arr && k < n; k++)
            arr[k] = (IPTR)G(RD32(ents + k * 4));
        a[1] = (IPTR)arr;
        a[2] = (IPTR)(SIPTR)cnt;
        a[3] = (IPTR)(SIPTR)(int32_t)RD32(msg + 12);
        if (id == NL_M_Insert)
            a[4] = RD32(msg + 16);
        break;
    }
    case QRX_MUIM_List_GetEntry:       /* Pos, APTR *Entry */
    case NL_M_GetEntry: {
        IPTR e = 0, r;
        uint32_t store = RD32(msg + 8);
        a[1] = (IPTR)(SIPTR)(int32_t)RD32(msg + 4);
        a[2] = (IPTR)&e;
        r = send(o, super, (Msg)a);
        if (store) {
            uint8_t *p = (uint8_t *)e;
            WR32(store, (p >= m->mem && p < m->mem + m->mem_size) ? (uint32_t)(p - m->mem) : 0u);
        }
        return r;
    }
    case QRX_MUIM_AskMinMax: {         /* struct MUI_MinMax *: six WORDs */
        struct MUI_MinMax mm;
        uint32_t g = RD32(msg + 4);
        IPTR r;
        if (!g)
            return 0;
        mm.MinWidth = (WORD)RD16(g); mm.MinHeight = (WORD)RD16(g + 2);
        mm.MaxWidth = (WORD)RD16(g + 4); mm.MaxHeight = (WORD)RD16(g + 6);
        mm.DefWidth = (WORD)RD16(g + 8); mm.DefHeight = (WORD)RD16(g + 10);
        a[1] = (IPTR)&mm;
        r = send(o, super, (Msg)a);
        WR16(g, mm.MinWidth); WR16(g + 2, mm.MinHeight);
        WR16(g + 4, mm.MaxWidth); WR16(g + 6, mm.MaxHeight);
        WR16(g + 8, mm.DefWidth); WR16(g + 10, mm.DefHeight);
        return r;
    }
    case QRX_MUIM_Draw:
    case QRX_MUIM_Cleanup:
    case QRX_MUIM_Show:
    case QRX_MUIM_Hide:
        a[1] = RD32(msg + 4);   /* Draw: flags */
        break;
    case QRX_MUIM_Dataspace_Add: {   /* data, len, id: Zune copies the program's data */
        uint32_t d = RD32(msg + 4), len = RD32(msg + 8);
        if (!len || !qrx_mos_valid(m, d, len))
            return 0;
        a[1] = (IPTR)G(d);
        a[2] = len;
        a[3] = RD32(msg + 12);
        break;
    }
    case QRX_MUIM_Dataspace_Find: {  /* id: the data in Zune's memory, the program gets a copy */
        IPTR r;
        a[1] = RD32(msg + 4);
        r = send(o, super, (Msg)a);
        return r ? (IPTR)ds_copy(m, (const uint8_t *)r) : 0;
    }
    case QRX_MUIM_Dataspace_Remove:  /* id */
        a[1] = RD32(msg + 4);
        break;
    default:
        /* Unknown methods: up to 8 arguments, objects and text translated.
         * (A guest method's argument count is not known here.) */
        for (i = 1; i < 9; i++) {
            uint32_t v = RD32(msg + i * 4);
            Object *h = host_obj(m, v);
            a[i] = h ? (IPTR)h : (looks_like_string(m, v) ? (IPTR)G(v) : num(v));
        }
        if (m->trace)
            qrx_mos_log(m, "MUI method 0x%08x passed with generic arguments", id);
        break;
    }
    return send(o, super, (Msg)a);
}

static uint32_t ret_to_guest(qrx_mos_t *m, IPTR r)
{
    uint32_t p = proxy_if_known(m, (Object *)r);
    if (p)
        return p;
    /* a host pointer into the guest's memory (an entry NList's Construct passed back, LumiFTP's
     * lists): its guest address, not the pointer cut to 32 bits */
    if (r && (uint8_t *)r > m->mem && (uint8_t *)r < m->mem + m->mem_size)
        return (uint32_t)((uint8_t *)r - m->mem);
    return (uint32_t)r;
}

/* ------------------------------------------------------------- Process.mui */

/* a tag's value in a guest tag list, or def */
static uint32_t gtag(qrx_mos_t *m, uint32_t list, uint32_t tag, uint32_t def)
{
    uint32_t guard = 0;
    while (list && guard++ < 4096 && qrx_mos_valid(m, list, 8)) {
        uint32_t t = RD32(list), d = RD32(list + 4);
        if (t == TAG_DONE)
            break;
        if (t == TAG_MORE) { list = d; continue; }
        if (t == TAG_SKIP) { list += 8 * (d + 1); continue; }
        if (t == tag)
            return d;
        list += 8;
    }
    return def;
}

static proc_t *proc_of(qrx_mos_t *m, Object *o)
{
    mui_t *s = (mui_t *)m->mui;
    int i;
    for (i = 0; s && o && i < MAX_PROC; i++)
        if (s->proc[i].o == o)
            return &s->proc[i];
    return NULL;
}

/* the process task is still there */
static int proc_alive(qrx_mos_t *m, proc_t *p)
{
    uint32_t i;
    if (!p->task)
        return 0;
    for (i = 0; i < QRX_MOS_MAX_TASKS; i++)
        if (m->tasks[i].state != QRX_MOS_TASK_FREE && m->tasks[i].process == p->task)
            return 1;
    p->task = 0;
    return 0;
}

static int proc_ended(qrx_mos_t *m, void *arg)
{
    return !proc_alive(m, (proc_t *)arg);
}

static uint32_t proc_launch(qrx_mos_t *m, proc_t *p)
{
    mui_t *s = (mui_t *)m->mui;
    char name[64] = "MUI process";
    if (proc_alive(m, p))
        return 1;
    if (!s->proc_stub) {
        s->proc_stub = qrx_mos_alloc(m, 16, MEMF_CLEAR);
        if (!s->proc_stub)
            return 0;
        if (m->cpu68_run) {                 /* QRXOS3: a 68k JMP into the service */
            WR16(s->proc_stub, 0x4EF9);
            WR32(s->proc_stub + 2, QRX_MOS_MAGIC_SVC + QRX_MOS_SVC_SPARE0);
        } else {
            WR16(s->proc_stub, 0xFF00);     /* TRAP_LIB */
            WR32(s->proc_stub + 4, QRX_MOS_MAGIC_SVC + QRX_MOS_SVC_SPARE0);
        }
    }
    WR32(p->kill, 0);
    if (p->name)
        qrx_mos_str(m, p->name, name, sizeof(name));
    p->killing = 0;
    p->task = qrx_mos_spawn(m, s->proc_stub, 0, name, p->stack, 0);
    if (!p->task) {
        qrx_mos_log(m, "Process.mui \"%s\": no task", name);
        return 0;
    }
    qrx_mos_wr8(m, p->task + 9, (uint8_t)p->pri);   /* ln_Pri */
    return 1;
}

/* a new Process object (or one of a sub class): its record, launched unless AutoLaunch is off */
static void proc_new(qrx_mos_t *m, Object *o, uint32_t gobj, uint32_t tags)
{
    mui_t *s = (mui_t *)m->mui;
    proc_t *p = NULL;
    int i;
    for (i = 0; s && i < MAX_PROC; i++)
        if (!s->proc[i].o) {
            p = &s->proc[i];
            break;
        }
    if (!p) {
        qrx_mos_log(m, "Process.mui: all %d process slots in use", MAX_PROC);
        return;
    }
    memset(p, 0, sizeof(*p));
    p->kill = qrx_mos_alloc(m, 16, MEMF_CLEAR);
    p->msg = qrx_mos_alloc(m, 16, MEMF_CLEAR);
    if (!p->kill || !p->msg)
        return;
    p->o = o;
    p->gobj = gobj;
    p->src = gtag(m, tags, QRX_MUIA_Process_SourceObject, gobj);     /* (none: the object itself) */
    p->srccls = gtag(m, tags, QRX_MUIA_Process_SourceClass, 0);
    p->name = gtag(m, tags, QRX_MUIA_Process_Name, 0);
    p->pri = gtag(m, tags, QRX_MUIA_Process_Priority, 0);
    p->stack = gtag(m, tags, QRX_MUIA_Process_StackSize, 40000);
    if (gtag(m, tags, QRX_MUIA_Process_AutoLaunch, 1))
        proc_launch(m, p);
}

/* the object goes: stop its task (without waiting), forget the record */
static void proc_drop(qrx_mos_t *m, proc_t *p)
{
    if (proc_alive(m, p)) {
        WR32(p->kill, 1);
        qrx_mos_signal(m, p->task, 1u << 12);       /* SIGBREAKF_CTRL_C */
    }
    p->o = NULL;
}

/* Process.mui's methods (and OM_GET of MUIA_Process_Task); 1 when handled, the result in *r */
static int proc_method(qrx_mos_t *m, proc_t *p, uint32_t gmsg, uint32_t *r)
{
    uint32_t id = RD32(gmsg);
    *r = 0;
    switch (id) {
    case QRX_MUIM_Process_Launch:
        *r = proc_launch(m, p);
        return 1;
    case QRX_MUIM_Process_Signal:
        if (proc_alive(m, p))
            qrx_mos_signal(m, p->task, RD32(gmsg + 4));
        return 1;
    case QRX_MUIM_Process_Kill: {
        int32_t maxdelay = (int32_t)RD32(gmsg + 4);   /* ticks; 0: wait as long as it takes */
        uint64_t now = qrx_mos_now_ms();
        WR32(p->kill, 1);
        if (!proc_alive(m, p)) {
            p->killing = 0;
            *r = 1;
            return 1;
        }
        qrx_mos_signal(m, p->task, 1u << 12);         /* SIGBREAKF_CTRL_C */
        if (!p->killing) {
            p->killing = 1;
            p->kill_until = maxdelay > 0 ? now + (uint64_t)maxdelay * 20u : 0;
        }
        if (p->kill_until && now >= p->kill_until) {
            p->killing = 0;
            return 1;                                   /* FALSE: still running */
        }
        if (qrx_mos_can_block(m)) {                     /* look again in 20 ms (the call runs again) */
            m->block = QRX_MOS_BLOCK_SIGNALS;
            m->block_arg = 0;
            m->block_until = now + 20u;
            return 1;
        }
        /* inside a nested call (a sub class's DoSuperMethod comes through CallHookPkt): the
         * other tasks run here until the process has ended (qrx_mos_nested_until) */
        p->killing = 0;
        *r = qrx_mos_nested_until(m, proc_ended, p, p->kill_until) || !proc_alive(m, p);
        return 1;
    }
    case OM_GET:
        if (RD32(gmsg + 4) != QRX_MUIA_Process_Task)
            return 0;
        if (RD32(gmsg + 8))
            WR32(RD32(gmsg + 8), proc_alive(m, p) ? p->task : 0);
        *r = 1;
        return 1;
    default:
        return 0;
    }
}

/* A process task's first instruction (its entry is the proc_stub): straight into the guest
 * dispatcher of the source (or MUIA_Process_SourceClass), returning to the task's end. */
uint32_t qrx_mos_mui_process_entry(qrx_mos_t *m)
{
    mui_t *s = (mui_t *)m->mui;
    proc_t *p = NULL;
    uint32_t hook = 0, entry;
    int i;
    for (i = 0; s && i < MAX_PROC; i++)
        if (s->proc[i].o && s->proc[i].task == m->process) {
            p = &s->proc[i];
            break;
        }
    m->ppc.cpu.lr = QRX_MOS_MAGIC_SVC + QRX_MOS_SVC_EXIT;
    m->ppc.cpu.pc = QRX_MOS_MAGIC_SVC + QRX_MOS_SVC_EXIT;   /* (nothing to run: the task ends) */
    m->jumped = 1;
    if (!p)
        return 0;
    if (p->srccls) {
        hook = p->srccls;
    } else {
        Object *h = host_obj(m, p->src);
        gcls_t *c = h ? cls_of_host(m, OCLASS(h)) : NULL;
        if (c)
            hook = c->guest_cls;
    }
    if (!hook) {
        qrx_mos_log(m, "Process.mui: the source object 0x%08x has no class of the program", p->src);
        return 0;
    }
    WR32(p->msg, QRX_MUIM_Process_Process);
    WR32(p->msg + 4, p->kill);
    WR32(p->msg + 8, p->gobj);
    entry = RD32(hook + 8);
    if (m->cpu68_run) {                                 /* QRXOS3: the 68k dispatcher, A0 A2 A1;
                                                         * its RTS returns to the task's end */
        m->ppc.cpu.gpr[QRX_M68_A(0)] = hook;
        m->ppc.cpu.gpr[QRX_M68_A(2)] = p->src;
        m->ppc.cpu.gpr[QRX_M68_A(1)] = p->msg;
        m->ppc.cpu.pc = entry;
    } else if ((RD16(entry) & 0xFFF0u) == 0xFF00u) {    /* MorphOS: EmulLibEntry, A0 A2 A1 */
        qrx_mos_setreg(m, QRX_MOS_EH_A(0), hook);
        qrx_mos_setreg(m, QRX_MOS_EH_A(2), p->src);
        qrx_mos_setreg(m, QRX_MOS_EH_A(1), p->msg);
        m->ppc.cpu.pc = RD32(entry + 4);
    } else if (m->ext_magic) {                          /* AmigaOS 4: (class, object, message) */
        m->ppc.cpu.gpr[3] = hook;
        m->ppc.cpu.gpr[4] = p->src;
        m->ppc.cpu.gpr[5] = p->msg;
        m->ppc.cpu.pc = entry;
    } else {
        qrx_mos_log(m, "Process.mui: 68k dispatcher at 0x%08x cannot run", entry);
    }
    return 0;
}

/* DoSuperMethodA from the guest dispatcher of custom class c */
static uint32_t super_dispatch(qrx_mos_t *m, gcls_t *c, uint32_t obj, uint32_t msg)
{
    mui_t *s = (mui_t *)m->mui;
    struct IClass *hcl = c->host->mcc_Class;
    uint32_t id = RD32(msg);
    pend_t *p = NULL;
    Object *o;
    IPTR r;
    int i;

    if (id == OM_NEW) {
        /* obj is the class the object is made of */
        gcls_t *t = cls_of_guest(m, obj);
        o = (Object *)(t ? t->host->mcc_Class : hcl);
    } else {
        o = host_obj(m, obj);
    }
    if (!o) {
        qrx_mos_log(m, "DoSuperMethod(0x%08x) on 0x%08x: not a QRXMorphOS object", id, obj);
        return 0;
    }
    if (c->process && id != OM_NEW) {                  /* Process.mui's part of the class */
        proc_t *pr = proc_of(m, o);
        uint32_t pr_r;
        if (pr && id == OM_DISPOSE)
            proc_drop(m, pr);
        else if (pr && proc_method(m, pr, msg, &pr_r))
            return pr_r;
    }
    for (i = s->npend - 1; i >= 0; i--)
        if (s->pend[i].gmsg == msg) {
            p = &s->pend[i];
            break;
        }
    if (p) {
        /* the message Zune sent, passed on: Zune's own message goes on */
        p->super_called = 1;
        if (id == QRX_MUIM_AskMinMax) {
            uint32_t g = RD32(msg + 4);
            struct MUI_MinMax *mm = ((struct MUIP_AskMinMax *)p->hmsg)->MinMaxInfo;
            r = DoSuperMethodA(hcl, o, p->hmsg);
            if (qrx_mos_env_on("QRX_MOS_MUILOG"))
                qrx_mos_log(m, "MUI: AskMinMax super of 0x%08x: min %dx%d max %dx%d def %dx%d", obj,
                            mm->MinWidth, mm->MinHeight, mm->MaxWidth, mm->MaxHeight, mm->DefWidth, mm->DefHeight);
            WR16(g, mm->MinWidth); WR16(g + 2, mm->MinHeight);
            WR16(g + 4, mm->MaxWidth); WR16(g + 6, mm->MaxHeight);
            WR16(g + 8, mm->DefWidth); WR16(g + 10, mm->DefHeight);
        } else {
            r = DoSuperMethodA(hcl, o, p->hmsg);
            if (id == QRX_MUIM_Draw)   /* Area turns MADF_DRAWALL into MADF_DRAWOBJECT */
                WR32(msg + 4, (uint32_t)((IPTR *)p->hmsg)[1]);
            if (id == QRX_MUIM_List_Display) {   /* what Zune's List wrote, for the program too */
                ld_arr_sync(m, RD32(msg + 8), (IPTR *)((struct MUIP_List_Display *)p->hmsg)->array, 1);
                ld_arr_sync(m, RD32(msg + 16), (IPTR *)((struct MUIP_List_Display *)p->hmsg)->preparses, 0);
            }
            if (id == NL_M_Display || id == NLT_M_Display) {
                ld_arr_sync(m, RD32(msg + 12), (IPTR *)((IPTR *)p->hmsg)[3], 1);
                ld_arr_sync(m, RD32(msg + 16), (IPTR *)((IPTR *)p->hmsg)[4], 0);
            }
        }
    } else if (id == OM_NEW) {
        /* DoSuperNew: the dispatcher's own opSet (its tags, TAG_MORE to the original ones) instead
         * of the one Zune passed; the innermost pending OM_NEW is the call it answers */
        struct opSet ops;
        struct TagItem *t = tags_to_host(m, RD32(msg + 4));
        for (i = s->npend - 1; i >= 0; i--)
            if (s->pend[i].hmsg && s->pend[i].hmsg->MethodID == OM_NEW) {
                p = &s->pend[i];
                break;
            }
        if (!t)
            return 0;
        ops.MethodID = OM_NEW;
        ops.ops_AttrList = t;
        ops.ops_GInfo = p ? ((struct opSet *)p->hmsg)->ops_GInfo : NULL;
        if (p)
            p->super_called = 1;
        r = DoSuperMethodA(hcl, o, (Msg)&ops);
        if (qrx_mos_env_on("QRX_MOS_MUILOG"))   /* debugging: the tags a program class makes its object with */
            log_new_tags(m, "DoSuperNew", (const char *)hcl->cl_ID, (Object *)r, t);
        free(t);
    } else {
        uint32_t lr;
        if (lt_method(m, o, msg, hcl, &lr))
            return lr;
        r = do_method(m, o, msg, hcl);
    }
    if (p && lt_returns_node(id))          /* Zune's own call, passed on: the node's mirror */
        return lt_to_guest(m, r);
    if (id == OM_NEW) {
        uint32_t g = r ? proxy(m, (Object *)r) : 0;
        if (g && c->process && !proc_of(m, (Object *)r))
            proc_new(m, (Object *)r, g, RD32(msg + 4));
        return g;
    }
    if (id != OM_DISPOSE)
        sync_area(m, o, obj);   /* Setup gave it a RenderInfo, Show a RastPort... */
    return ret_to_guest(m, r);
}

uint32_t qrx_mos_boopsi_dispatch(qrx_mos_t *m, uint32_t cls, uint32_t obj, uint32_t msg)
{
    Object *o;
    gcls_t *c;
    static int log = -1;
    uint32_t rr;
    if (qrx_mos_reggae_dispatch(m, obj, msg, &rr))
        return rr;
    if (qrx_mos_dtpic_dispatch(m, obj, msg, &rr))
        return rr;
    if (!libs(m))
        return 0;
    if (log < 0)
        log = qrx_mos_env_on("QRX_MOS_MUILOG");   /* debugging: every method the program sends */
    if (log)
        qrx_mos_log(m, "MUI: DoMethod%s(0x%08x, 0x%08x, %08x %08x %08x)",
                    cls_of_super_proxy(m, cls) ? "SuperMethod" : "", obj, RD32(msg), RD32(msg + 4),
                    RD32(msg + 8), RD32(msg + 12));
    if ((c = cls_of_super_proxy(m, cls)) != NULL)
        return super_dispatch(m, c, obj, msg);
    o = host_obj(m, obj);
    if (!o) {
        qrx_mos_log(m, "DoMethod on 0x%08x: not a QRXMorphOS object", obj);
        return 0;
    }
    {
        proc_t *p = proc_of(m, o);
        uint32_t r;
        if (p && proc_method(m, p, msg, &r))
            return r;
        if (lt_method(m, o, msg, NULL, &r))
            return r;
    }
    {
        /* MUIM_FindUData and MUIM_FindObject answer with an object: one the program has not
         * seen yet (a menu item made by MUIO_MenustripNM...) gets its proxy here */
        uint32_t id = RD32(msg);
        IPTR r = do_method(m, o, msg, NULL);
        if (id == QRX_MUIM_Group_ExitChange && getenv("QRX_MOS_MUITREE") &&
            !strcmp(getenv("QRX_MOS_MUITREE"), "exit"))
            tree_dump(m, o, 0);   /* the group the program just changed */
        if (r && (id == 0x8042c196u || id == 0x8042038fu))
            return proxy(m, (Object *)r);
        return ret_to_guest(m, r);
    }
}

/* ---------------------------------------------------- custom classes */

/* debugging (QRX_MOS_MUILOG): the host tags an object was made with, by the host pointer the
 * QRX_MOS_MUITREE dump prints */
static void log_new_tags(qrx_mos_t *m, const char *how, const char *cls, Object *o, struct TagItem *t)
{
    int k;
    qrx_mos_log(m, "MUI: %s %s -> %p", how, cls ? cls : "?", (void *)o);
    for (k = 0; t && k < 64; k++) {
        if (t[k].ti_Tag == TAG_DONE)
            break;
        if (t[k].ti_Tag == TAG_MORE) {
            t = (struct TagItem *)t[k].ti_Data;
            k = -1;
            continue;
        }
        if ((attr_kind((uint32_t)t[k].ti_Tag) == MT_STR || attr_kind((uint32_t)t[k].ti_Tag) == MT_MIXED) &&
            t[k].ti_Data >= 0x100000u && t[k].ti_Data < (IPTR)-0x100000)
            qrx_mos_log(m, "MUI:   tag %08lx = \"%.60s\"", (unsigned long)t[k].ti_Tag, (const char *)t[k].ti_Data);
        else if (attr_kind((uint32_t)t[k].ti_Tag) == MT_STRARR && t[k].ti_Data) {
            const char *const *a = (const char *const *)t[k].ti_Data;
            qrx_mos_log(m, "MUI:   tag %08lx = [\"%.30s\", \"%.30s\"%s]", (unsigned long)t[k].ti_Tag,
                        a[0] ? a[0] : "(null)", a[0] && a[1] ? a[1] : "(null)", a[0] && a[1] && a[2] ? ", ..." : "");
        } else
            qrx_mos_log(m, "MUI:   tag %08lx = %08lx", (unsigned long)t[k].ti_Tag, (unsigned long)t[k].ti_Data);
    }
}

static uint32_t proxy_if_known(qrx_mos_t *m, Object *h)
{
    mui_t *s = (mui_t *)m->mui;
    uint32_t i;
    if (!s || !h)
        return 0;
    for (i = 0; i < MAX_MOBJ; i++)
        if (s->obj[i].host == h)
            return s->obj[i].guest;
    return 0;
}

/* a guest struct MUI_EventHandlerNode (MinNode, Reserved, Priority, Flags,
 * Object, Class, Events) and the host one Zune gets for it */
static struct MUI_EventHandlerNode *host_ehn(qrx_mos_t *m, uint32_t g, int create)
{
    mui_t *s = state(m);
    struct MUI_EventHandlerNode *h = NULL;
    gcls_t *c;
    int i, free_i = -1;
    if (!s || !g)
        return NULL;
    for (i = 0; i < MAX_EHN; i++) {
        if (s->ehn[i].guest == g) {
            h = s->ehn[i].host;
            break;
        }
        if (!s->ehn[i].guest && free_i < 0)
            free_i = i;
    }
    if (!h) {
        if (!create || free_i < 0 || !(h = (struct MUI_EventHandlerNode *)keep(m, sizeof(*h))))
            return NULL;
        s->ehn[free_i].guest = g;
        s->ehn[free_i].host = h;
    }
    h->ehn_Priority = (BYTE)qrx_mos_rd8(m, g + 9);
    h->ehn_Flags = RD16(g + 10);
    h->ehn_Object = host_obj(m, RD32(g + 12));
    c = cls_of_guest(m, RD32(g + 16));
    h->ehn_Class = c ? c->host->mcc_Class : NULL;
    h->ehn_Events = RD32(g + 20);
    if (qrx_mos_env_on("QRX_MOS_MUILOG"))
        qrx_mos_log(m, "MUI: event handler 0x%08x: priority %d flags %04x object 0x%08x class %p events %08lx",
                    g, h->ehn_Priority, h->ehn_Flags, RD32(g + 12), (void *)h->ehn_Class,
                    (unsigned long)h->ehn_Events);
    return h;
}

/* struct MUI_RenderInfo of the guest: WindowObject, Screen, DrawInfo, Pens,
 * Window, RastPort, Flags; then the pens (UWORD[MPEN_COUNT]) */
static uint32_t mri_mirror(qrx_mos_t *m, struct MUI_RenderInfo *h)
{
    mui_t *s = state(m);
    uint32_t g = 0, i;
    int k, free_k = -1;
    if (!s || !h)
        return 0;
    for (k = 0; k < MAX_MRI; k++) {
        if (s->mri[k].host == h) {
            g = s->mri[k].guest;
            break;
        }
        if (!s->mri[k].host && free_k < 0)
            free_k = k;
    }
    if (!g) {
        if (free_k < 0 || !(g = qrx_mos_alloc(m, 32 + MPEN_COUNT * 2, MEMF_CLEAR)))
            return 0;
        s->mri[free_k].guest = g;
        s->mri[free_k].host = h;
    }
    WR32(g + 0, proxy(m, h->mri_WindowObject));
    WR32(g + 4, qrx_mos_gui_screen(m, h->mri_Screen));
    WR32(g + 8, qrx_mos_gui_drawinfo(m, h->mri_DrawInfo));
    for (i = 0; i < MPEN_COUNT; i++)
        WR16(g + 32 + i * 2, h->mri_Pens ? h->mri_Pens[i] : 0);
    WR32(g + 12, g + 32);
    WR32(g + 16, qrx_mos_gui_window(m, h->mri_Window));
    WR32(g + 20, qrx_mos_gui_rastport(m, h->mri_RastPort));
    WR32(g + 24, h->mri_Flags);
    return g;
}

static struct MUI_RenderInfo *host_mri(qrx_mos_t *m, uint32_t g)
{
    mui_t *s = (mui_t *)m->mui;
    int k;
    for (k = 0; s && g && k < MAX_MRI; k++)
        if (s->mri[k].guest == g)
            return s->mri[k].host;
    return NULL;
}

static int is_area(Object *h)
{
    struct IClass *cl;
    for (cl = OCLASS(h); cl; cl = cl->cl_Super)
        if (cl->cl_ID && strcmp((const char *)cl->cl_ID, MUIC_Area) == 0)
            return 1;
    return 0;
}

/* the notify and area data a custom class reads from its object:
 * MUI_NotifyData (28 bytes), then MUI_AreaData (RenderInfo 28, Font 36,
 * MinMax 40, Box 52, addleft..subheight 60, Flags 64) */
static void sync_area(qrx_mos_t *m, Object *h, uint32_t g)
{
    mui_t *s = (mui_t *)m->mui;
    struct MUI_NotifyData *nd = muiNotifyData(h);
    struct MUI_AreaData *ad;
    if (!s)
        return;
    if (nd->mnd_GlobalInfo && nd->mnd_GlobalInfo->mgi_ApplicationObject) {
        if (!s->gi)
            s->gi = qrx_mos_alloc(m, 32, MEMF_CLEAR);
        if (s->gi)
            WR32(s->gi + 4, proxy(m, nd->mnd_GlobalInfo->mgi_ApplicationObject));
        WR32(g + 0, s->gi);
    }
    WR32(g + 4, (uint32_t)nd->mnd_UserData);
    WR32(g + 8, nd->mnd_ObjectID);
    if (!is_area(h))
        return;
    ad = muiAreaData(h);
    WR32(g + 28, (ad->mad_Flags & MADF_SETUP) ? mri_mirror(m, ad->mad_RenderInfo) : 0);
    WR32(g + 36, (ad->mad_Flags & MADF_SETUP) ? qrx_mos_gui_font(m, ad->mad_Font) : 0);
    WR16(g + 40, ad->mad_MinMax.MinWidth);
    WR16(g + 42, ad->mad_MinMax.MinHeight);
    WR16(g + 44, ad->mad_MinMax.MaxWidth);
    WR16(g + 46, ad->mad_MinMax.MaxHeight);
    WR16(g + 48, ad->mad_MinMax.DefWidth);
    WR16(g + 50, ad->mad_MinMax.DefHeight);
    WR16(g + 52, ad->mad_Box.Left);
    WR16(g + 54, ad->mad_Box.Top);
    WR16(g + 56, ad->mad_Box.Width);
    WR16(g + 58, ad->mad_Box.Height);
    qrx_mos_wr8(m, g + 60, (uint8_t)ad->mad_addleft);
    qrx_mos_wr8(m, g + 61, (uint8_t)ad->mad_addtop);
    qrx_mos_wr8(m, g + 62, (uint8_t)ad->mad_subwidth);
    qrx_mos_wr8(m, g + 63, (uint8_t)ad->mad_subheight);
    WR32(g + 64, ad->mad_Flags);
}

static uint32_t tmp_alloc(qrx_mos_t *m, uint32_t size)
{
    mui_t *s = (mui_t *)m->mui;
    uint32_t g = qrx_mos_alloc(m, size, MEMF_CLEAR);
    if (g && s->ntmp < MAX_TMP)
        s->tmp[s->ntmp++] = g;
    return g;
}

/* a host value of unknown meaning for the guest */
static uint32_t any_to_guest(qrx_mos_t *m, uint32_t attr, IPTR v)
{
    uint8_t *p = (uint8_t *)v;
    uint32_t g;
    if (attr && attr_kind(attr) >= 0)
        return value_to_guest(m, attr, v);
    if (p >= m->mem && p < m->mem + m->mem_size)
        return (uint32_t)(p - m->mem);
    if ((g = proxy_if_known(m, (Object *)v)) != 0)
        return g;
    return (uint32_t)v;
}

static uint32_t tags_to_guest(qrx_mos_t *m, struct TagItem *list)
{
    struct TagItem *t, *st = list;
    uint32_t n = 0, g, i = 0;
    while ((t = NextTagItem(&st)) != NULL)
        n++;
    g = tmp_alloc(m, (n + 1) * 8);
    if (!g)
        return 0;
    st = list;
    while ((t = NextTagItem(&st)) != NULL && i < n) {
        WR32(g + i * 8, (uint32_t)t->ti_Tag);
        WR32(g + i * 8 + 4, any_to_guest(m, (uint32_t)t->ti_Tag, t->ti_Data));
        i++;
    }
    WR32(g + i * 8, TAG_DONE);
    return g;
}

static uint32_t imsg_to_guest(qrx_mos_t *m, struct IntuiMessage *im)
{
    uint32_t g;
    if (!im || !(g = tmp_alloc(m, 52)))
        return 0;
    WR32(g + 20, (uint32_t)im->Class);
    WR16(g + 24, im->Code);
    WR16(g + 26, im->Qualifier);
    WR16(g + 32, im->MouseX);
    WR16(g + 34, im->MouseY);
    WR32(g + 36, (uint32_t)im->Seconds);
    WR32(g + 40, (uint32_t)im->Micros);
    WR32(g + 44, qrx_mos_gui_window(m, im->IDCMPWindow));
    return g;
}

/* a message Zune sends to a custom class, for the guest dispatcher */
/* A message's method. Zune builds its messages as IPTR arrays (DoMethod) and reads and writes
 * their ULONG fields as the low half of each IPTR slot, which on this big-endian 64-bit host is
 * the slot's second ULONG: msg->MethodID, and a STACKED ULONG field read through the struct, give
 * 0 (Cardex's list class never saw its display method; Diapos' canvas got MUIM_Draw with flags 0
 * after Area had set MADF_DRAWOBJECT). Fields are read as (uint32_t)((IPTR *)msg)[i]. */
static uint32_t msg_id(Msg msg)
{
    /* the low half first: a struct message built field by field (Group's AskMinMax to its
     * children) leaves stack garbage in the high half (Stratos' view got method 0x000000ff
     * instead of MUIM_AskMinMax, so Zune gave it 0x0 pixels) */
    uint32_t id = (uint32_t)((IPTR *)msg)[0];
    return id ? id : (uint32_t)msg->MethodID;
}

static uint32_t msg_to_guest(qrx_mos_t *m, Msg msg)
{
    IPTR *a = (IPTR *)msg;
    uint32_t id = msg_id(msg), g, i;
    g = tmp_alloc(m, 16 * 4);
    if (!g)
        return 0;
    WR32(g, id);
    switch (id) {
    case OM_NEW:
    case OM_SET:
    case OM_UPDATE: {
        struct opUpdate *u = (struct opUpdate *)msg;
        WR32(g + 4, tags_to_guest(m, u->opu_AttrList));
        WR32(g + 8, 0);
        if (id == OM_UPDATE)
            WR32(g + 12, u->opu_Flags);
        break;
    }
    case OM_GET:
        WR32(g + 4, ((struct opGet *)msg)->opg_AttrID);
        WR32(g + 8, tmp_alloc(m, 8));
        break;
    case OM_DISPOSE:
        break;
    case QRX_MUIM_Setup:
        WR32(g + 4, mri_mirror(m, ((struct MUIP_Setup *)msg)->RenderInfo));
        break;
    case QRX_MUIM_AskMinMax: {
        struct MUI_MinMax *mm = ((struct MUIP_AskMinMax *)msg)->MinMaxInfo;
        uint32_t gm = tmp_alloc(m, 12);
        if (gm && mm) {
            WR16(gm, mm->MinWidth); WR16(gm + 2, mm->MinHeight);
            WR16(gm + 4, mm->MaxWidth); WR16(gm + 6, mm->MaxHeight);
            WR16(gm + 8, mm->DefWidth); WR16(gm + 10, mm->DefHeight);
        }
        WR32(g + 4, gm);
        break;
    }
    case QRX_MUIM_Draw:
        WR32(g + 4, (uint32_t)a[1]);   /* (Zune's fields are IPTR slots: see msg_id) */
        break;
    case QRX_MUIM_HandleEvent:
    case QRX_MUIM_HandleInput:
        WR32(g + 4, imsg_to_guest(m, ((struct MUIP_HandleEvent *)msg)->imsg));
        WR32(g + 8, (uint32_t)a[2]);
        break;
    case QRX_MUIM_Cleanup:
    case QRX_MUIM_Show:
    case QRX_MUIM_Hide:
        break;
    case QRX_MUIM_Import:         /* dataspace: Zune's own object, a proxy the program can call */
    case QRX_MUIM_Export:
        WR32(g + 4, a[1] ? proxy(m, (Object *)a[1]) : 0);
        break;
    case NL_M_Display:            /* NList: entry, entry_pos, strings, preparses (the entry's
                                   * position sits before the strings, as in List's array) */
        WR32(g + 4, a[1] ? hook_arg(m, a[1]) : 0);
        WR32(g + 8, (uint32_t)a[2]);
        WR32(g + 12, ld_arr_to_guest(m, (IPTR *)a[3], 1));
        WR32(g + 16, ld_arr_to_guest(m, (IPTR *)a[4], 0));
        break;
    case NLT_M_Display:           /* NListtree asks its own class: tree node, entry_pos, strings,
                                   * preparses (AmiReplace's file list is a subclass) */
        WR32(g + 4, lt_to_guest(m, a[1]));
        WR32(g + 8, (uint32_t)a[2]);
        WR32(g + 12, ld_arr_to_guest(m, (IPTR *)a[3], 1));
        WR32(g + 16, ld_arr_to_guest(m, (IPTR *)a[4], 0));
        break;
    case QRX_MUIM_List_Display:   /* entry, array, entry_pos, preparses */
        WR32(g + 4, a[1] ? hook_arg(m, a[1]) : 0);
        WR32(g + 8, ld_arr_to_guest(m, (IPTR *)a[2], 1));
        WR32(g + 12, (uint32_t)a[3]);
        WR32(g + 16, ld_arr_to_guest(m, (IPTR *)a[4], 0));
        break;
    case LT_M_GetEntry:       /* Node, Position, Flags */
    case LT_M_GetNr:          /* TreeNode, Flags */
    case LT_M_Rename:         /* TreeNode, NewName, Flags */
        WR32(g + 4, lt_to_guest(m, a[1]));
        for (i = 2; i < 4; i++)
            WR32(g + i * 4, any_to_guest(m, 0, a[i]));
        break;
    case LT_M_FindName:       /* ListNode, Name, Flags */
        WR32(g + 4, lt_to_guest(m, a[1]));
        WR32(g + 8, any_to_guest(m, 0, a[2]));
        WR32(g + 12, (uint32_t)a[3]);
        break;
    case LT_M_Remove:         /* ListNode, TreeNode, Flags */
    case LT_M_Open:
    case LT_M_Close:
        WR32(g + 4, lt_to_guest(m, a[1]));
        WR32(g + 8, lt_to_guest(m, a[2]));
        WR32(g + 12, (uint32_t)a[3]);
        break;
    case LT_M_Insert:         /* Name, User, ListNode, PrevNode, Flags */
        WR32(g + 4, any_to_guest(m, 0, a[1]));
        WR32(g + 8, hook_arg(m, a[2]));
        WR32(g + 12, lt_to_guest(m, a[3]));
        WR32(g + 16, lt_to_guest(m, a[4]));
        WR32(g + 20, (uint32_t)a[5]);
        break;
    default:
        /* methods of the program's own (MUIM_Notify to a custom method) and
         * others: up to 8 arguments, objects and guest pointers translated */
        for (i = 1; i < 9; i++)
            WR32(g + i * 4, any_to_guest(m, 0, a[i]));
        break;
    }
    return g;
}

/* the host dispatcher of every custom class: Zune -> the guest's dispatcher */
AROS_UFH3(IPTR, mcc_dispatch,
          AROS_UFHA(struct IClass *, cl, A0),
          AROS_UFHA(Object *, obj, A2),
          AROS_UFHA(Msg, msg, A1))
{
    AROS_USERFUNC_INIT

    qrx_mos_t *m = cur_m;
    mui_t *s = m ? (mui_t *)m->mui : NULL;
    gcls_t *c = m ? cls_of_host(m, cl) : NULL;
    uint32_t id = msg_id(msg), gobj, gmsg, r;
    int tmp_mark, super_called;
    IPTR hr;

    if (!s || !c || s->npend >= MAX_PEND || m->exited)
        return DoSuperMethodA(cl, obj, msg);
    tmp_mark = s->ntmp;
    s->npend++;   /* guest copies made from now on are temporary */
    if (id == OM_NEW) {
        gcls_t *t = cls_of_host(m, (struct IClass *)obj);   /* the class the object is made of */
        gobj = t ? t->guest_cls : c->guest_cls;
    } else {
        gobj = proxy(m, obj);
        sync_area(m, obj, gobj);
    }
    gmsg = msg_to_guest(m, msg);
    if (gmsg && qrx_mos_env_on("QRX_MOS_MUILOG"))  /* debugging: every method Zune sends to the program */
        qrx_mos_log(m, "MUI: to the program's class: %08x(%08x %08x %08x)", RD32(gmsg), RD32(gmsg + 4),
                    RD32(gmsg + 8), RD32(gmsg + 12));
    s->pend[s->npend - 1].gmsg = gmsg;
    s->pend[s->npend - 1].hmsg = msg;
    s->pend[s->npend - 1].super_called = 0;
    r = gmsg ? qrx_mos_call_hook(m, c->guest_cls, gobj, gmsg) : 0;
    if ((id == QRX_MUIM_HandleEvent || id == QRX_MUIM_HandleInput) && qrx_mos_env_on("QRX_MOS_MUILOG"))
        qrx_mos_log(m, "MUI: HandleEvent of 0x%08x -> %u", gobj, r);
    super_called = s->pend[s->npend - 1].super_called;
    hr = num(r);
    switch (id) {
    case OM_NEW:
        hr = (IPTR)host_obj(m, r);
        break;
    case OM_GET:
        if (r && !super_called)
            *((struct opGet *)msg)->opg_Storage =
                value_to_host(m, ((struct opGet *)msg)->opg_AttrID, RD32(RD32(gmsg + 8)));
        break;
    case QRX_MUIM_AskMinMax: {
        struct MUI_MinMax *mm = ((struct MUIP_AskMinMax *)msg)->MinMaxInfo;
        uint32_t gm = RD32(gmsg + 4);
        if (mm && gm) {
            mm->MinWidth = (WORD)RD16(gm); mm->MinHeight = (WORD)RD16(gm + 2);
            mm->MaxWidth = (WORD)RD16(gm + 4); mm->MaxHeight = (WORD)RD16(gm + 6);
            mm->DefWidth = (WORD)RD16(gm + 8); mm->DefHeight = (WORD)RD16(gm + 10);
            if (qrx_mos_env_on("QRX_MOS_MUILOG"))
                qrx_mos_log(m, "MUI: AskMinMax of 0x%08x (guest class): min %dx%d max %dx%d def %dx%d",
                            gobj, mm->MinWidth, mm->MinHeight, mm->MaxWidth, mm->MaxHeight,
                            mm->DefWidth, mm->DefHeight);
        }
        break;
    }
    case OM_DISPOSE:
        forget(m, obj);   /* the object is gone, and its proxy with it */
        break;
    case QRX_MUIM_List_Display:   /* what the program wrote into its copies of the arrays */
        ld_arr_back(m, RD32(gmsg + 8), (IPTR *)((struct MUIP_List_Display *)msg)->array);
        ld_arr_back(m, RD32(gmsg + 16), (IPTR *)((struct MUIP_List_Display *)msg)->preparses);
        break;
    case NL_M_Construct:
        /* the entry NList keeps: a guest pointer becomes a host pointer, as the result of
         * MUIA_NList_ConstructHook (LumiSMB's lists; the display hook reads it) */
        if (r >= 0x1000u && r == (uint32_t)((IPTR *)msg)[1] &&
            !((uint8_t *)((IPTR *)msg)[1] >= m->mem && (uint8_t *)((IPTR *)msg)[1] < m->mem + m->mem_size))
            hr = ((IPTR *)msg)[1];    /* Zune's own entry back (NListtree's node: AmiReplace) */
        else if (r >= 0x1000u && qrx_mos_valid(m, r, 1))
            hr = (IPTR)G(r);
        break;
    case NL_M_Display:
    case NLT_M_Display:
        ld_arr_back(m, RD32(gmsg + 12), (IPTR *)((IPTR *)msg)[3]);
        ld_arr_back(m, RD32(gmsg + 16), (IPTR *)((IPTR *)msg)[4]);
        break;
    default: {
        Object *o;
        if (lt_returns_node(id)) {    /* Listtree: the guest's mirror -> Zune's node */
            hr = lt_to_host(m, r);
            break;
        }
        o = host_obj(m, r);           /* methods that return an object */
        if (o)
            hr = (IPTR)o;
        break;
    }
    }
    s->npend--;
    while (s->ntmp > tmp_mark)
        qrx_mos_dealloc(m, s->tmp[--s->ntmp]);
    return hr;

    AROS_USERFUNC_EXIT
}

static struct MUI_CustomClass *lt_class(qrx_mos_t *m);
static struct MUI_CustomClass *piano_class(qrx_mos_t *m);

/* third-party classes Zune lacks: Textinput (it knows MUIA_String_* too) is a String gadget,
 * its scrolling multi-line form (Easy2Install) and Scintilla (EasyFiles' text view) a TextEditor */
static void mcc_alias(char *cls, size_t size)
{
    if (strcmp(cls, "Textinput.mcc") == 0)
        snprintf(cls, size, "%s", MUIC_String);
    else if (strcmp(cls, "Textinputscroll.mcc") == 0 || strcmp(cls, "Scintilla.mcc") == 0)
        snprintf(cls, size, "%s", "TextEditor.mcc");
    else if (strcmp(cls, "ImageButton.mcc") == 0 || strcmp(cls, "Urltext.mcc") == 0)
        snprintf(cls, size, "%s", MUIC_Text);
}

/* Urltext.mcc (Alfonso Ranieri's link class, not free to pass on) as a Text object: its
 * MUIA_Urltext_Text, or MUIA_Urltext_Url without one, becomes MUIA_Text_Contents (UniPrefs) */
#define QRX_MUIA_Urltext_Url 0xFEC900D0u
#define QRX_MUIA_Urltext_Text 0xFEC900D1u
static void urltext_tags(qrx_mos_t *m, uint32_t gtags, struct TagItem *t, char *buf, size_t size)
{
    uint32_t url = 0, txt = 0, g = gtags;
    int k;
    for (k = 0; g && k < 128 && qrx_mos_valid(m, g, 8); k++, g += 8) {
        uint32_t tag = RD32(g), d = RD32(g + 4);
        if (tag == TAG_DONE)
            break;
        if (tag == TAG_MORE) {
            g = d - 8;
            continue;
        }
        if (tag == QRX_MUIA_Urltext_Url)
            url = d;
        else if (tag == QRX_MUIA_Urltext_Text)
            txt = d;
    }
    buf[0] = 0;
    if (txt || url)
        qrx_mos_str(m, txt ? txt : url, buf, (uint32_t)size);
    for (k = 0; t && k < 128 && t[k].ti_Tag != TAG_DONE; k++)
        if (t[k].ti_Tag == QRX_MUIA_Urltext_Text || (t[k].ti_Tag == QRX_MUIA_Urltext_Url && !txt)) {
            t[k].ti_Tag = MUIA_Text_Contents;
            t[k].ti_Data = (IPTR)buf;
        } else if (t[k].ti_Tag == QRX_MUIA_Urltext_Url) {
            t[k].ti_Tag = TAG_IGNORE;
        }
}

/* OpenLibrary("mui/X.mcc") from a program that checks a class before it uses it (iGame:
 * TextEditor.mcc v15): when Zune has the class (or the bridge an alias for it), one placeholder
 * base answers for all of them; the objects are then made through MUI_NewObjectA as usual */
static const qrx_mos_func_t zmcc_funcs[] = { { -30, "", 0, 0 } };
const qrx_mos_libdef_t qrx_mos_zunemcc_lib = { "QRXZune.mcc", 30, 0, 256, zmcc_funcs, 1 };

uint32_t qrx_mos_mui_mcc_open(qrx_mos_t *m, const char *path, uint32_t version)
{
    char cls[96];
    const char *b = strrchr(path, '/'), *c = strrchr(path, ':');
    size_t n;
    uint32_t i;
    b = b ? b + 1 : c ? c + 1 : path;
    n = strlen(b);
    if (n < 5 || n >= sizeof(cls) || (strcmp(b + n - 4, ".mcc") && strcmp(b + n - 4, ".mcp")))
        return 0;
    if (version > 30 || !libs(m))
        return 0;
    snprintf(cls, sizeof(cls), "%s", b);
    mcc_alias(cls, sizeof(cls));
    if (strcmp(cls, "Listtree.mcc") && strcmp(cls, "Piano.mcc") && !MUI_GetClass((ClassID)cls))
        return 0;
    for (i = 0; i < m->nlibs; i++)
        if (m->libs[i].def == &qrx_mos_zunemcc_lib) {
            uint32_t base = m->libs[i].base;
            qrx_mos_wr16(m, base + 32, (uint16_t)(qrx_mos_rd16(m, base + 32) + 1));
            return base;
        }
    return 0;
}

/* MUI_CreateCustomClass(base A0, supername A1, supermcc A2, datasize D0, dispatcher A3) */
static uint32_t mm_createcustomclass(qrx_mos_t *m)
{
    mui_t *s;
    gcls_t *c = NULL, *sup = NULL;
    char name[96] = "";
    uint32_t mcc, cls, sp = 0;
    int i;
    if (!libs(m) || !(s = state(m)))
        return 0;
    for (i = 0; i < MAX_GCLS; i++)
        if (!s->cls[i].host) {
            c = &s->cls[i];
            if (i >= s->ncls)
                s->ncls = i + 1;
            break;
        }
    if (!c)
        qrx_mos_log(m, "MUI_CreateCustomClass: all %d class slots in use", MAX_GCLS);
    if (!c)
        return 0;
    if (QRX_A(2) && !(sup = cls_of_guest(m, RD32(QRX_A(2) + 24)))) {
        qrx_mos_log(m, "MUI_CreateCustomClass: unknown super class 0x%08x", QRX_A(2));
        return 0;
    }
    if (QRX_A(1))
        qrx_mos_str(m, QRX_A(1), name, sizeof(name));
    mcc_alias(name, sizeof(name));
    mcc = qrx_mos_alloc(m, 64, MEMF_CLEAR);
    cls = qrx_mos_alloc(m, 64, MEMF_CLEAR);
    if (!sup)
        sp = qrx_mos_alloc(m, 64, MEMF_CLEAR);
    if (!mcc || !cls || (!sup && !sp))
        return 0;
    c->process = sup ? sup->process : strcmp(name, MUIC_Process) == 0;
    if (c->process && !sup)     /* Zune's Process would run the guest's code on its own task */
        snprintf(name, sizeof(name), "%s", MUIC_Semaphore);
    if (!sup && strcmp(name, "Listtree.mcc") == 0 && lt_class(m))   /* with the bridge's hooks */
        c->host = MUI_CreateCustomClass(NULL, NULL, lt_class(m), 0, (APTR)mcc_dispatch);
    else if (!sup && strcmp(name, "Piano.mcc") == 0 && piano_class(m))
        c->host = MUI_CreateCustomClass(NULL, NULL, piano_class(m), 0, (APTR)mcc_dispatch);
    else
        c->host = MUI_CreateCustomClass(NULL, sup ? NULL : (ClassID)name, sup ? sup->host : NULL, 0,
                                        (APTR)mcc_dispatch);
    if (!c->host) {
        qrx_mos_log(m, "MUI_CreateCustomClass(\"%s\") failed on the Zune side", name);
        qrx_mos_dealloc(m, mcc);
        qrx_mos_dealloc(m, cls);
        if (sp)
            qrx_mos_dealloc(m, sp);
        return 0;
    }
    if (qrx_mos_env_on("QRX_MOS_MUILOG"))
        qrx_mos_log(m, "MUI: custom class %d on \"%s\"%s, %u bytes, -> %p", (int)(c - s->cls), name,
                    sup ? " (the program's class)" : "", QRX_D(0), (void *)c->host);
    c->guest_mcc = mcc;
    c->guest_cls = cls;
    c->super_proxy = sp;
    c->inst_offset = sup ? sup->inst_offset + sup->inst_size : AREA_RESERVE;
    c->inst_size = (QRX_D(0) + 3u) & ~3u;
    if (sp) {   /* the Zune super class for the guest: its dispatcher is ours */
        WR32(sp + 8, s->gate);
        WR32(sp + 12, DISPATCH_PC);
    }
    /* struct IClass: dispatcher hook, cl_Super 24, cl_InstOffset 32, cl_InstSize 34 */
    WR32(cls + 8, QRX_A(3));
    WR32(cls + 16, QRX_A(0));
    WR32(cls + 24, sup ? sup->guest_cls : sp);
    WR16(cls + 32, c->inst_offset);
    WR16(cls + 34, c->inst_size);
    /* struct MUI_CustomClass: UserData, Utility, DOS, Gfx, Intuition, Super, Class */
    WR32(mcc + 4, qrx_mos_find_lib(m, "utility.library", 0));
    WR32(mcc + 8, qrx_mos_find_lib(m, "dos.library", 0));
    WR32(mcc + 12, qrx_mos_find_lib(m, "graphics.library", 0));
    WR32(mcc + 16, qrx_mos_find_lib(m, "intuition.library", 0));
    WR32(mcc + 20, sup ? sup->guest_cls : sp);
    WR32(mcc + 24, cls);
    if (m->trace)
        qrx_mos_log(m, "custom class over %s: guest 0x%08x, data at +%u (%u bytes)",
                    sup ? "a custom class" : name, cls, c->inst_offset, c->inst_size);
    return mcc;
}

static uint32_t mm_deletecustomclass(qrx_mos_t *m)
{
    mui_t *s = (mui_t *)m->mui;
    int i;
    for (i = 0; s && i < MAX_GCLS; i++) {
        gcls_t *c = &s->cls[i];
        if (c->host && c->guest_mcc == QRX_A(0)) {
            if (!MUI_DeleteCustomClass(c->host))
                return 0;   /* objects of it are still around */
            qrx_mos_dealloc(m, c->guest_mcc);
            qrx_mos_dealloc(m, c->guest_cls);
            if (c->super_proxy)
                qrx_mos_dealloc(m, c->super_proxy);
            memset(c, 0, sizeof(*c));
            return 1;
        }
    }
    return 0;
}

static uint32_t mm_redraw(qrx_mos_t *m)
{
    Object *o = host_obj(m, QRX_A(0));
    if (o && libs(m))
        MUI_Redraw(o, QRX_D(0));
    return 0;
}

static uint32_t mm_requestidcmp(qrx_mos_t *m)
{
    Object *o = host_obj(m, QRX_A(0));
    if (o && libs(m))
        MUI_RequestIDCMP(o, QRX_D(0));
    return 0;
}

static uint32_t mm_rejectidcmp(qrx_mos_t *m)
{
    Object *o = host_obj(m, QRX_A(0));
    if (o && libs(m))
        MUI_RejectIDCMP(o, QRX_D(0));
    return 0;
}

/* MUI_Layout(obj A0, left D0, top D1, width D2, height D3, flags D4): a layout hook places a child */
static uint32_t mm_layout(qrx_mos_t *m)
{
    Object *o = host_obj(m, QRX_A(0));
    if (!o || !libs(m))
        return 0;
    return (uint32_t)MUI_Layout(o, (LONG)QRX_D(0), (LONG)QRX_D(1), (LONG)QRX_D(2), (LONG)QRX_D(3), QRX_D(4));
}

static uint32_t mm_obtainpen(qrx_mos_t *m)
{
    struct MUI_RenderInfo *mri = host_mri(m, QRX_A(0));
    if (!mri || !QRX_A(1) || !libs(m))
        return (uint32_t)-1;
    return (uint32_t)MUI_ObtainPen(mri, (struct MUI_PenSpec *)G(QRX_A(1)), QRX_D(0));
}

static uint32_t mm_releasepen(qrx_mos_t *m)
{
    struct MUI_RenderInfo *mri = host_mri(m, QRX_A(0));
    if (mri && libs(m))
        MUI_ReleasePen(mri, (LONG)QRX_D(0));
    return 0;
}

static uint32_t mm_addclipping(qrx_mos_t *m)
{
    struct MUI_RenderInfo *mri = host_mri(m, QRX_A(0));
    mui_t *s = (mui_t *)m->mui;
    APTR h;
    int k;
    if (!mri || !libs(m))
        return 0;
    h = MUI_AddClipping(mri, (WORD)QRX_D(0), (WORD)QRX_D(1), (WORD)QRX_D(2), (WORD)QRX_D(3));
    for (k = 0; k < MAX_CLIP; k++)
        if (!s->clip[k].guest) {
            s->clip[k].guest = qrx_mos_alloc(m, 4, MEMF_CLEAR);
            s->clip[k].host = h;
            return s->clip[k].guest;
        }
    return 0;
}

static uint32_t mm_removeclipping(qrx_mos_t *m)
{
    struct MUI_RenderInfo *mri = host_mri(m, QRX_A(0));
    mui_t *s = (mui_t *)m->mui;
    int k;
    for (k = 0; s && k < MAX_CLIP; k++)
        if (s->clip[k].guest && s->clip[k].guest == QRX_A(1)) {
            if (mri)
                MUI_RemoveClipping(mri, s->clip[k].host);
            qrx_mos_dealloc(m, s->clip[k].guest);
            s->clip[k].guest = 0;
            s->clip[k].host = NULL;
        }
    return 0;
}

/* MUI_AddClipRegion (-180): MUI owns the region from here on.  The handle is the region
 * that was installed before (often NULL) or -1 on failure; MUI_RemoveClipRegion (-186) only
 * tells -1 apart, so the guest gets 0, 1 or -1. */
static uint32_t mm_addclipregion(qrx_mos_t *m)
{
    struct MUI_RenderInfo *mri = host_mri(m, QRX_A(0));
    struct Region *r = QRX_A(1) ? qrx_mos_take_region(m, QRX_A(1)) : NULL;
    APTR h;
    if (!mri || !libs(m)) {
        if (r)
            DisposeRegion(r);
        return 0xffffffffu;
    }
    h = MUI_AddClipRegion(mri, r);
    return h == (APTR)-1 ? 0xffffffffu : h ? 1 : 0;
}

static uint32_t mm_removeclipregion(qrx_mos_t *m)
{
    struct MUI_RenderInfo *mri = host_mri(m, QRX_A(0));
    if (mri && libs(m) && QRX_A(1) != 0xffffffffu)
        MUI_RemoveClipRegion(mri, NULL);
    return 0;
}

static uint32_t mm_beginrefresh(qrx_mos_t *m)
{
    struct MUI_RenderInfo *mri = host_mri(m, QRX_A(0));
    return (mri && libs(m)) ? (uint32_t)MUI_BeginRefresh(mri, QRX_D(0)) : 0;
}

static uint32_t mm_endrefresh(qrx_mos_t *m)
{
    struct MUI_RenderInfo *mri = host_mri(m, QRX_A(0));
    if (mri && libs(m))
        MUI_EndRefresh(mri, QRX_D(0));
    return 0;
}

/* ----------------------------------------------------- signals for Wait */

uint32_t qrx_mos_mui_sigmask(qrx_mos_t *m)
{
    mui_t *s = (mui_t *)m->mui;
    uint32_t i, mask = 0;
    if (!s)
        return 0;
    for (i = 0; i < MAX_MAPP; i++)
        if (s->app[i].app)
            mask |= s->app[i].host_mask;
    return mask;
}

void qrx_mos_mui_got(qrx_mos_t *m, uint32_t got)
{
    mui_t *s = (mui_t *)m->mui;
    uint32_t i;
    if (!s)
        return;
    for (i = 0; i < MAX_MAPP; i++) {
        mapp_t *ap = &s->app[i];
        if (ap->app && (got & ap->host_mask)) {
            ap->received |= got & ap->host_mask;
            qrx_mos_signal(m, m->tasks[0].process, 1u << ap->guest_bit);
        }
    }
}

int qrx_mos_mui_active(qrx_mos_t *m)
{
    return qrx_mos_mui_sigmask(m) != 0;
}

/* Without blocking: Zune's signals that came (and a MUI timer handler that is due) wake the
 * program. The scheduler's idle loop calls this: while other tasks wait with a time-out
 * (AmiScord's gateway and REST workers) it never gets to the windows' wait. */
int qrx_mos_mui_poll(qrx_mos_t *m)
{
    uint32_t mask = qrx_mos_mui_sigmask(m), got;
    int64_t ms;
    got = mask ? (uint32_t)SetSignal(0, mask) & mask : 0;   /* (takes them, as the windows' wait does) */
    if (got) {
        qrx_mos_mui_got(m, got);
        return 1;
    }
    ms = qrx_mos_mui_timer_ms(m);
    if (ms == 0) {
        qrx_mos_mui_timer_wake(m);
        return 1;
    }
    return 0;
}

void qrx_mos_mui_cleanup(qrx_mos_t *m)
{
    mui_t *s = (mui_t *)m->mui;
    uint32_t i;
    if (!s)
        return;
    for (i = 0; i < MAX_MAPP; i++)
        if (s->app[i].app)
            MUI_DisposeObject(s->app[i].app);   /* a program that stopped early */
    for (i = MAX_GCLS; i-- > 0;)                 /* sub classes before their super classes */
        if (s->cls[i].host)
            MUI_DeleteCustomClass(s->cls[i].host);
    if (s->ltcls)
        MUI_DeleteCustomClass(s->ltcls);
    if (cur_m == m)
        cur_m = NULL;
    for (i = 0; i < s->nkeep; i++)
        free(s->keep[i]);
    free(s);
    m->mui = NULL;
}

/* ----------------------------------------------------------- muimaster */

static uint32_t new_object(qrx_mos_t *m, Object *o, int is_app)
{
    uint32_t g;
    if (!o)
        return 0;
    g = proxy(m, o);
    if (m->trace)
        qrx_mos_log(m, "MUI object %p -> proxy 0x%08x", (void *)o, g);
    if (is_app)
        register_app(m, o);
    return g;
}

/* Listtree.mcc for the program: a sub class of Zune's that always gives it construct, destruct
 * and display hooks of the bridge. They call the program's hooks, which it may also set later
 * with OM_SET (RapaGUI does; Listtree.mcc's hooks are [IS.]): AROS's Listtree takes them in
 * OM_NEW only. Without a hook of the program they do what Zune does without one. */
#define LT_NHOOK 3
static const uint32_t lt_hook_attr[LT_NHOOK] = { LT_A_ConstructHook, LT_A_DestructHook, LT_A_DisplayHook };
struct lt_data { struct ghook *h[LT_NHOOK]; };

static uint32_t lt_guest_hook(IPTR v)
{
    struct Hook *h = (struct Hook *)v;
    if (v < 0x1000u || v >= (IPTR)-0x1000 || h->h_Entry != (HOOKFUNC)ghook_entry)
        return 0;
    return ((struct ghook *)h)->guest;
}

static int lt_hook_index(Tag t)
{
    int k;
    for (k = 0; k < LT_NHOOK; k++)
        if (t == lt_hook_attr[k])
            return k;
    return -1;
}

AROS_UFH3(IPTR, lt_cls_dispatch,
          AROS_UFHA(struct IClass *, cl, A0),
          AROS_UFHA(Object *, obj, A2),
          AROS_UFHA(Msg, msg, A1))
{
    AROS_USERFUNC_INIT

    qrx_mos_t *m = (qrx_mos_t *)cl->cl_UserData;
    struct TagItem *tags, *tag;
    int k;
    if (msg->MethodID == OM_NEW) {
        struct opSet ops = *(struct opSet *)msg;
        struct ghook *h[LT_NHOOK];
        struct TagItem *nt;
        size_t n = 0;
        for (tags = ops.ops_AttrList; (tag = NextTagItem(&tags));)
            n++;
        nt = (struct TagItem *)calloc(n + LT_NHOOK + 1, sizeof(*nt));
        if (!nt)
            return 0;
        for (k = 0; k < LT_NHOOK; k++) {
            h[k] = (struct ghook *)keep(m, sizeof(struct ghook));
            if (!h[k]) {
                free(nt);
                return 0;
            }
            h[k]->hook.h_Entry = (HOOKFUNC)ghook_entry;
            h[k]->m = m;
            h[k]->attr = lt_hook_attr[k];
        }
        n = 0;
        for (tags = ops.ops_AttrList; (tag = NextTagItem(&tags));) {
            if ((k = lt_hook_index(tag->ti_Tag)) >= 0)
                h[k]->guest = lt_guest_hook(tag->ti_Data);
            else
                nt[n++] = *tag;
        }
        for (k = 0; k < LT_NHOOK; k++) {
            nt[n].ti_Tag = lt_hook_attr[k];
            nt[n++].ti_Data = (IPTR)&h[k]->hook;
        }
        nt[n].ti_Tag = TAG_DONE;
        ops.ops_AttrList = nt;
        obj = (Object *)DoSuperMethodA(cl, obj, (Msg)&ops);
        free(nt);
        if (obj) {
            struct lt_data *d = (struct lt_data *)INST_DATA(cl, obj);
            for (k = 0; k < LT_NHOOK; k++)
                d->h[k] = h[k];
        }
        return (IPTR)obj;
    }
    if (msg->MethodID == OM_SET) {
        struct lt_data *d = (struct lt_data *)INST_DATA(cl, obj);
        for (tags = ((struct opSet *)msg)->ops_AttrList; (tag = NextTagItem(&tags));)
            if ((k = lt_hook_index(tag->ti_Tag)) >= 0) {
                if (d->h[k])
                    d->h[k]->guest = lt_guest_hook(tag->ti_Data);
                if (m && qrx_mos_env_on("QRX_MOS_LTDEBUG"))
                    qrx_mos_log(m, "Listtree: OM_SET of hook %08x = guest %08x", (uint32_t)tag->ti_Tag,
                                lt_guest_hook(tag->ti_Data));
                tag->ti_Tag = TAG_IGNORE;
            }
    }
    return DoSuperMethodA(cl, obj, msg);

    AROS_USERFUNC_EXIT
}

/* the class (made the first time), NULL without Zune's Listtree.mcc */
static struct MUI_CustomClass *lt_class(qrx_mos_t *m)
{
    mui_t *s = state(m);
    if (!s)
        return NULL;
    if (!s->ltcls) {
        s->ltcls = MUI_CreateCustomClass(NULL, (ClassID)"Listtree.mcc", NULL, sizeof(struct lt_data),
                                         (APTR)lt_cls_dispatch);
        if (s->ltcls)
            s->ltcls->mcc_Class->cl_UserData = (IPTR)m;
        else
            qrx_mos_log(m, "Listtree.mcc: no such class on the Zune side");
    }
    return s->ltcls;
}

/* Piano.mcc (Tcheko's on-screen keyboard, which MorphOS has and Zune lacks): Octaves
 * (0xfed90003) octaves from octave FirstOctave (0xfed90004), C of octave n being MIDI note
 * 12 * (n + 1). Method 0xfed90001 (note, state) lights or clears a key; 0xfed90002 clears all.
 * A click or drag sends 0xfed90001 (note, 1) and (note, 0) to the object itself, so a
 * subclass (Resonance) hears the keys it plays. */
#define PIANO_KEY 0xfed90001u
#define PIANO_CLEAR 0xfed90002u
#define PIANO_OCTAVES 0xfed90003u
#define PIANO_FIRST 0xfed90004u
struct piano_data {
    int octaves, first, held;
    UBYTE lit[128];
    struct MUI_EventHandlerNode ehn;
};

static const int piano_white[7] = { 0, 2, 4, 5, 7, 9, 11 };

/* the note under (x, y) inside the object, or -1 */
static int piano_note(Object *obj, struct piano_data *d, int x, int y)
{
    int nw = d->octaves * 7, w = _mwidth(obj), h = _mheight(obj), wk, ww, o, i;
    if (x < 0 || y < 0 || x >= w || y >= h || nw <= 0)
        return -1;
    if (y < h * 6 / 10) {                                  /* a black key first */
        for (wk = 0; wk < nw; wk++) {
            int k = wk % 7, bx;
            if (k == 2 || k == 6)
                continue;
            bx = (wk + 1) * w / nw - w / nw / 3;
            if (x >= bx && x < bx + 2 * (w / nw) / 3)
                return 12 * (d->first + 1 + wk / 7) + piano_white[k] + 1;
        }
    }
    ww = x * nw / w;
    o = ww / 7;
    i = ww % 7;
    return 12 * (d->first + 1 + o) + piano_white[i];
}

static void piano_send(Object *obj, int note, int state)
{
    if (note >= 0 && note < 128)
        DoMethod(obj, PIANO_KEY, (IPTR)note, (IPTR)state);
}

AROS_UFH3(IPTR, piano_dispatch,
          AROS_UFHA(struct IClass *, cl, A0),
          AROS_UFHA(Object *, obj, A2),
          AROS_UFHA(Msg, msg, A1))
{
    AROS_USERFUNC_INIT

    struct piano_data *d;
    struct TagItem *tags, *tag;
    qrx_mos_t *pm = (qrx_mos_t *)cl->cl_UserData;
    if (pm && qrx_mos_env_on("QRX_MOS_MUILOG"))
        qrx_mos_log(pm, "Piano: method %08x on %p", msg_id(msg), (void *)obj);
    switch (msg_id(msg)) {
    case OM_NEW:
        obj = (Object *)DoSuperMethodA(cl, obj, msg);
        if (obj) {
            d = (struct piano_data *)INST_DATA(cl, obj);
            memset(d, 0, sizeof(*d));
            d->octaves = 5;
            d->first = 3;
            d->held = -1;
            for (tags = ((struct opSet *)msg)->ops_AttrList; (tag = NextTagItem(&tags));) {
                if (tag->ti_Tag == PIANO_OCTAVES && tag->ti_Data >= 1 && tag->ti_Data <= 10)
                    d->octaves = (int)tag->ti_Data;
                else if (tag->ti_Tag == PIANO_FIRST && tag->ti_Data <= 9)
                    d->first = (int)tag->ti_Data;
            }
        }
        return (IPTR)obj;
    case OM_SET:
        d = (struct piano_data *)INST_DATA(cl, obj);
        for (tags = ((struct opSet *)msg)->ops_AttrList; (tag = NextTagItem(&tags));) {
            if (tag->ti_Tag == PIANO_OCTAVES && tag->ti_Data >= 1 && tag->ti_Data <= 10)
                d->octaves = (int)tag->ti_Data;
            else if (tag->ti_Tag == PIANO_FIRST && tag->ti_Data <= 9)
                d->first = (int)tag->ti_Data;
            else
                continue;
            MUI_Redraw(obj, MADF_DRAWOBJECT);
        }
        break;
    case PIANO_KEY: {
        IPTR *a = (IPTR *)msg;
        d = (struct piano_data *)INST_DATA(cl, obj);
        if (a[1] < 128 && d->lit[a[1]] != (a[2] ? 1 : 0)) {
            d->lit[a[1]] = a[2] ? 1 : 0;
            MUI_Redraw(obj, MADF_DRAWUPDATE);
        }
        return 0;
    }
    case PIANO_CLEAR:
        d = (struct piano_data *)INST_DATA(cl, obj);
        memset(d->lit, 0, sizeof(d->lit));
        MUI_Redraw(obj, MADF_DRAWUPDATE);
        return 0;
    case MUIM_AskMinMax: {
        struct MUI_MinMax *mm = ((struct MUIP_AskMinMax *)msg)->MinMaxInfo;
        DoSuperMethodA(cl, obj, msg);
        d = (struct piano_data *)INST_DATA(cl, obj);
        mm->MinWidth += d->octaves * 7 * 8;
        mm->DefWidth += d->octaves * 7 * 16;
        mm->MaxWidth = MUI_MAXMAX;
        mm->MinHeight += 40;
        mm->DefHeight += 72;
        mm->MaxHeight += 120;
        return 0;
    }
    case MUIM_Setup:
        if (!DoSuperMethodA(cl, obj, msg))
            return FALSE;
        d = (struct piano_data *)INST_DATA(cl, obj);
        d->ehn.ehn_Events = IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE;
        d->ehn.ehn_Object = obj;
        d->ehn.ehn_Class = cl;
        d->ehn.ehn_Priority = 0;
        d->ehn.ehn_Flags = 0;
        DoMethod(_win(obj), MUIM_Window_AddEventHandler, (IPTR)&d->ehn);
        return TRUE;
    case MUIM_Cleanup:
        d = (struct piano_data *)INST_DATA(cl, obj);
        DoMethod(_win(obj), MUIM_Window_RemEventHandler, (IPTR)&d->ehn);
        break;
    case MUIM_HandleEvent: {
        struct IntuiMessage *im = ((struct MUIP_HandleEvent *)msg)->imsg;
        int x, y, n;
        d = (struct piano_data *)INST_DATA(cl, obj);
        if (!im)
            return 0;
        x = im->MouseX - _mleft(obj);
        y = im->MouseY - _mtop(obj);
        if (im->Class == IDCMP_MOUSEBUTTONS && im->Code == SELECTDOWN) {
            if ((n = piano_note(obj, d, x, y)) >= 0) {
                /* the program plays a key only while PeekQualifier() shows the left button */
                ((qrx_mos_t *)cl->cl_UserData)->mouse_qual |= IEQUALIFIER_LEFTBUTTON;
                d->held = n;
                piano_send(obj, n, 1);
                return MUI_EventHandlerRC_Eat;
            }
        } else if (im->Class == IDCMP_MOUSEBUTTONS && im->Code == SELECTUP && d->held >= 0) {
            n = d->held;
            d->held = -1;
            ((qrx_mos_t *)cl->cl_UserData)->mouse_qual &= (uint16_t)~IEQUALIFIER_LEFTBUTTON;
            piano_send(obj, n, 0);
            return MUI_EventHandlerRC_Eat;
        } else if (im->Class == IDCMP_MOUSEMOVE && d->held >= 0) {
            n = piano_note(obj, d, x, y);
            if (n != d->held) {
                piano_send(obj, d->held, 0);
                d->held = n;
                if (n >= 0)
                    piano_send(obj, n, 1);
            }
        }
        return 0;
    }
    case MUIM_Draw: {
        struct RastPort *rp;
        int nw, w, h, l, t, wk;
        LONG white, black, lit, line;
        DoSuperMethodA(cl, obj, msg);
        if (!((uint32_t)((IPTR *)msg)[1] & (MADF_DRAWOBJECT | MADF_DRAWUPDATE)))
            return 0;
        d = (struct piano_data *)INST_DATA(cl, obj);
        rp = _rp(obj);
        nw = d->octaves * 7;
        w = _mwidth(obj);
        h = _mheight(obj);
        l = _mleft(obj);
        t = _mtop(obj);
        if (nw <= 0 || w < nw || h < 4)
            return 0;
        white = _pens(obj)[MPEN_SHINE];
        black = _pens(obj)[MPEN_TEXT];
        lit = _pens(obj)[MPEN_FILL];
        line = _pens(obj)[MPEN_SHADOW];
        for (wk = 0; wk < nw; wk++) {                       /* the white keys */
            int x0 = l + wk * w / nw, x1 = l + (wk + 1) * w / nw - 1;
            int note = 12 * (d->first + 1 + wk / 7) + piano_white[wk % 7];
            SetAPen(rp, note < 128 && d->lit[note] ? lit : white);
            RectFill(rp, x0, t, x1 - 1, t + h - 1);
            SetAPen(rp, line);
            RectFill(rp, x1, t, x1, t + h - 1);
        }
        SetAPen(rp, line);
        RectFill(rp, l, t + h - 1, l + w - 1, t + h - 1);
        for (wk = 0; wk < nw; wk++) {                       /* the black keys over them */
            int k = wk % 7, bx, note;
            if (k == 2 || k == 6 || wk == nw - 1)
                continue;
            bx = l + (wk + 1) * w / nw - w / nw / 3;
            note = 12 * (d->first + 1 + wk / 7) + piano_white[k] + 1;
            SetAPen(rp, note < 128 && d->lit[note] ? lit : black);
            RectFill(rp, bx, t, bx + 2 * (w / nw) / 3 - 1, t + h * 6 / 10);
        }
        return 0;
    }
    }
    return DoSuperMethodA(cl, obj, msg);

    AROS_USERFUNC_EXIT
}

static struct MUI_CustomClass *piano_class(qrx_mos_t *m)
{
    mui_t *s = state(m);
    if (!s)
        return NULL;
    if (!s->pianocls)
        s->pianocls = MUI_CreateCustomClass(NULL, (ClassID)MUIC_Area, NULL, sizeof(struct piano_data),
                                            (APTR)piano_dispatch);
    if (s->pianocls)
        s->pianocls->mcc_Class->cl_UserData = (IPTR)m;
    return s->pianocls;
}

/* MUI_NewObject(MUIC_Process, ...): a Semaphore object with a process record */
static uint32_t proc_object(qrx_mos_t *m, uint32_t tags)
{
    Object *o = (Object *)MUI_NewObjectA((ClassID)MUIC_Semaphore, NULL);
    uint32_t g = new_object(m, o, 0);
    if (g)
        proc_new(m, o, g, tags);
    return g;
}

static uint32_t mm_newobject(qrx_mos_t *m)
{
    char cls[96];
    struct TagItem *t;
    Object *o;
    if (!libs(m))
        return 0;
    qrx_mos_str(m, QRX_A(0), cls, sizeof(cls));
    if (strcmp(cls, MUIC_Process) == 0)
        return proc_object(m, QRX_A(1));
    {
        int url = strcmp(cls, "Urltext.mcc") == 0;
        static char ubuf[512];
        mcc_alias(cls, sizeof(cls));
        t = tags_to_host(m, QRX_A(1));
        if (url)
            urltext_tags(m, QRX_A(1), t, ubuf, sizeof(ubuf));
    }
    if (m->trace && t) {
        int k;
        for (k = 0; k < 64 && t[k].ti_Tag != TAG_DONE; k++)
            if ((attr_kind((uint32_t)t[k].ti_Tag) == MT_STR || attr_kind((uint32_t)t[k].ti_Tag) == MT_MIXED) &&
                t[k].ti_Data >= 0x100000u && t[k].ti_Data < (IPTR)-0x100000)
                qrx_mos_log(m, "  %s tag %08lx = \"%.60s\"", cls, (unsigned long)t[k].ti_Tag, (const char *)t[k].ti_Data);
            else
                qrx_mos_log(m, "  %s tag %08lx = %08lx", cls, (unsigned long)t[k].ti_Tag, (unsigned long)t[k].ti_Data);
    }
    if (strcmp(cls, "Listtree.mcc") == 0 && lt_class(m))
        o = (Object *)NewObjectA(lt_class(m)->mcc_Class, NULL, t);
    else
        o = (Object *)MUI_NewObjectA((ClassID)cls, t);
    free(t);
    if (!o && m->trace)
        qrx_mos_log(m, "MUI_NewObjectA(\"%s\") failed", cls);
    return new_object(m, o, strcmp(cls, MUIC_Application) == 0);
}

/* before an object goes: a process of it ends first (1: wait, the call runs again) */
static int proc_dispose_wait(qrx_mos_t *m, Object *o)
{
    proc_t *p = proc_of(m, o);
    if (!p)
        return 0;
    if (proc_alive(m, p) && qrx_mos_can_block(m)) {
        WR32(p->kill, 1);
        qrx_mos_signal(m, p->task, 1u << 12);
        m->block = QRX_MOS_BLOCK_SIGNALS;
        m->block_arg = 0;
        m->block_until = qrx_mos_now_ms() + 20u;
        return 1;
    }
    if (proc_alive(m, p)) {             /* in a nested call: the other tasks run until it ends */
        WR32(p->kill, 1);
        qrx_mos_signal(m, p->task, 1u << 12);
        qrx_mos_nested_until(m, proc_ended, p, 0);
    }
    proc_drop(m, p);
    return 0;
}

static uint32_t mm_disposeobject(qrx_mos_t *m)
{
    Object *o = host_obj(m, QRX_A(0));
    mapp_t *ap;
    if (!o)
        return 0;
    if (proc_dispose_wait(m, o))
        return 0;
    if ((ap = app_of(m, o)) != NULL) {
        m->sig_alloc &= ~(1u << ap->guest_bit);
        memset(ap, 0, sizeof(*ap));
    }
    MUI_DisposeObject(o);
    forget(m, o);
    return 0;
}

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
            b->p[b->n++] = '%';
    }
}

static uint32_t mm_request(qrx_mos_t *m)
{
    char text[1024];
    struct sbuf b;
    if (!libs(m))
        return 0;
    b.p = text;
    b.n = 0;
    b.cap = sizeof(text);
    qrx_mos_rawfmt(m, QRX_A(2), QRX_A(3), sb_putc, &b);
    text[b.n] = 0;
    if (m->time_over) {
        /* an unattended run (--seconds): a system requester whose wait ends with the time; the
         * buttons count the same way (1.. from the left, 0 the rightmost). MUI's '_' (key) and
         * '*' (default) marks go. */
        char gads[256], title[128], fmt[2048];
        struct EasyStruct es;
        struct Window *rw;
        LONG r = 0;
        const char *g = (const char *)G(QRX_A(1));
        size_t k = 0;
        for (; g && *g && k + 1 < sizeof(gads); g++)
            if (*g != '_' && *g != '*')
                gads[k++] = *g;
        gads[k] = 0;
        for (k = 0, g = text; *g && k + 2 < sizeof(fmt); g++) {   /* the text as its own format */
            if (*g == '%')
                fmt[k++] = '%';
            fmt[k++] = *g;
        }
        fmt[k] = 0;
        snprintf(title, sizeof(title), "%s", QRX_A(0) ? (const char *)G(QRX_A(0)) : "Request");
        memset(&es, 0, sizeof(es));
        es.es_StructSize = sizeof(es);
        es.es_Title = (CONST_STRPTR)title;
        es.es_TextFormat = (CONST_STRPTR)fmt;
        es.es_GadgetFormat = (CONST_STRPTR)(gads[0] ? gads : "Ok");
        qrx_mos_log(m, "MUI_RequestA: %s [%s]", text, gads);
        rw = BuildEasyRequestArgs(NULL, &es, 0, NULL);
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
    return (uint32_t)MUI_RequestA(host_obj(m, QRX_D(0)), host_obj(m, QRX_D(1)), 0,
                                  (CONST_STRPTR)G(QRX_A(0)), (CONST_STRPTR)G(QRX_A(1)),
                                  (CONST_STRPTR)text, NULL);
}

static uint32_t mm_error(qrx_mos_t *m)
{
    return libs(m) ? (uint32_t)MUI_Error() : 0;
}

static uint32_t mm_seterror(qrx_mos_t *m)
{
    return libs(m) ? (uint32_t)MUI_SetError(QRX_D(0)) : 0;
}

/* MUI_MakeObjectA(type, params): params by type (MUIO_*) */
static uint32_t mm_makeobject(qrx_mos_t *m)
{
    uint32_t type = QRX_D(0), p = QRX_A(0);
    IPTR a[8];
    Object *o;
    int i;
    if (!libs(m))
        return 0;
    memset(a, 0, sizeof(a));
    for (i = 0; i < 8 && p; i++)
        a[i] = RD32(p + (uint32_t)i * 4u);
    switch (type) {
    case MUIO_Label:          a[0] = (IPTR)G((uint32_t)a[0]); break;
    case MUIO_Button:
    case MUIO_Checkmark:
    case MUIO_BarTitle:       a[0] = (IPTR)G((uint32_t)a[0]); break;
    case MUIO_Cycle:
    case MUIO_Radio:          a[0] = (IPTR)G((uint32_t)a[0]); a[1] = str_array(m, (uint32_t)a[1]); break;
    case MUIO_Slider:
    case MUIO_NumericButton:  a[0] = (IPTR)G((uint32_t)a[0]);
                              a[1] = (IPTR)(SIPTR)(int32_t)a[1]; a[2] = (IPTR)(SIPTR)(int32_t)a[2];
                              if (type == MUIO_NumericButton) a[3] = (IPTR)G((uint32_t)a[3]);
                              break;
    case MUIO_String:         a[0] = (IPTR)G((uint32_t)a[0]); break;
    case MUIO_PopButton:      a[0] = value_to_host(m, MUIA_Image_Spec, (uint32_t)a[0]); break;
    case MUIO_Menuitem:       /* the label may be NM_BARLABEL (-1): a separator line */
                              a[0] = (uint32_t)a[0] == 0xFFFFFFFFu ? (IPTR)NM_BARLABEL : (IPTR)G((uint32_t)a[0]);
                              a[1] = (IPTR)G((uint32_t)a[1]); break;
    case MUIO_MenustripNM: {
        /* the guest's struct NewMenu (68k: nm_Type 0, nm_Label 2, nm_CommKey 6, nm_Flags 10,
         * nm_MutualExclude 12, nm_UserData 16; 20 bytes) as a host array. Zune keeps pointers
         * into it, so it stays allocated; labels and keys are guest strings seen directly. */
        uint32_t g = (uint32_t)a[0], n = 0, k;
        struct NewMenu *nm;
        if (!g)
            return 0;
        while (n < 4096 && qrx_mos_rd8(m, g + n * 20u) != NM_END)
            n++;
        nm = calloc(n + 1, sizeof(*nm));
        if (!nm)
            return 0;
        for (k = 0; k < n; k++) {
            uint32_t e = g + k * 20u, lab = RD32(e + 2), key = RD32(e + 6);
            nm[k].nm_Type = qrx_mos_rd8(m, e);
            nm[k].nm_Label = lab == 0xFFFFFFFFu ? NM_BARLABEL : (STRPTR)G(lab);
            nm[k].nm_CommKey = (STRPTR)G(key);
            nm[k].nm_Flags = RD16(e + 10);
            nm[k].nm_MutualExclude = RD32(e + 12);
            nm[k].nm_UserData = (APTR)(IPTR)RD32(e + 16);
        }
        nm[n].nm_Type = NM_END;
        a[0] = (IPTR)nm;
        break;
    }
    default:
        break;
    }
    o = (Object *)MUI_MakeObjectA(type, a);
    return new_object(m, o, 0);
}

/* every mirror the guest holds after a window opened: the program reads _mri(obj),
 * _mwidth(obj)... of its objects straight after set(win, MUIA_Window_Open, TRUE)
 * (Graphos), before Zune called any of them through the program's classes */
static void sync_all(qrx_mos_t *m)
{
    mui_t *s = (mui_t *)m->mui;
    uint32_t i;
    for (i = 0; s && i < MAX_MOBJ; i++)
        if (s->obj[i].host && s->obj[i].guest)
            sync_area(m, s->obj[i].host, s->obj[i].guest);
}

/* intuition's BOOPSI entry points for proxies */
uint32_t qrx_mos_boopsi_setattrs(qrx_mos_t *m)
{
    Object *o;
    struct TagItem *t;
    IPTR r;
    if (qrx_mos_dtpic_owns(QRX_A(0)))
        return 0;
    if (qrx_mos_reggae_owns(QRX_A(0)))
        return qrx_mos_reggae_setattrs(m, QRX_A(0), QRX_A(1));
    o = libs(m) ? host_obj(m, QRX_A(0)) : NULL;
    if (!o)
        return 0;
    t = tags_to_host(m, QRX_A(1));
    if (m->trace && t) {
        int k;
        for (k = 0; k < 64 && t[k].ti_Tag != TAG_DONE; k++)
            qrx_mos_log(m, "  SetAttrs tag %08lx = %08lx", (unsigned long)t[k].ti_Tag,
                        (unsigned long)t[k].ti_Data);
    }
    r = t ? SetAttrsA(o, t) : 0;
    if (t) {
        /* a window Zune could not open (a class refused MUIM_Setup, no room on the screen):
         * the program waits for its input forever, so say so */
        IPTR open = 0;
        int k;
        for (k = 0; k < 64 && t[k].ti_Tag != TAG_DONE; k++)
            if (t[k].ti_Tag == MUIA_Window_Open && t[k].ti_Data) {
                if (GetAttr(MUIA_Window_Open, o, &open) && !open)
                    qrx_mos_log(m, "MUI: window 0x%08x did not open", QRX_A(0));
                else
                    sync_all(m);
            }
    }
    free(t);
    return (uint32_t)r;
}

/* GetAttr(MUIA_Textinput_Contents): a String's contents, or a TextEditor's text (its last line
 * break dropped: Textinput's multi-line contents end with the text) */
static uint32_t ti_contents(qrx_mos_t *m, Object *o, uint32_t store)
{
    IPTR v = 0;
    char *text = NULL;
    uint32_t g = 0;
    size_t n;
    if (!GetAttr(MUIA_String_Contents, o, &v) || !v) {
        text = (char *)DoMethod(o, QRX_MUIM_TextEditor_ExportText);
        v = (IPTR)text;
    }
    if (v) {
        n = strlen((const char *)v);
        if (text && n && text[n - 1] == '\n')
            n--;
        g = qrx_mos_alloc(m, (uint32_t)n + 1u, MEMF_CLEAR);
        if (g)
            qrx_mos_put(m, g, (const void *)v, (uint32_t)n);
    }
    if (text)
        FreeVec(text);
    if (store)
        WR32(store, g);
    return 1;
}

uint32_t qrx_mos_boopsi_getattr(qrx_mos_t *m)
{
    Object *o;
    IPTR v = 0, r;
    if (qrx_mos_dtpic_owns(QRX_A(0)))
        return qrx_mos_dtpic_getattr(m, QRX_D(0), QRX_A(0), QRX_A(1));
    if (qrx_mos_reggae_owns(QRX_A(0)))
        return qrx_mos_reggae_getattr(m, QRX_D(0), QRX_A(0), QRX_A(1));
    o = libs(m) ? host_obj(m, QRX_A(0)) : NULL;
    if (!o)
        return 0;
    if (QRX_D(0) == QRX_MUIA_Process_Task && proc_of(m, o)) {
        proc_t *p = proc_of(m, o);
        if (QRX_A(1))
            WR32(QRX_A(1), proc_alive(m, p) ? p->task : 0);
        return 1;
    }
    if (QRX_D(0) == QRX_MUIA_Textinput_Contents)
        return ti_contents(m, o, QRX_A(1));
    if (m->trace)
        qrx_mos_log(m, "GetAttr(0x%08x) on host object %p", QRX_D(0), (void *)o);
    r = GetAttr(QRX_D(0), o, &v);
    if (!r)
        r = sg_get(o, QRX_D(0), &v);
    if (m->trace)
        qrx_mos_log(m, "  host value %p", (void *)v);
    if (QRX_A(1)) {
        uint32_t gv = value_to_guest(m, QRX_D(0), v);
        WR32(QRX_A(1), gv);
        /* an object handed out (a window's string gadget...): the program may
         * read _rp(obj) and _font(obj) from it straight away */
        if (gv && v && gv != (uint32_t)v && host_obj(m, gv) == (Object *)v)
            sync_area(m, (Object *)v, gv);
    }
    return (uint32_t)r;
}

uint32_t qrx_mos_boopsi_dispose(qrx_mos_t *m)
{
    Object *o;
    if (qrx_mos_dtpic_owns(QRX_A(0))) {
        qrx_mos_dtpic_dispose(m, QRX_A(0));
        return 0;
    }
    if (qrx_mos_reggae_owns(QRX_A(0))) {
        qrx_mos_reggae_dispose(m, QRX_A(0));
        return 0;
    }
    o = libs(m) ? host_obj(m, QRX_A(0)) : NULL;
    if (!o)
        return 0;
    if (proc_dispose_wait(m, o))
        return 0;
    DisposeObject(o);
    forget(m, o);
    return 0;
}

uint32_t qrx_mos_boopsi_newobject(qrx_mos_t *m)
{
    char cls[96];
    struct TagItem *t;
    Object *o;
    uint32_t rg;
    if (!QRX_A(0) && QRX_A(1)) {
        qrx_mos_str(m, QRX_A(1), cls, sizeof(cls));
        if (qrx_mos_reggae_new(m, cls, QRX_A(2), &rg))
            return rg;
    }
    if (QRX_A(0) && qrx_mos_reggae_is_class(QRX_A(0)))
        return qrx_mos_reggae_newcustom(m, QRX_A(0), QRX_A(2));
    if (!libs(m))
        return 0;
    if (QRX_A(0)) {
        gcls_t *c = cls_of_guest(m, QRX_A(0));
        if (!c) {
            qrx_mos_log(m, "NewObjectA with an unknown private class 0x%08x", QRX_A(0));
            return 0;
        }
        t = tags_to_host(m, QRX_A(2));
        o = (Object *)NewObjectA(c->host->mcc_Class, NULL, t);
        if (qrx_mos_env_on("QRX_MOS_MUILOG"))
            log_new_tags(m, "NewObjectA", "private class", o, t);
        free(t);
        return proxy(m, o);
    }
    qrx_mos_str(m, QRX_A(1), cls, sizeof(cls));
    mcc_alias(cls, sizeof(cls));
    if (strcmp(cls, MUIC_Process) == 0)
        return proc_object(m, QRX_A(2));
    t = tags_to_host(m, QRX_A(2));
    if (strcmp(cls, "Listtree.mcc") == 0 && lt_class(m))
        o = (Object *)NewObjectA(lt_class(m)->mcc_Class, NULL, t);
    else
        o = (Object *)NewObjectA(NULL, (UBYTE *)cls, t);
    free(t);
    return new_object(m, o, 0);
}

#else /* no Zune on this host */

uint32_t qrx_mos_boopsi_dispatch(qrx_mos_t *m, uint32_t cls, uint32_t obj, uint32_t msg)
{
    uint32_t rr;
    if (qrx_mos_reggae_dispatch(m, obj, msg, &rr))
        return rr;
    if (qrx_mos_dtpic_dispatch(m, obj, msg, &rr))
        return rr;
    (void)cls;
    qrx_mos_log(m, "DoMethod: no BOOPSI on this host");
    return 0;
}
uint32_t qrx_mos_mui_sigmask(qrx_mos_t *m) { (void)m; return 0; }
int64_t qrx_mos_mui_timer_ms(qrx_mos_t *m) { (void)m; return -1; }
void qrx_mos_mui_timer_wake(qrx_mos_t *m) { (void)m; }
uint32_t qrx_mos_mui_process_entry(qrx_mos_t *m)
{
    m->ppc.cpu.pc = QRX_MOS_MAGIC_SVC + QRX_MOS_SVC_EXIT;
    m->jumped = 1;
    return 0;
}
void qrx_mos_mui_got(qrx_mos_t *m, uint32_t got) { (void)m; (void)got; }
int qrx_mos_mui_active(qrx_mos_t *m) { (void)m; return 0; }
int qrx_mos_mui_poll(qrx_mos_t *m) { (void)m; return 0; }
void qrx_mos_mui_cleanup(qrx_mos_t *m) { (void)m; }

static uint32_t mm_none(qrx_mos_t *m)
{
    qrx_mos_log(m, "MUI: no display on this host (MUI programs run in QRX OS One)");
    return 0;
}
#define mm_newobject mm_none
#define mm_disposeobject mm_none
#define mm_request mm_none
#define mm_error mm_none
#define mm_seterror mm_none
#define mm_makeobject mm_none
#define mm_createcustomclass mm_none
#define mm_deletecustomclass mm_none
#define mm_redraw mm_none
#define mm_requestidcmp mm_none
#define mm_rejectidcmp mm_none
#define mm_obtainpen mm_none
#define mm_releasepen mm_none
#define mm_addclipping mm_none
#define mm_removeclipping mm_none
#define mm_beginrefresh mm_none
#define mm_endrefresh mm_none
#define mm_layout mm_none
#define mm_addclipregion mm_none
#define mm_removeclipregion mm_none
uint32_t qrx_mos_boopsi_setattrs(qrx_mos_t *m)
{
    if (qrx_mos_dtpic_owns(QRX_A(0)))
        return 0;
    if (qrx_mos_reggae_owns(QRX_A(0)))
        return qrx_mos_reggae_setattrs(m, QRX_A(0), QRX_A(1));
    return mm_none(m);
}
uint32_t qrx_mos_boopsi_getattr(qrx_mos_t *m)
{
    if (qrx_mos_dtpic_owns(QRX_A(0)))
        return qrx_mos_dtpic_getattr(m, QRX_D(0), QRX_A(0), QRX_A(1));
    if (qrx_mos_reggae_owns(QRX_A(0)))
        return qrx_mos_reggae_getattr(m, QRX_D(0), QRX_A(0), QRX_A(1));
    return mm_none(m);
}
uint32_t qrx_mos_boopsi_dispose(qrx_mos_t *m)
{
    if (qrx_mos_dtpic_owns(QRX_A(0))) {
        qrx_mos_dtpic_dispose(m, QRX_A(0));
        return 0;
    }
    if (qrx_mos_reggae_owns(QRX_A(0))) {
        qrx_mos_reggae_dispose(m, QRX_A(0));
        return 0;
    }
    return mm_none(m);
}
uint32_t qrx_mos_boopsi_newobject(qrx_mos_t *m)
{
    char cls[96];
    uint32_t rg;
    if (!QRX_A(0) && QRX_A(1)) {
        qrx_mos_str(m, QRX_A(1), cls, sizeof(cls));
        if (qrx_mos_reggae_new(m, cls, QRX_A(2), &rg))
            return rg;
    }
    return mm_none(m);
}

#endif

static const qrx_mos_func_t muimaster_funcs[] = {
    { -30, "MUI_NewObjectA", mm_newobject, 0 },
    { -36, "MUI_DisposeObject", mm_disposeobject, 0 },
    { -42, "MUI_RequestA", mm_request, 0 },
    { -48, "MUI_AllocAslRequest", qrx_mos_asl_alloc_req, 0 },
    { -54, "MUI_AslRequest", qrx_mos_asl_request, 0 },
    { -60, "MUI_FreeAslRequest", qrx_mos_asl_free_req, 0 },
    { -66, "MUI_Error", mm_error, 0 },
    { -72, "MUI_SetError", mm_seterror, 0 },
    { -90, "MUI_RequestIDCMP", mm_requestidcmp, 0 },
    { -96, "MUI_RejectIDCMP", mm_rejectidcmp, 0 },
    { -102, "MUI_Redraw", mm_redraw, 0 },
    { -108, "MUI_CreateCustomClass", mm_createcustomclass, 0 },
    { -114, "MUI_DeleteCustomClass", mm_deletecustomclass, 0 },
    { -120, "MUI_MakeObjectA", mm_makeobject, 0 },
    { -126, "MUI_Layout", mm_layout, 0 },
    { -156, "MUI_ObtainPen", mm_obtainpen, 0 },
    { -162, "MUI_ReleasePen", mm_releasepen, 0 },
    { -168, "MUI_AddClipping", mm_addclipping, 0 },
    { -174, "MUI_RemoveClipping", mm_removeclipping, 0 },
    { -180, "MUI_AddClipRegion", mm_addclipregion, 0 },
    { -186, "MUI_RemoveClipRegion", mm_removeclipregion, 0 },
    { -192, "MUI_BeginRefresh", mm_beginrefresh, 0 },
    { -198, "MUI_EndRefresh", mm_endrefresh, 0 },
};

const qrx_mos_libdef_t qrx_mos_muimaster_lib = {
    "muimaster.library", 20, 6400, 64, muimaster_funcs,
    sizeof(muimaster_funcs) / sizeof(muimaster_funcs[0])
};
