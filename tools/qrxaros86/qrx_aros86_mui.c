/*
 * QRXAROS86: muimaster.library on the guest system's own Zune (QRX OS One 64 only).
 *
 * An AROS MUI program gets proxy objects in its memory: the usual BOOPSI header in front
 * (MinNode, then the class at obj[-1]) and a class whose dispatcher hook enters this layer. The
 * program's DoMethod() is CALLHOOKPKT(OCLASS(obj), obj, msg), an indirect call of that hook's
 * h_Entry: the message is translated and sent to the Zune object behind the proxy.
 *
 * The program's memory is not the host's and is little endian with 4- or 8-byte pointers, so
 * every value is translated: numbers as they are, strings and string arrays as host copies,
 * objects as their Zune objects, hooks as host hooks that call the program's hook back.
 * Which attribute holds what comes from qrx_mos_mui_tab.h (generated from AROS' mui.h by
 * tools/qrxppc/gen_mos_mui.py; QRXMorphOS' bridge uses it too).
 *
 * Signals: MUIM_Application_NewInput hands the program a signal bit of its own; when the program
 * Wait()s for it, this layer waits for the Zune signals (qa_mui_hostmask/qa_mui_got).
 *
 * On Linux there is no Zune: muimaster.library is not offered there.
 */
#include "qrx_aros86.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef __AROS__

const qa_func qa_mui_impl[] = { { 0, NULL, NULL } };
const size_t qa_mui_nimpl = 0;
uint32_t qa_mui_hostmask(qa_ctx *q) { (void)q; return 0; }
void qa_mui_got(qa_ctx *q, uint32_t got) { (void)q; (void)got; }
int qa_mui_available(void) { return 0; }
void qa_mui_cleanup(qa_ctx *q) { (void)q; }

#else

#include <exec/types.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/muimaster.h>
#include <libraries/mui.h>
#include <intuition/classusr.h>
#include <clib/alib_protos.h>
#include <aros/asmcall.h>
#undef A

#define A(i) qa_arg(q, (i))
#define P (q->psize)

enum { MT_UINT = 0, MT_SINT, MT_STR, MT_OBJ, MT_STRARR, MT_HOOK, MT_PTR, MT_MIXED };
#include "../qrxppc/qrx_mos_mui_tab.h"

struct Library *MUIMasterBase;

typedef struct { uint64_t g; Object *h; } omap_t;

struct ghook {                 /* a host hook that calls a hook of the program */
    struct Hook hook;
    qa_ctx *q;
    uint64_t guest;            /* the program's struct Hook */
    int callhook;              /* MUIM_CallHook: the message is an argument array */
};

static struct {
    qa_ctx *q;
    int ready;
    uint64_t gcls;             /* the proxies' class (guest IClass) */
    uint64_t gate;             /* its dispatcher: a trap into mui_dispatch */
    omap_t *map;
    size_t nmap, capmap;
    void **keep;
    size_t nkeep, capkeep;
    uint64_t ring[512];        /* guest copies of strings handed to the program */
    int ringpos;
    int guest_bit;             /* the program's signal for its application */
    ULONG host_mask, received;
    int logged_generic;
    struct { void *h; uint64_t g; } rev[1024];   /* host copies of the program's strings and tag lists */
    int revpos;
    struct gcc *classes;       /* the program's custom classes */
    struct { uint64_t gmsg; Msg hmsg; Object *hobj; } frame[64];   /* host -> program dispatcher calls */
    int nframe;
    uint64_t ggi;              /* a MUI_GlobalInfo in the program's memory (mgi_ApplicationObject) */
} M;

/* a custom class of the program: a Zune subclass whose dispatcher calls the program's one */
struct gcc {
    struct gcc *next;
    uint64_t gmcc, gclass, gsuper, disp;
    unsigned total;            /* instance size up to and with this class */
    struct MUI_CustomClass *hmcc;
};

static void remember(void *h, uint64_t g)
{
    M.rev[M.revpos].h = h;
    M.rev[M.revpos].g = g;
    M.revpos = (M.revpos + 1) % 1024;
}
static uint64_t origin(void *h)
{
    int i;
    if (!h) return 0;
    for (i = 0; i < 1024; i++) if (M.rev[i].h == h) return M.rev[i].g;
    return 0;
}

/* ------------------------------------------------------------------ helpers */
static void *keep(size_t n)
{
    void *p = calloc(1, n ? n : 1);
    if (!p) return NULL;
    if (M.nkeep == M.capkeep) {
        size_t c = M.capkeep ? M.capkeep * 2 : 256;
        void **k = (void **)realloc(M.keep, c * sizeof(*k));
        if (!k) { free(p); return NULL; }
        M.keep = k; M.capkeep = c;
    }
    M.keep[M.nkeep++] = p;
    return p;
}

static uint64_t word(qa_ctx *q, uint64_t a, unsigned i) { return qa_rdptr(q, a + (uint64_t)i * P); }

/* a guest number as a host IPTR: i386 values are 32 bits, the small negative ones (-1 markers,
 * MUIV_ constants below zero) keep their sign */
static IPTR num(qa_ctx *q, uint64_t v)
{
    if (!q->is64 && v >= 0xFFFFFF00u) return (IPTR)(SIPTR)(int32_t)(uint32_t)v;
    return (IPTR)v;
}

static int attr_kind(uint32_t id)
{
    size_t lo = 0, hi = sizeof(qrx_mos_mui_attrs) / sizeof(qrx_mos_mui_attrs[0]);
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (qrx_mos_mui_attrs[mid].id == id) return qrx_mos_mui_attrs[mid].kind;
        if (qrx_mos_mui_attrs[mid].id < id) lo = mid + 1; else hi = mid;
    }
    return -1;
}

