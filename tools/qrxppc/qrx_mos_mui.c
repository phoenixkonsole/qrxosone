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

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define RD16(a) qrx_mos_rd16(m, (a))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define MEMF_CLEAR (1u << 16)

enum { MT_UINT = 0, MT_SINT, MT_STR, MT_OBJ, MT_STRARR, MT_HOOK, MT_PTR, MT_MIXED };
#include "qrx_mos_mui_tab.h"

#define DISPATCH_PC QRX_MOS_MAGIC_LIB(QRX_MOS_BOOPSI_LIB, 0)

static int __attribute__((unused)) attr_kind(uint32_t id)
{
    int lo = 0, hi = (int)(sizeof(qrx_mos_mui_attrs) / sizeof(qrx_mos_mui_attrs[0])) - 1;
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
#include <proto/muimaster.h>
#include <proto/utility.h>
#include <libraries/mui.h>
#include <intuition/classusr.h>
#include <aros/asmcall.h>
#include <proto/alib.h>
#include <dos/dos.h>

#define G(p) ((p) ? (void *)(m->mem + (p)) : NULL)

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
};

#define MAX_MOBJ 4096
#define MAX_MAPP 8
#define MAX_KEEP 1024

typedef struct {
    mobj_t obj[MAX_MOBJ];
    mapp_t app[MAX_MAPP];
    void *keep[MAX_KEEP];       /* host copies that live as long as the program */
    uint32_t nkeep;
    uint32_t class_proxy;       /* the one guest IClass of all proxies */
    int warned;
} mui_t;

static mui_t *state(qrx_mos_t *m)
{
    if (!m->mui) {
        mui_t *s = (mui_t *)calloc(1, sizeof(mui_t));
        uint32_t cls, gate;
        if (!s)
            return NULL;
        m->mui = s;
        /* struct IClass: cl_Dispatcher (struct Hook) first */
        cls = qrx_mos_alloc(m, 64, MEMF_CLEAR);
        gate = qrx_mos_alloc(m, 16, MEMF_CLEAR);
        WR16(gate, 0xFF00);                /* TRAP_LIB */
        WR32(gate + 4, DISPATCH_PC);
        WR32(cls + 8, gate);               /* h_Entry */
        WR32(cls + 12, DISPATCH_PC);       /* h_SubEntry */
        s->class_proxy = cls;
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

static uint32_t proxy(qrx_mos_t *m, Object *h)
{
    mui_t *s = state(m);
    uint32_t i, free_i = MAX_MOBJ, b;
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
    b = qrx_mos_alloc(m, 32, MEMF_CLEAR);   /* MinNode, class, then the object */
    if (!b)
        return 0;
    WR32(b + 8, s->class_proxy);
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
            WR32(gmsg + (uint32_t)i * 4u, p ? p : (uint32_t)a[i]);
        }
    } else if (!gh->callhook) {
        qrx_mos_log(m, "MUI hook 0x%08x of an attribute: not supported yet", gh->guest);
        return 0;
    }
    r = qrx_mos_call_hook(m, gh->guest, proxy(m, obj), gmsg);
    if (gmsg)
        qrx_mos_dealloc(m, gmsg);
    return r;

    AROS_USERFUNC_EXIT
}

static struct Hook *host_hook(qrx_mos_t *m, uint32_t g, int callhook)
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
    switch (attr_kind(attr)) {
    case MT_SINT:
        return (IPTR)(SIPTR)(int32_t)v;
    case MT_UINT:
        return (IPTR)v;
    case MT_STR:
    case MT_PTR:
        return (IPTR)G(v);
    case MT_OBJ:
        return (IPTR)host_obj(m, v);
    case MT_STRARR:
        return str_array(m, v);
    case MT_HOOK:
        return (IPTR)host_hook(m, v, 0);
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
        t[n].ti_Data = value_to_host(m, tag, d);
        n++;
    }
    if (t) {
        t[n].ti_Tag = TAG_DONE;
        t[n].ti_Data = 0;
    }
    return t;
}

/* host attribute value -> guest */
static uint32_t value_to_guest(qrx_mos_t *m, uint32_t attr, IPTR v)
{
    uint8_t *p = (uint8_t *)v;
    switch (attr_kind(attr)) {
    case MT_OBJ:
        return proxy(m, (Object *)v);
    case MT_STR:
    case MT_MIXED:
    case MT_PTR:
        if (!v)
            return 0;
        if (p >= m->mem && p < m->mem + m->mem_size)
            return (uint32_t)(p - m->mem);
        if (attr_kind(attr) == MT_PTR || (attr_kind(attr) == MT_MIXED && v < 0x100000u))
            return (uint32_t)v;
        {   /* a string in host memory: copy it to the guest */
            size_t n = strlen((const char *)p);
            uint32_t g = qrx_mos_alloc(m, (uint32_t)n + 1u, MEMF_CLEAR);
            if (g)
                qrx_mos_put(m, g, p, (uint32_t)n);
            return g;
        }
    default:
        return (uint32_t)v;
    }
}