static Object *host_obj(uint64_t g)
{
    size_t i;
    if (!g) return NULL;
    for (i = 0; i < M.nmap; i++) if (M.map[i].g == g) return M.map[i].h;
    return NULL;
}
static uint64_t proxy_if_known(Object *h)
{
    size_t i;
    if (!h) return 0;
    for (i = 0; i < M.nmap; i++) if (M.map[i].h == h) return M.map[i].g;
    return 0;
}
#define HDR (8 * P)                /* in front of a custom class's data: MUI_NotifyData */
/* struct _Object in front of an object: MinNode and o_Class, CLASS_INSTANCE_ALIGN'ed; on AArch64
 * AROS_WORSTALIGN is 16, so the header is 32 bytes and o_Class sits 16 bytes before the object */
#define OHDR (q->arm ? 32 : 3 * P)
#define OCLS (q->arm ? 16 : P)

static uint64_t proxy(qa_ctx *q, Object *h)
{
    uint64_t g = proxy_if_known(h), blk;
    if (g || !h) return g;
    if (M.nmap == M.capmap) {
        size_t c = M.capmap ? M.capmap * 2 : 256;
        omap_t *m = (omap_t *)realloc(M.map, c * sizeof(*m));
        if (!m) return 0;
        M.map = m; M.capmap = c;
    }
    blk = qa_alloc(q, OHDR + HDR, 1);              /* MinNode, o_Class, then the object */
    if (!blk) return 0;
    g = blk + OHDR;
    qa_wrptr(q, g - OCLS, M.gcls);
    qa_wrptr(q, g, M.ggi);                         /* mnd_GlobalInfo, for _app(obj) */
    M.map[M.nmap].g = g;
    M.map[M.nmap].h = h;
    M.nmap++;
    return g;
}
static void forget(Object *h)
{
    size_t i;
    for (i = 0; i < M.nmap; i++)
        if (M.map[i].h == h) { M.map[i] = M.map[--M.nmap]; return; }
}

/* a guest string as a host copy (it lives as long as the program) */
static STRPTR gstr(qa_ctx *q, uint64_t g)
{
    char buf[4096];
    size_t n = 0;
    STRPTR s;
    if (!g) return NULL;
    while (n + 1 < sizeof(buf)) {
        uint8_t c;
        if (!qa_read(q, g + n, &c, 1)) break;
        buf[n] = (char)c;
        if (!c) break;
        n++;
    }
    buf[n] = 0;
    s = (STRPTR)keep(n + 1);
    if (s) { memcpy(s, buf, n + 1); remember(s, g); }
    return s;
}

/* readable text in the program's memory, as far as one can tell */
static int looks_like_string(qa_ctx *q, uint64_t g)
{
    uint8_t b[256];
    size_t i;
    if (g < 0x10000u || host_obj(g)) return 0;
    for (i = 0; i < sizeof(b); i++) {
        if (!qa_read(q, g + i, &b[i], 1)) return 0;
        if (!b[i]) return i > 0;
        if (b[i] < 0x20 && b[i] != '\n' && b[i] != '\t' && b[i] != 0x1B) return 0;
    }
    return 0;
}

static IPTR str_array(qa_ctx *q, uint64_t g)
{
    STRPTR *a;
    unsigned n = 0, i;
    if (!g) return 0;
    while (n < 1024 && word(q, g, n)) n++;
    a = (STRPTR *)keep((n + 1) * sizeof(STRPTR));
    if (!a) return 0;
    for (i = 0; i < n; i++) a[i] = gstr(q, word(q, g, i));
    return (IPTR)a;
}

/* a host string as a guest copy: kept until 128 more have been handed out */
static uint64_t str_to_guest(qa_ctx *q, const char *s)
{
    size_t n;
    uint64_t g;
    if (!s) return 0;
    n = strlen(s) + 1;
    g = qa_alloc(q, n, 0);
    if (!g) return 0;
    qa_write(q, g, s, n);
    if (M.ring[M.ringpos]) qa_free(q, M.ring[M.ringpos]);
    M.ring[M.ringpos] = g;
    M.ringpos = (M.ringpos + 1) % 512;
    return g;
}

/* ------------------------------------------------------------------- hooks */
static uint64_t guest_tmp(qa_ctx *q, size_t n)
{
    uint64_t g = qa_alloc(q, n, 1);
    if (!g) return 0;
    if (M.ring[M.ringpos]) qa_free(q, M.ring[M.ringpos]);
    M.ring[M.ringpos] = g;
    M.ringpos = (M.ringpos + 1) % 512;
    return g;
}

AROS_UFH3(IPTR, ghook_entry,
          AROS_UFHA(struct Hook *, h, A0),
          AROS_UFHA(Object *, obj, A2),
          AROS_UFHA(APTR, msg, A1))
{
    AROS_USERFUNC_INIT
    struct ghook *gh = (struct ghook *)h;
    qa_ctx *q = gh->q;
    uint64_t args[3], gm = 0, fn = qa_rdptr(q, gh->guest + 2 * P);
    int ok = 0, i;
    if (!fn) return 0;
    if (gh->callhook && msg) {
        /* MUIM_CallHook's arguments: objects back to their proxies, the rest as they are */
        IPTR *a = (IPTR *)msg;
        gm = guest_tmp(q, 8 * P);
        for (i = 0; gm && i < 8; i++) {
            uint64_t p = proxy_if_known((Object *)a[i]);
            qa_wrptr(q, gm + (uint64_t)i * P, p ? p : (uint64_t)a[i]);
        }
    }
    args[0] = gh->guest;
    args[1] = proxy_if_known(obj);
    args[2] = gm;
    return (IPTR)qa_call_guest(q, fn, 3, args, &ok);
    AROS_USERFUNC_EXIT
}

static struct Hook *host_hook(qa_ctx *q, uint64_t g, int callhook)
{
    struct ghook *gh;
    if (!g) return NULL;
    gh = (struct ghook *)keep(sizeof(*gh));
    if (!gh) return NULL;
    gh->hook.h_Entry = (HOOKFUNC)ghook_entry;
    gh->q = q;
    gh->guest = g;
    gh->callhook = callhook;
    return &gh->hook;
}

/* ------------------------------------------------------------- translation */
static IPTR value_to_host(qa_ctx *q, uint32_t attr, uint64_t v)
{
    Object *o;
    switch (attr_kind(attr)) {
    case MT_SINT: return q->is64 ? (IPTR)v : (IPTR)(SIPTR)(int32_t)(uint32_t)v;
    case MT_UINT: return (IPTR)v;
    case MT_STR:
        if (!v || num(q, v) == (IPTR)-1) return num(q, v);
        return (IPTR)gstr(q, v);
    case MT_OBJ: return (IPTR)host_obj(v);
    case MT_STRARR: return str_array(q, v);
    case MT_HOOK:
        if (v < 0x1000u || num(q, v) >= (IPTR)-0x1000) return num(q, v);   /* MUIV_..._Hook_String etc. */
        return (IPTR)host_hook(q, v, 0);
    case MT_PTR: return 0;       /* a guest structure Zune cannot read (a NewMenu, a DiskObject...) */
    case MT_MIXED: return looks_like_string(q, v) ? (IPTR)gstr(q, v) : num(q, v);
    default:
        if ((o = host_obj(v)) != NULL) return (IPTR)o;
        if (looks_like_string(q, v)) return (IPTR)gstr(q, v);
        return num(q, v);
    }
}

static uint64_t value_to_guest(qa_ctx *q, uint32_t attr, IPTR v)
{
    uint64_t p;
    switch (attr_kind(attr)) {
    case MT_STR: return v ? (origin((void *)v) ? origin((void *)v) : str_to_guest(q, (const char *)v)) : 0;
    case MT_OBJ: return proxy(q, (Object *)v);
    case MT_STRARR: case MT_PTR: case MT_HOOK: return 0;
    case MT_UINT: case MT_SINT: return (uint64_t)v;
    default:
        p = proxy_if_known((Object *)v);
        if (!p) p = origin((void *)v);
        return p ? p : (q->is64 ? (uint64_t)v : (uint64_t)(uint32_t)v);
    }
}

/* the program's tag list as a host one (calloc'ed, the caller frees it) */
static struct TagItem *tags_to_host(qa_ctx *q, uint64_t list)
{
    struct TagItem *t;
    size_t n = 0, cap = 32, guard = 0;
    uint64_t list0 = list;
    t = (struct TagItem *)calloc(cap, sizeof(*t));
    if (!t) return NULL;
    while (list && guard++ < 4096) {
        /* ti_Tag is a ULONG in an IPTR-sized slot: the upper half of a 64-bit slot is not part of it */
        uint64_t tag = qa_rdptr(q, list) & 0xFFFFFFFFu, data = qa_rdptr(q, list + P);
        list += 2 * P;
        if (tag == TAG_DONE) break;
        if (tag == TAG_IGNORE) continue;
        if (tag == TAG_MORE) { list = data; continue; }
        if (tag == TAG_SKIP) { list += data * 2 * P; continue; }
        if (n + 2 >= cap) {
            struct TagItem *nt = (struct TagItem *)realloc(t, cap * 2 * sizeof(*t));
            if (!nt) break;
            t = nt; cap *= 2;
        }
        t[n].ti_Tag = (Tag)tag;
        t[n].ti_Data = value_to_host(q, (uint32_t)tag, data);
        n++;
    }
    t[n].ti_Tag = TAG_DONE;
    t[n].ti_Data = 0;
    remember(t, list0);
    return t;
}
static void tags_free(struct TagItem *t)
{
    int i;
    if (!t) return;
    for (i = 0; i < 1024; i++) if (M.rev[i].h == t) M.rev[i].h = NULL;
    free(t);
}

/* the inner method of a notification or PushMethod, n words */
static void method_to_host(qa_ctx *q, uint64_t mp, unsigned n, IPTR *out)
{
    uint32_t method = (uint32_t)word(q, mp, 0);
    unsigned i;
    if (n > 16) n = 16;
    for (i = 0; i < n; i++) {
        uint64_t v = word(q, mp, i);
        IPTR h;
        if (i == 0) h = (IPTR)v;
        else if (method == MUIM_CallHook && i == 1) h = (IPTR)host_hook(q, v, 1);
        else if (v == MUIV_TriggerValue || v == MUIV_NotTriggerValue) h = (IPTR)v;
        else if ((method == MUIM_Set || method == MUIM_NoNotifySet) && i == 2) h = value_to_host(q, (uint32_t)word(q, mp, 1), v);
        else if (host_obj(v)) h = (IPTR)host_obj(v);
        else if (method != MUIM_CallHook && looks_like_string(q, v)) h = (IPTR)gstr(q, v);
        else h = num(q, v);
        out[i] = h;
    }
}

static uint64_t ret_to_guest(qa_ctx *q, IPTR r)
{
    uint64_t p = proxy_if_known((Object *)r);
    if (p) return p;
    return q->is64 ? (uint64_t)r : (uint64_t)(uint32_t)r;
}