/* ------------------------------------------------------------- methods */

static uint32_t do_method(qrx_mos_t *m, Object *o, uint32_t msg)
{
    uint32_t id = RD32(msg), i;
    IPTR a[24];

    memset(a, 0, sizeof(a));
    a[0] = id;
    switch (id) {
    case OM_SET:
    case OM_UPDATE: {
        struct TagItem *t = tags_to_host(m, RD32(msg + 4));
        IPTR r = t ? SetAttrsA(o, t) : 0;
        free(t);
        return (uint32_t)r;
    }
    case OM_GET: {
        uint32_t attr = RD32(msg + 4), store = RD32(msg + 8);
        IPTR v = 0;
        IPTR r = GetAttr(attr, o, &v);
        if (store)
            WR32(store, value_to_guest(m, attr, v));
        return (uint32_t)r;
    }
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
        uint32_t n = RD32(msg + 16), method;
        a[1] = attr;
        a[2] = (val == MUIV_EveryTime) ? (IPTR)MUIV_EveryTime : value_to_host(m, attr, val);
        a[3] = (dest >= 0x1000u) ? (IPTR)host_obj(m, dest) : (IPTR)(SIPTR)(int32_t)dest;
        a[4] = n;
        if (n > 16)
            n = 16;
        method = RD32(msg + 20);
        for (i = 0; i < n; i++) {
            uint32_t v = RD32(msg + 20 + i * 4);
            IPTR h;
            if (i == 0)
                h = v;
            else if (method == QRX_MUIM_CallHook && i == 1)
                h = (IPTR)host_hook(m, v, 1);
            else if ((method == QRX_MUIM_Set || method == QRX_MUIM_NoNotifySet) && i == 2)
                h = (v == MUIV_TriggerValue || v == MUIV_NotTriggerValue)
                        ? (IPTR)v : value_to_host(m, RD32(msg + 24), v);
            else if (v == MUIV_TriggerValue || v == MUIV_NotTriggerValue)
                h = v;
            else if (host_obj(m, v))
                h = (IPTR)host_obj(m, v);
            else if (looks_like_string(m, v))
                h = (IPTR)G(v);
            else
                h = num(v);
            a[5 + i] = h;
        }
        break;
    }
    case QRX_MUIM_CallHook:
        a[1] = (IPTR)host_hook(m, RD32(msg + 4), 1);
        for (i = 2; i < 10; i++)
            a[i] = RD32(msg + i * 4);
        break;
    case QRX_MUIM_Application_NewInput: {
        uint32_t sp = RD32(msg + 4);
        mapp_t *ap = app_of(m, o);
        ULONG hs = 0;
        IPTR r;
        if (ap) {
            hs = ap->received;
            ap->received = 0;
        }
        r = DoMethod(o, MUIM_Application_NewInput, (IPTR)&hs);
        if (ap) {
            ap->host_mask = hs;
            if (sp)
                WR32(sp, hs ? (1u << ap->guest_bit) : 0u);
        }
        return (uint32_t)r;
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
        a[1] = (IPTR)G(RD32(msg + 4));
        a[2] = (IPTR)(SIPTR)(int32_t)RD32(msg + 8);
        break;
    case QRX_MUIM_List_Insert: {       /* Entries, Count, Pos */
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
        break;
    }
    case QRX_MUIM_List_GetEntry: {     /* Pos, APTR *Entry */
        IPTR e = 0, r;
        uint32_t store = RD32(msg + 8);
        r = DoMethod(o, MUIM_List_GetEntry, (IPTR)(SIPTR)(int32_t)RD32(msg + 4), (IPTR)&e);
        if (store) {
            uint8_t *p = (uint8_t *)e;
            WR32(store, (p >= m->mem && p < m->mem + m->mem_size) ? (uint32_t)(p - m->mem) : 0u);
        }
        return (uint32_t)r;
    }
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
    return (uint32_t)DoMethodA(o, (Msg)a);
}

uint32_t qrx_mos_boopsi_dispatch(qrx_mos_t *m, uint32_t cls, uint32_t obj, uint32_t msg)
{
    Object *o = libs(m) ? host_obj(m, obj) : NULL;
    (void)cls;
    if (!o) {
        qrx_mos_log(m, "DoMethod on 0x%08x: not a QRXMorphOS object", obj);
        return 0;
    }
    return do_method(m, o, msg);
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

void qrx_mos_mui_cleanup(qrx_mos_t *m)
{
    mui_t *s = (mui_t *)m->mui;
    uint32_t i;
    if (!s)
        return;
    for (i = 0; i < MAX_MAPP; i++)
        if (s->app[i].app)
            MUI_DisposeObject(s->app[i].app);   /* a program that stopped early */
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
    if (is_app) {
        mui_t *s = state(m);
        uint32_t i, k;
        for (i = 0; s && i < MAX_MAPP; i++) {
            if (!s->app[i].app) {
                s->app[i].app = o;
                s->app[i].guest_bit = 0;
                for (k = 31; k >= 16; k--) {
                    if (!(m->sig_alloc & (1u << k))) {
                        m->sig_alloc |= 1u << k;
                        s->app[i].guest_bit = k;
                        break;
                    }
                }
                break;
            }
        }
    }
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
    t = tags_to_host(m, QRX_A(1));
    o = (Object *)MUI_NewObjectA((ClassID)cls, t);
    free(t);
    if (!o && m->trace)
        qrx_mos_log(m, "MUI_NewObjectA(\"%s\") failed", cls);
    return new_object(m, o, strcmp(cls, MUIC_Application) == 0);
}

static uint32_t mm_disposeobject(qrx_mos_t *m)
{
    Object *o = host_obj(m, QRX_A(0));
    mapp_t *ap;
    if (!o)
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
    case MUIO_Menuitem:       a[0] = (IPTR)G((uint32_t)a[0]); a[1] = (IPTR)G((uint32_t)a[1]); break;
    case MUIO_MenustripNM:
        qrx_mos_log(m, "MUI_MakeObject(MUIO_MenustripNM): not supported yet");
        return 0;
    default:
        break;
    }
    o = (Object *)MUI_MakeObjectA(type, a);
    return new_object(m, o, 0);
}

/* intuition's BOOPSI entry points for proxies */
uint32_t qrx_mos_boopsi_setattrs(qrx_mos_t *m)
{
    Object *o = libs(m) ? host_obj(m, QRX_A(0)) : NULL;
    struct TagItem *t;
    IPTR r;
    if (!o)
        return 0;
    t = tags_to_host(m, QRX_A(1));
    r = t ? SetAttrsA(o, t) : 0;
    free(t);
    return (uint32_t)r;
}

uint32_t qrx_mos_boopsi_getattr(qrx_mos_t *m)
{
    Object *o = libs(m) ? host_obj(m, QRX_A(0)) : NULL;
    IPTR v = 0, r;
    if (!o)
        return 0;
    if (m->trace)
        qrx_mos_log(m, "GetAttr(0x%08x) on host object %p", QRX_D(0), (void *)o);
    r = GetAttr(QRX_D(0), o, &v);
    if (m->trace)
        qrx_mos_log(m, "  host value %p", (void *)v);
    if (QRX_A(1))
        WR32(QRX_A(1), value_to_guest(m, QRX_D(0), v));
    return (uint32_t)r;
}

uint32_t qrx_mos_boopsi_dispose(qrx_mos_t *m)
{
    Object *o = libs(m) ? host_obj(m, QRX_A(0)) : NULL;
    if (!o)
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
    if (!libs(m))
        return 0;
    if (QRX_A(0)) {
        qrx_mos_log(m, "NewObjectA with a private class: not supported yet");
        return 0;
    }
    qrx_mos_str(m, QRX_A(1), cls, sizeof(cls));
    t = tags_to_host(m, QRX_A(2));
    o = (Object *)NewObjectA(NULL, (UBYTE *)cls, t);
    free(t);
    return new_object(m, o, 0);
}

#else /* no Zune on this host */

uint32_t qrx_mos_boopsi_dispatch(qrx_mos_t *m, uint32_t cls, uint32_t obj, uint32_t msg)
{
    (void)cls; (void)obj; (void)msg;
    qrx_mos_log(m, "DoMethod: no BOOPSI on this host");
    return 0;
}
uint32_t qrx_mos_mui_sigmask(qrx_mos_t *m) { (void)m; return 0; }
void qrx_mos_mui_got(qrx_mos_t *m, uint32_t got) { (void)m; (void)got; }
int qrx_mos_mui_active(qrx_mos_t *m) { (void)m; return 0; }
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
uint32_t qrx_mos_boopsi_setattrs(qrx_mos_t *m) { return mm_none(m); }
uint32_t qrx_mos_boopsi_getattr(qrx_mos_t *m) { return mm_none(m); }
uint32_t qrx_mos_boopsi_dispose(qrx_mos_t *m) { return mm_none(m); }
uint32_t qrx_mos_boopsi_newobject(qrx_mos_t *m) { return mm_none(m); }

#endif

static const qrx_mos_func_t muimaster_funcs[] = {
    { -30, "MUI_NewObjectA", mm_newobject, 0 },
    { -36, "MUI_DisposeObject", mm_disposeobject, 0 },
    { -42, "MUI_RequestA", mm_request, 0 },
    { -66, "MUI_Error", mm_error, 0 },
    { -72, "MUI_SetError", mm_seterror, 0 },
    { -120, "MUI_MakeObjectA", mm_makeobject, 0 },
};

const qrx_mos_libdef_t qrx_mos_muimaster_lib = {
    "muimaster.library", 20, 0, 64, muimaster_funcs,
    sizeof(muimaster_funcs) / sizeof(muimaster_funcs[0])
};