/* ----------------------------------------------------------------- methods */
#define CALL(o, a) (super ? DoSuperMethodA(super, (o), (Msg)(a)) : DoMethodA((o), (Msg)(a)))
static IPTR do_method(qa_ctx *q, Object *o, uint64_t msg, Class *super)
{
    uint32_t id = (uint32_t)word(q, msg, 0);
    IPTR a[24];
    unsigned i;
    memset(a, 0, sizeof(a));
    a[0] = id;
    switch (id) {
    case OM_NEW: {                        /* only as a super call: o is the class */
        struct TagItem *t = tags_to_host(q, word(q, msg, 1));
        IPTR r;
        if (!t) return 0;
        a[1] = (IPTR)t;
        r = CALL(o, a);
        tags_free(t);
        return r;
    }
    case OM_DISPOSE:
        break;
    case OM_SET:
    case OM_UPDATE: {
        struct TagItem *t = tags_to_host(q, word(q, msg, 1));
        IPTR r;
        if (!t) return 0;
        a[1] = (IPTR)t;
        a[3] = id == OM_UPDATE ? (IPTR)word(q, msg, 3) : 0;
        r = CALL(o, a);
        tags_free(t);
        return r;
    }
    case OM_GET: {
        uint32_t attr = (uint32_t)word(q, msg, 1);
        uint64_t store = word(q, msg, 2);
        IPTR v = 0, r;
        a[1] = attr;
        a[2] = (IPTR)&v;
        r = CALL(o, a);
        if (store && r) qa_wrptr(q, store, value_to_guest(q, attr, v));
        return r;
    }
    case OM_ADDMEMBER:
    case OM_REMMEMBER:
    case MUIM_Family_AddHead:
    case MUIM_Family_AddTail:
    case MUIM_Family_Remove:
        a[1] = (IPTR)host_obj(word(q, msg, 1));
        break;
    case MUIM_Set:
    case MUIM_NoNotifySet:
        a[1] = (IPTR)word(q, msg, 1);
        a[2] = value_to_host(q, (uint32_t)a[1], word(q, msg, 2));
        break;
    case MUIM_MultiSet:
        a[1] = (IPTR)word(q, msg, 1);
        a[2] = value_to_host(q, (uint32_t)a[1], word(q, msg, 2));
        for (i = 3; i < 23; i++) {
            uint64_t v = word(q, msg, i);
            a[i] = (IPTR)host_obj(v);
            if (!v) break;
        }
        break;
    case MUIM_Notify: {
        /* TrigAttr, TrigVal, DestObj, FollowParams, then the method */
        uint32_t attr = (uint32_t)word(q, msg, 1);
        uint64_t val = word(q, msg, 2), dest = word(q, msg, 3), n = word(q, msg, 4);
        a[1] = attr;
        a[2] = val == MUIV_EveryTime ? (IPTR)MUIV_EveryTime : value_to_host(q, attr, val);
        a[3] = host_obj(dest) ? (IPTR)host_obj(dest) : num(q, dest);   /* MUIV_Notify_Self/Window/Application */
        a[4] = (IPTR)n;
        if (n > 16) n = 16;
        method_to_host(q, msg + 5 * P, (unsigned)n, a + 5);
        break;
    }
    case MUIM_Application_PushMethod: {
        uint64_t dest = word(q, msg, 1), cnt = word(q, msg, 2);
        a[1] = (IPTR)host_obj(dest);
        if (!a[1]) return 0;
        a[2] = (IPTR)cnt;
        method_to_host(q, msg + 3 * P, (unsigned)(cnt & 0xF), a + 3);
        break;
    }
    case MUIM_CallHook:
        a[1] = (IPTR)host_hook(q, word(q, msg, 1), 1);
        for (i = 2; i < 10; i++) {
            uint64_t v = word(q, msg, i);
            a[i] = host_obj(v) ? (IPTR)host_obj(v) : num(q, v);
        }
        break;
    case MUIM_Application_NewInput:
    case MUIM_Application_Input: {
        uint64_t sp = word(q, msg, 1);
        ULONG hs = M.received;
        IPTR r;
        M.received = 0;
        if (id == MUIM_Application_Input) hs = 0;
        a[1] = (IPTR)&hs;
        r = CALL(o, a);
        if (id == MUIM_Application_NewInput) {
            M.host_mask = hs;
            if (sp) qa_wr32(q, sp, hs ? 1u << M.guest_bit : 0u);
        } else {
            M.host_mask = hs;
            if (sp) qa_wr32(q, sp, hs ? 1u << M.guest_bit : 0u);
        }
        return r;
    }
    case QRX_MUIM_Window_SetCycleChain:
        for (i = 1; i < 23; i++) {
            uint64_t v = word(q, msg, i);
            a[i] = (IPTR)host_obj(v);
            if (!v) break;
        }
        break;
    case MUIM_List_InsertSingle:          /* Entry, Pos: entries are text here */
        a[1] = (IPTR)gstr(q, word(q, msg, 1));
        a[2] = num(q, word(q, msg, 2));
        break;
    case MUIM_List_Insert: {              /* Entries, Count, Pos */
        uint64_t ents = word(q, msg, 1);
        int64_t cnt = q->is64 ? (int64_t)word(q, msg, 2) : (int64_t)(int32_t)word(q, msg, 2);
        unsigned k, n = cnt < 0 ? 0 : (unsigned)cnt;
        IPTR *arr;
        if (cnt < 0) while (n < 65536 && word(q, ents, n)) n++;
        arr = (IPTR *)keep((n + 1) * sizeof(IPTR));
        for (k = 0; arr && k < n; k++) arr[k] = (IPTR)gstr(q, word(q, ents, k));
        a[1] = (IPTR)arr;
        a[2] = (IPTR)(SIPTR)cnt;
        a[3] = num(q, word(q, msg, 3));
        break;
    }
    case MUIM_List_GetEntry: {            /* Pos, APTR *Entry */
        IPTR e = 0, r;
        uint64_t store = word(q, msg, 2);
        a[1] = num(q, word(q, msg, 1));
        a[2] = (IPTR)&e;
        r = CALL(o, a);
        if (store) qa_wrptr(q, store, e ? str_to_guest(q, (const char *)e) : 0);
        return r;
    }
    default:
        /* other methods: up to 8 arguments, objects and text translated */
        for (i = 1; i < 9; i++) {
            uint64_t v = word(q, msg, i);
            Object *h = host_obj(v);
            a[i] = h ? (IPTR)h : (looks_like_string(q, v) ? (IPTR)gstr(q, v) : num(q, v));
        }
        if (q->trace) qa_log(q, "MUI method 0x%08x passed with generic arguments", (unsigned)id);
        break;
    }
    return CALL(o, a);
}

#undef CALL

/* ----------------------------------------------------------- custom classes */
static struct gcc *gcc_host(Class *cl)
{
    struct gcc *c;
    for (c = M.classes; c; c = c->next) if (c->hmcc && c->hmcc->mcc_Class == cl) return c;
    return NULL;
}
static struct gcc *gcc_guest(uint64_t g)     /* by its MUI_CustomClass, class or super class */
{
    struct gcc *c;
    if (!g) return NULL;
    for (c = M.classes; c; c = c->next) if (c->gmcc == g || c->gclass == g || c->gsuper == g) return c;
    return NULL;
}

/* a proxy with room for the program's instance data */
static uint64_t proxy_cc(qa_ctx *q, Object *h, struct gcc *c)
{
    uint64_t g = proxy_if_known(h), blk;
    if (g || !h) return g;
    if (M.nmap == M.capmap) {
        size_t n = M.capmap ? M.capmap * 2 : 256;
        omap_t *m = (omap_t *)realloc(M.map, n * sizeof(*m));
        if (!m) return 0;
        M.map = m; M.capmap = n;
    }
    blk = qa_alloc(q, OHDR + c->total, 1);
    if (!blk) return 0;
    g = blk + OHDR;
    qa_wrptr(q, g - OCLS, c->gclass);
    qa_wrptr(q, g, M.ggi);
    M.map[M.nmap].g = g;
    M.map[M.nmap].h = h;
    M.nmap++;
    return g;
}

/* a host tag list in the program's memory */
static uint64_t tags_to_guest(qa_ctx *q, struct TagItem *t)
{
    struct TagItem *x = t;
    size_t n = 0, i = 0, guard = 0;
    uint64_t g;
    if (!t) return 0;
    if ((g = origin(t)) != 0) return g;
    while (x && guard++ < 4096) {
        if (x->ti_Tag == TAG_DONE) break;
        if (x->ti_Tag == TAG_MORE) { x = (struct TagItem *)x->ti_Data; continue; }
        if (x->ti_Tag == TAG_SKIP) { x += x->ti_Data + 1; continue; }
        if (x->ti_Tag != TAG_IGNORE) n++;
        x++;
    }
    g = guest_tmp(q, (n + 1) * 2 * P);
    if (!g) return 0;
    x = t; guard = 0;
    while (x && i < n && guard++ < 4096) {
        if (x->ti_Tag == TAG_DONE) break;
        if (x->ti_Tag == TAG_MORE) { x = (struct TagItem *)x->ti_Data; continue; }
        if (x->ti_Tag == TAG_SKIP) { x += x->ti_Data + 1; continue; }
        if (x->ti_Tag != TAG_IGNORE) {
            qa_wrptr(q, g + i * 2 * P, (uint64_t)x->ti_Tag);
            qa_wrptr(q, g + i * 2 * P + P, value_to_guest(q, (uint32_t)x->ti_Tag, x->ti_Data));
            i++;
        }
        x++;
    }
    return g;
}

#define STORE_MARK 0x51525853u

/* a host message for the program's dispatcher */
static uint64_t msg_to_guest(qa_ctx *q, Msg msg, uint64_t *store)
{
    IPTR *m = (IPTR *)msg;
    uint64_t g = guest_tmp(q, 12 * P);
    unsigned i;
    *store = 0;
    if (!g) return 0;
    qa_wrptr(q, g, (uint32_t)m[0]);
    switch ((uint32_t)m[0]) {
    case OM_NEW: case OM_SET: case OM_UPDATE:
        qa_wrptr(q, g + P, tags_to_guest(q, (struct TagItem *)m[1]));
        qa_wrptr(q, g + 3 * P, (uint32_t)m[3]);
        break;
    case OM_GET:
        qa_wrptr(q, g + P, (uint32_t)m[1]);
        *store = guest_tmp(q, P);
        if (*store) qa_wrptr(q, *store, STORE_MARK);
        qa_wrptr(q, g + 2 * P, *store);
        break;
    case OM_DISPOSE:
        break;
    default:
        for (i = 1; i < 9; i++) qa_wrptr(q, g + (uint64_t)i * P, value_to_guest(q, 0, m[i]));
        break;
    }
    return g;
}

/* Zune calls a method of a custom class's object: the program's dispatcher runs */
AROS_UFH3(IPTR, cc_dispatch,
          AROS_UFHA(Class *, cl, A0),
          AROS_UFHA(Object *, obj, A2),
          AROS_UFHA(Msg, msg, A1))
{
    AROS_USERFUNC_INIT
    qa_ctx *q = M.q;
    struct gcc *c = gcc_host(cl), *tc;
    uint64_t gobj, gmsg, store, args[3], r;
    IPTR res;
    int ok = 0;
    if (!c || !q || M.nframe >= 64) return DoSuperMethodA(cl, obj, msg);
    if (msg->MethodID == OM_NEW) {
        tc = gcc_host((Class *)obj);
        gobj = (tc ? tc : c)->gclass;
    } else if (!(gobj = proxy_if_known(obj)))
        return DoSuperMethodA(cl, obj, msg);
    gmsg = msg_to_guest(q, msg, &store);
    if (!gmsg) return DoSuperMethodA(cl, obj, msg);
    M.frame[M.nframe].gmsg = gmsg;
    M.frame[M.nframe].hmsg = msg;
    M.frame[M.nframe].hobj = obj;
    M.nframe++;
    args[0] = c->gclass;
    args[1] = gobj;
    args[2] = gmsg;
    r = qa_call_guest(q, c->disp, 3, args, &ok);
    M.nframe--;
    if (!ok) qa_log(q, "MUI: the dispatcher of a custom class stopped (method 0x%08x)", (unsigned)msg->MethodID);
    if (msg->MethodID == OM_GET && store) {
        uint64_t v = qa_rdptr(q, store);
        IPTR *m = (IPTR *)msg;
        if (v != STORE_MARK && m[2]) *(IPTR *)m[2] = value_to_host(q, (uint32_t)m[1], v);
    }
    if (msg->MethodID == OM_NEW) return (IPTR)host_obj(r);
    res = (IPTR)host_obj(r);
    return res ? res : num(q, r);
    AROS_USERFUNC_EXIT
}

/* the program's DoSuperMethod: cl_Super of its class is a class whose dispatcher is the gate */
static uint64_t super_call(qa_ctx *q, struct gcc *c)
{
    Class *hcl = c->hmcc->mcc_Class;
    uint64_t gm = A(2);
    uint32_t id = (uint32_t)word(q, gm, 0);
    int f = M.nframe - 1;
    Object *ho;
    IPTR r;
    if (id == OM_NEW) ho = f >= 0 ? M.frame[f].hobj : (Object *)hcl;    /* the class made */
    else ho = host_obj(A(1));
    if (!ho) return 0;
    if (f >= 0 && M.frame[f].gmsg == gm) r = DoSuperMethodA(hcl, ho, M.frame[f].hmsg);
    else r = do_method(q, ho, gm, hcl);
    if (id == OM_NEW) {
        struct gcc *tc = gcc_host((Class *)ho);
        return r ? proxy_cc(q, (Object *)r, tc ? tc : c) : 0;
    }
    if (id == OM_DISPOSE) forget(ho);
    return ret_to_guest(q, r);
}

/* the proxies' dispatcher: (class, object, message) as the program's DoMethod calls it */
static uint64_t mui_dispatch(qa_ctx *q)
{
    struct gcc *c = gcc_guest(A(0));
    Object *h;
    if (c && A(0) == c->gsuper) return super_call(q, c);
    h = host_obj(A(1));
    if (!h) {
        qa_log(q, "MUI: a method 0x%08x for an object this layer does not know (%llx)",
               (unsigned)word(q, A(2), 0), (unsigned long long)A(1));
        return 0;
    }
    return ret_to_guest(q, do_method(q, h, A(2), NULL));
}

static const qa_func gate_funcs[] = { { -6, "Dispatch", mui_dispatch } };
static const qa_libdef gate_lib = { "qrxaros86-mui-gate", 1, gate_funcs, 1, 0, 2, NULL, 0 };

static int ready(qa_ctx *q)
{
    uint64_t base;
    int b;
    if (M.ready) return M.ready > 0;
    M.ready = -1;
    M.q = q;
    if (!MUIMasterBase) MUIMasterBase = OpenLibrary((CONST_STRPTR)"muimaster.library", 19);
    if (!MUIMasterBase) { qa_log(q, "muimaster.library: Zune is not there"); return 0; }
    base = qa_make_lib(q, &gate_lib);
    M.gate = base ? qa_rdptr(q, base - P) : 0;
    M.gcls = qa_alloc(q, 64 * P, 1);           /* struct IClass: the Hook cl_Dispatcher first */
    if (!M.gate || !M.gcls) return 0;
    qa_wrptr(q, M.gcls + 2 * P, M.gate);       /* h_Entry */
    M.ggi = qa_alloc(q, 16 * P, 1);
    for (b = 30; b >= 16; b--) if (!(q->sig_alloc & (1u << b))) break;
    M.guest_bit = b;
    q->sig_alloc |= 1u << b;
    M.ready = 1;
    return 1;
}

/* ------------------------------------------------------------ muimaster.library */
static uint64_t mm_newobject(qa_ctx *q)
{
    STRPTR cls;
    struct TagItem *t;
    Object *h;
    if (!ready(q)) return 0;
    cls = gstr(q, A(0));
    t = tags_to_host(q, A(1));
    if (!cls || !t) { free(t); return 0; }
    h = MUI_NewObjectA((ClassID)cls, t);
    tags_free(t);
    if (!h) { qa_log(q, "MUI_NewObject(\"%s\") failed", (char *)cls); return 0; }
    if (q->trace) qa_log(q, "MUI_NewObject(\"%s\") = %p", (char *)cls, (void *)h);
    if (!strcmp((char *)cls, MUIC_Application) && M.ggi && !qa_rdptr(q, M.ggi + P))
        qa_wrptr(q, M.ggi + P, proxy(q, h));   /* mgi_ApplicationObject */
    return proxy(q, h);
}

static IPTR newmenu_to_host(qa_ctx *q, uint64_t g)
{
    struct NewMenu *nm;
    unsigned n = 0, i;
    const aros86_layout *L_ = q->L;
    if (!g) return 0;
    while (n < 512 && qa_rd8(q, g + (uint64_t)n * L_->NewMenu_SIZE + L_->NewMenu_nm_Type) != NM_END) n++;
    nm = (struct NewMenu *)keep((n + 1) * sizeof(*nm));
    if (!nm) return 0;
    for (i = 0; i < n; i++) {
        uint64_t e = g + (uint64_t)i * L_->NewMenu_SIZE, lab = qa_rdptr(q, e + L_->NewMenu_nm_Label);
        nm[i].nm_Type = qa_rd8(q, e + L_->NewMenu_nm_Type);
        nm[i].nm_Label = num(q, lab) == (IPTR)-1 ? NM_BARLABEL : (lab ? gstr(q, lab) : NULL);
        nm[i].nm_CommKey = (STRPTR)gstr(q, qa_rdptr(q, e + L_->NewMenu_nm_CommKey));
        nm[i].nm_Flags = qa_rd16(q, e + L_->NewMenu_nm_Flags);
        nm[i].nm_MutualExclude = (LONG)qa_rd32(q, e + L_->NewMenu_nm_MutualExclude);
        nm[i].nm_UserData = (APTR)(IPTR)qa_rdptr(q, e + L_->NewMenu_nm_UserData);
    }
    nm[n].nm_Type = NM_END;
    return (IPTR)nm;
}

static uint64_t mm_makeobject(qa_ctx *q)
{
    uint32_t type = (uint32_t)A(0);
    uint64_t p = A(1);
    IPTR h[8];
    unsigned i;
    Object *o;
    if (!ready(q)) return 0;
    memset(h, 0, sizeof(h));
    for (i = 0; p && i < 6; i++) {
        uint64_t v = word(q, p, i);
        if (type == MUIO_MenustripNM && i == 0) h[i] = newmenu_to_host(q, v);
        else if ((type == MUIO_Cycle || type == MUIO_Radio) && i == 1) h[i] = str_array(q, v);
        else if (looks_like_string(q, v)) h[i] = (IPTR)gstr(q, v);
        else h[i] = num(q, v);
    }
    o = MUI_MakeObjectA((LONG)type, h);
    if (q->trace) qa_log(q, "MUI_MakeObject(%u, %lx, %lx) = %p", (unsigned)type, (unsigned long)h[0], (unsigned long)h[1], (void *)o);
    return proxy(q, o);
}

static uint64_t mm_disposeobject(qa_ctx *q)
{
    Object *h = host_obj(A(0));
    if (!h) return 0;
    MUI_DisposeObject(h);
    forget(h);
    return 0;
}

static uint64_t mm_request(qa_ctx *q)
{
    char text[2048];
    Object *app, *win;
    STRPTR title, gad, fmt;
    IPTR arg[1];
    if (!ready(q)) return 0;
    app = host_obj(A(0));
    win = host_obj(A(1));
    title = gstr(q, A(3));
    gad = gstr(q, A(4));
    fmt = gstr(q, A(5));
    if (!fmt || !gad) return 0;
    qa_rawdofmt(q, (const char *)fmt, A(6), text, sizeof(text), NULL);
    arg[0] = (IPTR)text;
    return (uint64_t)MUI_RequestA(app, win, (LONGBITS)A(2), title, gad, (CONST_STRPTR)"%s", arg);
}

static uint64_t mm_createcc(qa_ctx *q)
{
    struct gcc *c, *parent = NULL;
    STRPTR sup = NULL;
    unsigned off, size = (unsigned)(uint32_t)A(3);
    if (!ready(q)) return 0;
    if (A(2) && !(parent = gcc_guest(A(2)))) {
        qa_log(q, "MUI_CreateCustomClass: a super class this layer does not know");
        return 0;
    }
    if (!parent) sup = gstr(q, A(1));
    c = (struct gcc *)keep(sizeof(*c));
    if (!c) return 0;
    c->hmcc = MUI_CreateCustomClass(NULL, (ClassID)sup, parent ? parent->hmcc : NULL, 0, (APTR)cc_dispatch);
    if (!c->hmcc) { qa_log(q, "MUI_CreateCustomClass(\"%s\") failed", sup ? (char *)sup : "(custom)"); return 0; }
    off = parent ? parent->total : HDR;
    c->total = off + ((size + 7u) & ~7u);
    c->disp = A(4);
    c->gmcc = qa_alloc(q, 12 * P, 1);
    c->gclass = qa_alloc(q, 16 * P, 1);
    c->gsuper = qa_alloc(q, 16 * P, 1);
    if (!c->gmcc || !c->gclass || !c->gsuper) return 0;
    qa_wrptr(q, c->gclass + 2 * P, c->disp);              /* cl_Dispatcher.h_Entry */
    qa_wrptr(q, c->gclass + 6 * P, c->gsuper);            /* cl_Super */
    qa_wr16(q, c->gclass + 8 * P, (uint16_t)off);         /* cl_InstOffset */
    qa_wr16(q, c->gclass + 8 * P + 2, (uint16_t)size);    /* cl_InstSize */
    qa_wrptr(q, c->gclass + 9 * P, c->gmcc);              /* cl_UserData */
    qa_wrptr(q, c->gsuper + 2 * P, M.gate);
    qa_wrptr(q, c->gsuper + 8 * P, 0);
    qa_wrptr(q, c->gmcc + 5 * P, c->gsuper);              /* mcc_Super */
    qa_wrptr(q, c->gmcc + 6 * P, c->gclass);              /* mcc_Class */
    c->next = M.classes;
    M.classes = c;
    if (q->trace) qa_log(q, "MUI custom class on %s, %u bytes of data", sup ? (char *)sup : "a custom class", size);
    return c->gmcc;
}
static uint64_t mm_deletecc(qa_ctx *q)
{
    struct gcc *c = gcc_guest(A(0)), **pp;
    if (!c || c->gmcc != A(0)) return 0;
    for (pp = &M.classes; *pp; pp = &(*pp)->next) if (*pp == c) { *pp = c->next; break; }
    return MUI_DeleteCustomClass(c->hmcc) ? 1 : 0;
}

static uint64_t mm_error(qa_ctx *q) { return ready(q) ? (uint64_t)(uint32_t)MUI_Error() : 0; }
static uint64_t mm_seterror(qa_ctx *q) { return ready(q) ? (uint64_t)(uint32_t)MUI_SetError((LONG)A(0)) : 0; }
static uint64_t mm_zero(qa_ctx *q) { (void)q; return 0; }

/* --------------------------------------------- intuition's BOOPSI calls on proxies */
static uint64_t i_setattrsa(qa_ctx *q)
{
    Object *h = host_obj(A(0));
    struct TagItem *t;
    IPTR r;
    if (!h) return 0;
    t = tags_to_host(q, A(1));
    if (!t) return 0;
    r = SetAttrsA(h, t);
    tags_free(t);
    return (uint64_t)r;
}
static uint64_t i_getattr(qa_ctx *q)
{
    uint32_t attr = (uint32_t)A(0);
    Object *h = host_obj(A(1));
    uint64_t store = A(2);
    IPTR v = 0, r;
    if (!h) return 0;
    r = GetAttr(attr, h, &v);
    if (store && r) qa_wrptr(q, store, value_to_guest(q, attr, v));
    return (uint64_t)r;
}
static uint64_t i_disposeobject(qa_ctx *q)
{
    Object *h = host_obj(A(0));
    if (!h) return 0;
    DisposeObject(h);
    forget(h);
    return 0;
}
static uint64_t i_newobjecta(qa_ctx *q)
{
    STRPTR cls;
    struct TagItem *t;
    Object *h;
    if (A(0) && ready(q)) {
        struct gcc *c = gcc_guest(A(0));
        if (c && A(0) == c->gclass) {
            t = tags_to_host(q, A(2));
            if (!t) return 0;
            h = NewObjectA(c->hmcc->mcc_Class, NULL, t);
            tags_free(t);
            if (!h) return 0;
            return proxy_if_known(h) ? proxy_if_known(h) : proxy_cc(q, h, c);
        }
    }
    if (A(0) || !A(1) || !ready(q)) {
        qa_log(q, "NewObjectA of a private class: not supported yet");
        return 0;
    }
    cls = gstr(q, A(1));
    t = tags_to_host(q, A(2));
    if (!cls || !t) { free(t); return 0; }
    h = NewObjectA(NULL, (ClassID)cls, t);
    tags_free(t);
    return proxy(q, h);
}

const qa_func qa_mui_impl[] = {
    { 0, "MUI_NewObjectA", mm_newobject }, { 0, "MUI_DisposeObject", mm_disposeobject },
    { 0, "MUI_RequestA", mm_request }, { 0, "MUI_MakeObjectA", mm_makeobject },
    { 0, "MUI_Error", mm_error }, { 0, "MUI_SetError", mm_seterror },
    { 0, "MUI_AllocAslRequest", mm_zero }, { 0, "MUI_AslRequest", mm_zero }, { 0, "MUI_FreeAslRequest", mm_zero },
    { 0, "MUI_GetClass", mm_zero }, { 0, "MUI_FreeClass", mm_zero },
    { 0, "SetAttrsA", i_setattrsa }, { 0, "GetAttr", i_getattr }, { 0, "DisposeObject", i_disposeobject },
    { 0, "NewObjectA", i_newobjecta },
    { 0, "MUI_CreateCustomClass", mm_createcc }, { 0, "MUI_DeleteCustomClass", mm_deletecc },
};
const size_t qa_mui_nimpl = sizeof(qa_mui_impl) / sizeof(qa_mui_impl[0]);

int qa_mui_available(void) { return 1; }

/* the Zune signals the program's application waits for */
uint32_t qa_mui_hostmask(qa_ctx *q) { (void)q; return M.ready > 0 ? (uint32_t)M.host_mask : 0; }
void qa_mui_got(qa_ctx *q, uint32_t got)
{
    if (M.ready <= 0 || !(got & M.host_mask)) return;
    M.received |= got & M.host_mask;
    q->sig_recvd |= 1u << M.guest_bit;
}

void qa_mui_cleanup(qa_ctx *q)
{
    size_t i;
    (void)q;
    while (M.classes) {
        struct gcc *c = M.classes;
        M.classes = c->next;
        if (c->hmcc) MUI_DeleteCustomClass(c->hmcc);
    }
    for (i = 0; i < M.nkeep; i++) free(M.keep[i]);
    free(M.keep);
    free(M.map);
    if (MUIMasterBase) CloseLibrary(MUIMasterBase);
    MUIMasterBase = NULL;
    memset(&M, 0, sizeof(M));
}

#endif
