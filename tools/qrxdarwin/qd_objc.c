/* QRXDarwin: the Objective-C runtime (the legacy "Objective-C 1" ABI of 32-bit PowerPC programs) natively
 * on the host, without Apple's libobjc.
 *
 * Classes, metaclasses, method lists, categories and protocols stay where the compiler put them: in the
 * __OBJC segment of the program and its PowerPC frameworks. When an image is initialised its classes are
 * registered and linked (the superclass names in the class structures become class pointers), its
 * selector and class references are fixed up and +load runs. The runtime's own tables (class names,
 * method lists per class, the method cache, retain counts, autorelease pools) live on the host.
 *
 * Native classes (NSObject, NSAutoreleasePool, the toll-free bridged CoreFoundation classes, Foundation
 * and AppKit as far as they exist) are real class structures in the PowerPC space as well, whose method
 * implementations are HLE stubs: programs subclass them, introspect them and call them like their own.
 *
 * objc_msgSend is a stub li r0,N / sc / bctr: the native part finds the implementation and puts it into
 * CTR, so the method runs with the caller's registers and stack frame (tail call). Programs compiled with
 * -fobjc-direct-dispatch call the commpage address 0xfffeff00; a trampoline there jumps to it.
 * See docs/QRXDARWIN.md. */
#define _GNU_SOURCE
#include "qd.h"
#include "qd_objc.h"

#include <stdlib.h>
#include <string.h>

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))

/* class structure (32 bit): isa, super_class, name, version, info, instance_size, ivars, methodLists,
 * cache, protocols */
#define C_ISA 0
#define C_SUPER 4
#define C_NAME 8
#define C_VERSION 12
#define C_INFO 16
#define C_ISIZE 20
#define C_IVARS 24
#define C_METHODS 28
#define C_CACHE 32
#define C_PROTOCOLS 36
#define CLASS_SIZE 40

#define CLS_CLASS 0x1
#define CLS_META 0x2
#define CLS_INITIALIZED 0x4
#define CLS_POSING 0x8
#define CLS_MAPPED 0x10
#define CLS_FLUSH_CACHE 0x20
#define CLS_GROW_CACHE 0x40
#define CLS_NEED_BIND 0x80
#define CLS_METHOD_ARRAY 0x100
#define CLS_JAVA_HYBRID 0x200
#define CLS_INITIALIZING 0x800
#define CLS_NO_METHOD_ARRAY 0x4000
#define CLS_HAS_LOAD_METHOD 0x8000

static int objc_ready;
static int trace_msgs = -1;            /* QRX_DARWIN_OBJC=1: every message */

/* ---- selectors: one canonical string address per name ---- */
typedef struct { char *name; uint32_t sel; } selent_t;
static selent_t *sels;
static uint32_t nsel_slots, nsels;

static uint32_t hstr(const char *s)
{
    uint32_t x = 2166136261u;
    while (*s) x = (x ^ (uint8_t)*s++) * 16777619u;
    return x;
}

/* the selector for a name; `have` is the program's own copy of the string (used as the selector when
 * the name is new) or 0 */
static uint32_t sel_intern(qd_t *q, const char *name, uint32_t have)
{
    if (!sels || (nsels + 1) * 2 > nsel_slots) {
        uint32_t n = nsel_slots ? nsel_slots * 2 : 16384;
        selent_t *t = calloc(n, sizeof *t);
        for (uint32_t i = 0; i < nsel_slots; i++)
            if (sels[i].name) {
                uint32_t k = hstr(sels[i].name) & (n - 1);
                while (t[k].name) k = (k + 1) & (n - 1);
                t[k] = sels[i];
            }
        free(sels);
        sels = t;
        nsel_slots = n;
    }
    uint32_t k = hstr(name) & (nsel_slots - 1);
    while (sels[k].name) {
        if (!strcmp(sels[k].name, name))
            return sels[k].sel;
        k = (k + 1) & (nsel_slots - 1);
    }
    if (!have) {
        uint32_t n = (uint32_t)strlen(name) + 1;
        have = qd_data_alloc(q, n, 4);
        memcpy(qd_ptr(q, have), name, n);
    }
    sels[k].name = strdup(name);
    sels[k].sel = have;
    nsels++;
    return have;
}
uint32_t qd_objc_sel(qd_t *q, const char *name) { return sel_intern(q, name, 0); }
static uint32_t sel_fix(qd_t *q, uint32_t s) { return s ? sel_intern(q, qd_str(q, s), s) : 0; }
static const char *sel_name(qd_t *q, uint32_t sel) { return sel ? qd_str(q, sel) : "(null)"; }

/* ---- classes ---- */
typedef struct {
    uint32_t addr;          /* class or metaclass structure */
    uint32_t *lists;        /* method lists, newest (categories) first */
    int nlists, cap;
    int initialized, placeholder;
    uint32_t alias;         /* a copy of another class structure (the CoreFoundation classes): its methods */
} ocls_t;
static ocls_t *cls_tab;
static uint32_t ncls_slots, ncls;

static ocls_t *cls_get(uint32_t addr)
{
    if (!addr || !cls_tab) return NULL;
    uint32_t k = (addr >> 3) * 2654435761u & (ncls_slots - 1);
    while (cls_tab[k].addr) {
        if (cls_tab[k].addr == addr) return &cls_tab[k];
        k = (k + 1) & (ncls_slots - 1);
    }
    return NULL;
}
static ocls_t *cls_add(uint32_t addr)
{
    ocls_t *c = cls_get(addr);
    if (c) return c;
    if (!cls_tab || (ncls + 1) * 2 > ncls_slots) {
        uint32_t n = ncls_slots ? ncls_slots * 2 : 8192;
        ocls_t *t = calloc(n, sizeof *t);
        for (uint32_t i = 0; i < ncls_slots; i++)
            if (cls_tab[i].addr) {
                uint32_t k = (cls_tab[i].addr >> 3) * 2654435761u & (n - 1);
                while (t[k].addr) k = (k + 1) & (n - 1);
                t[k] = cls_tab[i];
            }
        free(cls_tab);
        cls_tab = t;
        ncls_slots = n;
    }
    uint32_t k = (addr >> 3) * 2654435761u & (ncls_slots - 1);
    while (cls_tab[k].addr) k = (k + 1) & (ncls_slots - 1);
    cls_tab[k].addr = addr;
    ncls++;
    return &cls_tab[k];
}

/* class names -> classes */
typedef struct { char *name; uint32_t cls; } nament_t;
static nament_t *names;
static uint32_t nname_slots, nnames;
static uint32_t name_get(const char *n)
{
    if (!names || !n) return 0;
    uint32_t k = hstr(n) & (nname_slots - 1);
    while (names[k].name) {
        if (!strcmp(names[k].name, n)) return names[k].cls;
        k = (k + 1) & (nname_slots - 1);
    }
    return 0;
}
static void name_set(const char *n, uint32_t cls)
{
    if (!names || (nnames + 1) * 2 > nname_slots) {
        uint32_t s = nname_slots ? nname_slots * 2 : 4096;
        nament_t *t = calloc(s, sizeof *t);
        for (uint32_t i = 0; i < nname_slots; i++)
            if (names[i].name) {
                uint32_t k = hstr(names[i].name) & (s - 1);
                while (t[k].name) k = (k + 1) & (s - 1);
                t[k] = names[i];
            }
        free(names);
        names = t;
        nname_slots = s;
    }
    uint32_t k = hstr(n) & (nname_slots - 1);
    while (names[k].name) {
        if (!strcmp(names[k].name, n)) { names[k].cls = cls; return; }
        k = (k + 1) & (nname_slots - 1);
    }
    names[k].name = strdup(n);
    names[k].cls = cls;
    nnames++;
}

static uint32_t isa_of(qd_t *q, uint32_t o) { return o ? qd_r32(q, o) : 0; }
static uint32_t super_of(qd_t *q, uint32_t c) { return c ? qd_r32(q, c + C_SUPER) : 0; }
static int is_meta(qd_t *q, uint32_t c) { return (qd_r32(q, c + C_INFO) & CLS_META) != 0; }
static const char *cname(qd_t *q, uint32_t c) { return c && cls_get(c) ? qd_str(q, qd_r32(q, c + C_NAME)) : "?"; }

/* ---- method cache: (class, selector) -> implementation ---- */
#define CACHE_SIZE 65536
static struct { uint32_t cls, sel, imp; } cache[CACHE_SIZE];
static void cache_flush(void) { memset(cache, 0, sizeof cache); }

static void cls_add_list(ocls_t *c, uint32_t list, int front)
{
    if (!list) return;
    if (c->nlists == c->cap) {
        c->cap = c->cap ? c->cap * 2 : 4;
        c->lists = realloc(c->lists, c->cap * sizeof *c->lists);
    }
    if (front) {
        memmove(c->lists + 1, c->lists, c->nlists * sizeof *c->lists);
        c->lists[0] = list;
    } else
        c->lists[c->nlists] = list;
    c->nlists++;
    cache_flush();
}

/* method lists: obsolete, count, {name, types, imp}...; names are made canonical once */
static void list_fix(qd_t *q, uint32_t list)
{
    uint32_t n = qd_r32(q, list + 4);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t e = list + 8 + 12 * i;
        qd_w32(q, e, sel_fix(q, qd_r32(q, e)));
    }
}

/* a method in the class itself (not its superclasses): the address of its entry */
static uint32_t method_own(qd_t *q, uint32_t cls, uint32_t sel)
{
    ocls_t *c = cls_get(cls);
    if (c && c->alias) c = cls_get(c->alias);
    if (!c) return 0;
    for (int l = 0; l < c->nlists; l++) {
        uint32_t list = c->lists[l], n = qd_r32(q, list + 4);
        for (uint32_t i = 0; i < n; i++)
            if (qd_r32(q, list + 8 + 12 * i) == sel)
                return list + 8 + 12 * i;
    }
    return 0;
}
static uint32_t method_find(qd_t *q, uint32_t cls, uint32_t sel)
{
    for (int d = 0; cls && d < 64; d++, cls = super_of(q, cls)) {
        uint32_t m = method_own(q, cls, sel);
        if (m) return m;
    }
    return 0;
}
static uint32_t imp_lookup(qd_t *q, uint32_t cls, uint32_t sel)
{
    uint32_t k = ((cls >> 3) ^ (sel >> 2) * 40503u) & (CACHE_SIZE - 1);
    if (cache[k].cls == cls && cache[k].sel == sel)
        return cache[k].imp;
    uint32_t m = method_find(q, cls, sel), imp = m ? qd_r32(q, m + 8) : 0;
    if (imp) {
        cache[k].cls = cls;
        cache[k].sel = sel;
        cache[k].imp = imp;
    }
    return imp;
}

/* ---- class structures ---- */
static uint32_t ref_name(qd_t *q, const char *n) { return n ? qd_strdup(q, n) : 0; }

/* a new class and its metaclass in the PowerPC space (not yet linked to a superclass) */
static uint32_t class_new(qd_t *q, const char *name, uint32_t super, uint32_t isize)
{
    uint32_t cls = qd_data_alloc(q, 2 * CLASS_SIZE, 16), meta = cls + CLASS_SIZE;
    uint32_t nm = ref_name(q, name);
    qd_w32(q, cls + C_ISA, meta);
    qd_w32(q, cls + C_NAME, nm);
    qd_w32(q, cls + C_INFO, CLS_CLASS | CLS_NO_METHOD_ARRAY);
    qd_w32(q, cls + C_ISIZE, isize);
    qd_w32(q, meta + C_NAME, nm);
    qd_w32(q, meta + C_INFO, CLS_META | CLS_NO_METHOD_ARRAY);
    qd_w32(q, meta + C_ISIZE, CLASS_SIZE);
    cls_add(cls);
    cls_add(meta);
    if (super) {
        qd_w32(q, cls + C_SUPER, super);
        qd_w32(q, meta + C_SUPER, isa_of(q, super));
        qd_w32(q, meta + C_ISA, isa_of(q, isa_of(q, super)));   /* the root's metaclass */
        if (qd_r32(q, super + C_ISIZE) > isize)
            qd_w32(q, cls + C_ISIZE, qd_r32(q, super + C_ISIZE));
    } else {                     /* a root class: its metaclass inherits from the class */
        qd_w32(q, meta + C_SUPER, cls);
        qd_w32(q, meta + C_ISA, meta);
    }
    return cls;
}

static int missing_log = -1;
static uint32_t root_class;     /* NSObject */
static uint32_t ensure_class(qd_t *q, const char *name);

/* a class the program needs but nobody defines: it answers every message with nil and says so */
static uint32_t placeholder(qd_t *q, const char *name)
{
    uint32_t c = class_new(q, name, root_class, 64);
    cls_get(c)->placeholder = 1;
    name_set(name, c);
    if (missing_log)
        fprintf(stderr, "qrx-darwin: objc: class %s is not implemented (placeholder)\n", name);
    return c;
}

/* ---- native classes ---- */
static uint32_t nil_word;          /* a blr: where nil receivers and unknown messages return through */

static uint32_t native_list(qd_t *q, const char *cls, const qd_objc_method_t *m, int meta)
{
    int n = 0;
    for (const qd_objc_method_t *e = m; e && e->sel; e++)
        if ((e->sel[0] == '+') == meta) n++;
    if (!n) return 0;
    uint32_t list = qd_data_alloc(q, 8 + 12 * n, 4), i = 0;
    qd_w32(q, list + 4, n);
    for (const qd_objc_method_t *e = m; e->sel; e++) {
        if ((e->sel[0] == '+') != meta) continue;
        const char *s = e->sel + (e->sel[0] == '+' || e->sel[0] == '-');
        char *label;
        if (asprintf(&label, "%c[%s %s]", meta ? '+' : '-', cls, s) < 0) label = (char *)s;
        uint32_t ent = list + 8 + 12 * i++;
        qd_w32(q, ent, qd_objc_sel(q, s));
        qd_w32(q, ent + 4, ref_name(q, e->types ? e->types : "@8@0:4"));
        qd_w32(q, ent + 8, qd_stub_for(q, label, e->fn));
    }
    return list;
}

uint32_t qd_objc_define(qd_t *q, const char *name, const char *super, uint32_t isize, const qd_objc_method_t *m)
{
    uint32_t cls = name_get(name);
    if (!cls) {
        uint32_t sc = super ? ensure_class(q, super) : 0;
        cls = class_new(q, name, sc, isize);
        name_set(name, cls);
    } else if (cls_get(cls)->placeholder && missing_log)
        fprintf(stderr, "qrx-darwin: objc: %s defined after use\n", name);
    qd_objc_add_methods(q, cls, m);
    return cls;
}

void qd_objc_add_methods(qd_t *q, uint32_t cls, const qd_objc_method_t *m)
{
    const char *n = qd_str(q, qd_r32(q, cls + C_NAME));
    cls_add_list(cls_get(cls), native_list(q, n, m, 0), 1);
    cls_add_list(cls_get(isa_of(q, cls)), native_list(q, n, m, 1), 1);
}

void qd_objc_alias_class(qd_t *q, uint32_t addr, uint32_t cls)
{
    (void)q;
    cls_add(addr)->alias = cls;
    cache_flush();
}

uint32_t qd_objc_class(qd_t *q, const char *name) { (void)q; return name_get(name); }
static uint32_t ensure_class(qd_t *q, const char *name)
{
    uint32_t c = name_get(name);
    if (!c) c = qd_objc_native_class(q, name);    /* Foundation, AppKit: defined on first use */
    if (!c) c = name_get(name);
    return c ? c : placeholder(q, name);
}

/* ---- objects ---- */
typedef struct { uint32_t obj, rc; } rcent_t;
static rcent_t *rcs;
static uint32_t nrc_slots, nrcs;
static rcent_t *rc_slot(uint32_t o, int make)
{
    if (make && (!rcs || (nrcs + 1) * 2 > nrc_slots)) {
        uint32_t n = nrc_slots ? nrc_slots * 2 : 16384;
        rcent_t *t = calloc(n, sizeof *t);
        for (uint32_t i = 0; i < nrc_slots; i++)
            if (rcs[i].obj && rcs[i].rc) {
                uint32_t k = (rcs[i].obj >> 3) * 2654435761u & (n - 1);
                while (t[k].obj) k = (k + 1) & (n - 1);
                t[k] = rcs[i];
            }
        free(rcs);
        rcs = t;
        nrc_slots = n;
        nrcs = 0;
        for (uint32_t i = 0; i < n; i++) if (t[i].obj) nrcs++;
    }
    if (!rcs) return NULL;
    uint32_t k = (o >> 3) * 2654435761u & (nrc_slots - 1);
    while (rcs[k].obj) {
        if (rcs[k].obj == o) return &rcs[k];
        k = (k + 1) & (nrc_slots - 1);
    }
    if (!make) return NULL;
    rcs[k].obj = o;
    rcs[k].rc = 0;
    nrcs++;
    return &rcs[k];
}
/* extra references beyond the first: absent = 1 reference */
uint32_t qd_objc_retain_count(uint32_t o) { rcent_t *e = rc_slot(o, 0); return e && e->rc ? e->rc : 1; }
/* QRX_DARWIN_TRACE_RC=Class: reports each retain and release of that class's instances */
static void rc_trace(qd_t *q, uint32_t o, const char *what, uint32_t rc);
uint32_t qd_objc_retain(qd_t *q, uint32_t o)
{
    if (!o) return 0;
    rcent_t *e = rc_slot(o, 1);
    e->rc = (e->rc ? e->rc : 1) + 1;
    rc_trace(q, o, "retain", e->rc);
    return o;
}
/* returns 1 when the last reference went away */
static int rc_release(uint32_t o)
{
    rcent_t *e = rc_slot(o, 0);
    if (!e || e->rc <= 1) {
        if (e) e->rc = 0;        /* stays in the table as a tombstone; rebuilt on growth */
        return 1;
    }
    e->rc--;
    return 0;
}

uint32_t qd_objc_alloc(qd_t *q, uint32_t cls, uint32_t extra)
{
    uint32_t size = qd_r32(q, cls + C_ISIZE) + extra;
    if (size < 4) size = 4;
    uint32_t o = qd_malloc(q, size);
    memset(qd_ptr(q, o), 0, size);
    qd_w32(q, o, cls);
    return o;
}

/* ---- autorelease pools (one stack per thread) ---- */
#define MAX_POOL_THREADS 32
static struct { uint32_t thread; uint32_t *objs; uint32_t n, cap; uint32_t *marks; uint32_t nmarks, capmarks; } pools[MAX_POOL_THREADS];
static int pool_for(qd_t *q)
{
    uint32_t t = qd_thread_self(q);
    int free_i = -1;
    for (int i = 0; i < MAX_POOL_THREADS; i++) {
        if (pools[i].thread == t && (pools[i].nmarks || pools[i].n)) return i;
        if (free_i < 0 && !pools[i].nmarks && !pools[i].n) free_i = i;
    }
    if (free_i < 0) free_i = 0;
    pools[free_i].thread = t;
    return free_i;
}
uint32_t qd_objc_autorelease(qd_t *q, uint32_t o)
{
    if (!o) return 0;
    int p = pool_for(q);
    if (pools[p].n == pools[p].cap) {
        pools[p].cap = pools[p].cap ? pools[p].cap * 2 : 1024;
        pools[p].objs = realloc(pools[p].objs, pools[p].cap * 4);
    }
    pools[p].objs[pools[p].n++] = o;
    return o;
}
static void pool_push(qd_t *q, uint32_t pool)
{
    int p = pool_for(q);
    if (pools[p].nmarks == pools[p].capmarks) {
        pools[p].capmarks = pools[p].capmarks ? pools[p].capmarks * 2 : 64;
        pools[p].marks = realloc(pools[p].marks, pools[p].capmarks * 8);
    }
    pools[p].marks[2 * pools[p].nmarks] = pool;
    pools[p].marks[2 * pools[p].nmarks + 1] = pools[p].n;
    pools[p].nmarks++;
}
static void pool_pop(qd_t *q, uint32_t pool)
{
    int p = pool_for(q);
    int m = (int)pools[p].nmarks - 1;
    while (m >= 0 && pool && pools[p].marks[2 * m] != pool) m--;
    if (m < 0) return;
    uint32_t start = pools[p].marks[2 * m + 1];
    pools[p].nmarks = m;
    /* objects released by dealloc methods may add to the pool again: release until it is empty */
    while (pools[p].n > start) {
        uint32_t o = pools[p].objs[--pools[p].n];
        qd_objc_release(q, o);
        p = pool_for(q);
    }
}

/* ---- messaging ---- */
static uint32_t s_initialize, s_load, s_dealloc, s_release, s_retain, s_autorelease, s_forward, s_resolveI, s_resolveC;

/* log once per class and selector */
static void unknown(qd_t *q, uint32_t cls, uint32_t sel, uint32_t self)
{
    static struct { uint32_t c, s; } seen[4096];
    uint32_t k = ((cls >> 3) ^ (sel >> 2) * 40503u) & 4095;
    if (seen[k].c == cls && seen[k].s == sel) return;
    seen[k].c = cls;
    seen[k].s = sel;
    ocls_t *c = cls_get(cls);
    if (!c)
        fprintf(stderr, "qrx-darwin: objc: message %s to %08x, which is no object (isa %08x, lr %08x)\n",
                sel_name(q, sel), self, cls, q->p.cpu.lr);
    else
        fprintf(stderr, "qrx-darwin: objc: unimplemented %c[%s %s] (lr %08x)\n", is_meta(q, cls) ? '+' : '-',
                cname(q, cls), sel_name(q, sel), q->p.cpu.lr);
}

static void class_initialize(qd_t *q, uint32_t cls)
{
    ocls_t *c = cls_get(cls);
    if (!c || c->initialized) return;
    c->initialized = 1;
    qd_w32(q, cls + C_INFO, qd_r32(q, cls + C_INFO) | CLS_INITIALIZED);
    uint32_t sc = super_of(q, cls);
    if (sc) class_initialize(q, sc);
    uint32_t imp = imp_lookup(q, isa_of(q, cls), s_initialize);
    if (imp) {
        uint32_t a[2] = { cls, s_initialize };
        qd_call(q, imp, 2, a);
    }
}

/* ---- forwarding: a class that overrides -forwardInvocation: gets the messages it has no method for ---- */
static uint32_t fwd_stub;
static int fwd_off;            /* struct-returning sends are not forwarded */
static int can_forward(qd_t *q, uint32_t cls, uint32_t sel)
{
    if (!fwd_stub || fwd_off || is_meta(q, cls) || sel == s_forward) return 0;
    uint32_t f = imp_lookup(q, cls, s_forward);
    return f && f != imp_lookup(q, root_class, s_forward);
}
/* the forwarding IMP: self, _cmd and up to six word arguments into an NSInvocation */
static void m_forward(qd_t *q)
{
    uint32_t self = A(0), sel = A(1), args[6];
    for (int i = 0; i < 6; i++) args[i] = A(2 + i);
    uint32_t sig = qd_objc_send(q, self, "methodSignatureForSelector:", 1, &sel);
    if (!sig) {
        unknown(q, isa_of(q, self), sel, self);
        q->p.cpu.gpr[3] = 0;
        return;
    }
    uint32_t ic = name_get("NSInvocation"), inv = ic ? qd_objc_send(q, ic, "invocationWithMethodSignature:", 1, &sig) : 0;
    if (!inv) { q->p.cpu.gpr[3] = 0; return; }
    uint32_t n = qd_objc_send0(q, sig, "numberOfArguments"), buf = qd_malloc(q, 8);
    qd_objc_send(q, inv, "setTarget:", 1, &self);
    qd_objc_send(q, inv, "setSelector:", 1, &sel);
    for (uint32_t i = 2; i < n && i < 8; i++) {
        qd_w32(q, buf, args[i - 2]);
        uint32_t a[2] = { buf, i };
        qd_objc_send(q, inv, "setArgument:atIndex:", 2, a);
    }
    qd_objc_send(q, self, "forwardInvocation:", 1, &inv);
    qd_w32(q, buf, 0);
    qd_objc_send(q, inv, "getReturnValue:", 1, &buf);
    q->p.cpu.gpr[3] = qd_r32(q, buf);
    q->p.cpu.gpr[4] = 0;
    qd_free(q, buf);
}

/* QRX_DARWIN_OBJC=1 traces every message; any other value is a comma-separated list of words, and only messages
   whose class or selector contains one of them are traced */
static int trace_match(const char *cls, const char *sel)
{
    const char *f = getenv("QRX_DARWIN_OBJC");
    if (!f || !strcmp(f, "1")) return 1;
    while (*f) {
        const char *e = strchr(f, ',');
        size_t n = e ? (size_t)(e - f) : strlen(f);
        if (n && n < 64) {
            char w[64];
            memcpy(w, f, n);
            w[n] = 0;
            char *sp = strchr(w, ' ');               /* "Class sel": that class and a selector containing sel */
            if (sp) { *sp = 0; if (cls && sel && !strcmp(cls, w) && strstr(sel, sp + 1)) return 1; }
            else if ((cls && strstr(cls, w)) || (sel && strstr(sel, w))) return 1;
        }
        if (!e) break;
        f = e + 1;
    }
    return 0;
}

/* the implementation of a message, or 0 */
static uint32_t resolve(qd_t *q, uint32_t self, uint32_t cls, uint32_t sel)
{
    if (trace_msgs < 0) trace_msgs = getenv("QRX_DARWIN_OBJC") != NULL;
    ocls_t *c = cls_get(cls);
    if (!c) {
        unknown(q, cls, sel, self);
        return 0;
    }
    if (is_meta(q, cls) && cls == isa_of(q, self) && cls_get(self) && !cls_get(self)->initialized)
        class_initialize(q, self);
    uint32_t imp = imp_lookup(q, cls, sel);
    if (trace_msgs && trace_match(cname(q, cls), sel_name(q, sel)))
        fprintf(stderr, "[%c[%s %s] %08x lr %08x]\n", is_meta(q, cls) ? '+' : '-', cname(q, cls), sel_name(q, sel), self, q->p.cpu.lr);
    if (!imp && can_forward(q, cls, sel)) return fwd_stub;
    if (!imp) unknown(q, cls, sel, self);
    return imp;
}

static void jump(qd_t *q, uint32_t imp)
{
    q->p.cpu.ctr = imp;
    q->p.cpu.gpr[12] = imp;
}
static void jump_nil(qd_t *q, int stret)
{
    if (!stret) {
        q->p.cpu.gpr[3] = 0;
        q->p.cpu.gpr[4] = 0;
    }
    q->p.cpu.fpr[1] = 0;
    q->p.cpu.ctr = nil_word;
}

static void m_msgSend(qd_t *q)
{
    uint32_t self = A(0), sel = A(1), imp;
    if (!self) { jump_nil(q, 0); return; }
    imp = resolve(q, self, isa_of(q, self), sel);
    if (imp) jump(q, imp); else jump_nil(q, 0);
}
static void m_msgSend_stret(qd_t *q)
{
    uint32_t self = A(1), sel = A(2), imp;
    if (!self) { jump_nil(q, 1); return; }
    fwd_off = 1;
    imp = resolve(q, self, isa_of(q, self), sel);
    fwd_off = 0;
    if (imp) jump(q, imp); else jump_nil(q, 1);
}
static void m_msgSendSuper(qd_t *q)
{
    uint32_t sup = A(0), sel = A(1), self = qd_r32(q, sup), start = qd_r32(q, sup + 4);
    q->p.cpu.gpr[3] = self;
    if (!self) { jump_nil(q, 0); return; }
    uint32_t imp = resolve(q, self, start, sel);
    if (imp) jump(q, imp); else jump_nil(q, 0);
}
static void m_msgSendSuper_stret(qd_t *q)
{
    uint32_t sup = A(1), sel = A(2), self = qd_r32(q, sup), start = qd_r32(q, sup + 4);
    q->p.cpu.gpr[4] = self;
    if (!self) { jump_nil(q, 1); return; }
    fwd_off = 1;
    uint32_t imp = resolve(q, self, start, sel);
    fwd_off = 0;
    if (imp) jump(q, imp); else jump_nil(q, 1);
}

/* a stub whose last instruction is bctr: the handler chooses where it continues */
static uint32_t jump_stub(qd_t *q, const char *name, qd_fn fn)
{
    uint32_t a = qd_stub_for(q, name, fn);
    qd_w32(q, a + 8, 0x4E800420u);    /* bctr */
    return a;
}

/* the types and the implementation of a method (for NSMethodSignature, NSInvocation, key-value coding) */
uint32_t qd_objc_method_types(qd_t *q, uint32_t cls, uint32_t sel)
{
    uint32_t m = cls_get(cls) ? method_find(q, cls, sel) : 0;
    return m ? qd_r32(q, m + 4) : 0;
}
uint32_t qd_objc_imp(qd_t *q, uint32_t cls, uint32_t sel) { return cls_get(cls) ? imp_lookup(q, cls, sel) : 0; }

/* a message from native code */
uint32_t qd_objc_send(qd_t *q, uint32_t self, const char *sel, int n, const uint32_t *args)
{
    if (!self) return 0;
    uint32_t s = qd_objc_sel(q, sel), imp = resolve(q, self, isa_of(q, self), s);
    if (!imp) return 0;
    uint32_t a[8] = { self, s };
    for (int i = 0; i < n && i < 6; i++) a[2 + i] = args[i];
    return qd_call(q, imp, n + 2, a);
}
uint32_t qd_objc_send0(qd_t *q, uint32_t self, const char *sel) { return qd_objc_send(q, self, sel, 0, NULL); }
uint32_t qd_objc_send1(qd_t *q, uint32_t self, const char *sel, uint32_t a) { return qd_objc_send(q, self, sel, 1, &a); }
int qd_objc_responds(qd_t *q, uint32_t self, const char *sel)
{
    return self && cls_get(isa_of(q, self)) && imp_lookup(q, isa_of(q, self), qd_objc_sel(q, sel)) != 0;
}

void qd_objc_release(qd_t *q, uint32_t o)
{
    if (!o) return;
    uint32_t imp = cls_get(isa_of(q, o)) ? imp_lookup(q, isa_of(q, o), s_release) : 0;
    if (!imp) return;
    uint32_t a[2] = { o, s_release };
    qd_call(q, imp, 2, a);
}

int qd_objc_is_kind(qd_t *q, uint32_t o, uint32_t cls)
{
    for (uint32_t c = isa_of(q, o), d = 0; c && d < 64; c = super_of(q, c), d++)
        if (c == cls) return 1;
    return 0;
}
const char *qd_objc_class_name(qd_t *q, uint32_t o) { return o ? cname(q, isa_of(q, o)) : "nil"; }
int qd_objc_is_object(qd_t *q, uint32_t o) { return o >= 0x1000 && o < QD_SPACE - 4 && cls_get(isa_of(q, o)) != NULL; }

/* ---- images: classes, categories, references ---- */
static int protocol_conforms(qd_t *q, uint32_t proto, const char *name, int depth);
static uint32_t proto_class;

static uint32_t class_by_ref(qd_t *q, uint32_t nameaddr)
{
    const char *n = qd_str(q, nameaddr);
    return n ? ensure_class(q, n) : 0;
}

/* a class compiled into an image: its superclass and root class are still names */
static void link_class(qd_t *q, uint32_t cls)
{
    uint32_t meta = isa_of(q, cls);
    uint32_t supername = qd_r32(q, cls + C_SUPER);
    uint32_t sc = supername ? class_by_ref(q, supername) : 0;
    qd_w32(q, cls + C_SUPER, sc);
    if (sc) {
        qd_w32(q, meta + C_SUPER, isa_of(q, sc));
        qd_w32(q, meta + C_ISA, isa_of(q, isa_of(q, sc)));
    } else {
        qd_w32(q, meta + C_SUPER, cls);
        qd_w32(q, meta + C_ISA, meta);
    }
}

static void register_class(qd_t *q, uint32_t cls)
{
    uint32_t meta = isa_of(q, cls);
    const char *n = qd_str(q, qd_r32(q, cls + C_NAME));
    uint32_t old = name_get(n);
    if (old && !cls_get(old)->placeholder) {
        if (missing_log) fprintf(stderr, "qrx-darwin: objc: class %s defined twice, keeping the first\n", n);
        return;
    }
    ocls_t *c = cls_add(cls), *m = cls_add(meta);
    for (int k = 0; k < 2; k++) {
        uint32_t s = k ? meta : cls, ml = qd_r32(q, s + C_METHODS), info = qd_r32(q, s + C_INFO);
        ocls_t *o = k ? m : c;
        if (!ml) continue;
        if (info & CLS_NO_METHOD_ARRAY || !(info & CLS_METHOD_ARRAY)) {
            list_fix(q, ml);
            cls_add_list(o, ml, 0);
        } else {
            for (uint32_t i = 0; i < 256; i++) {
                uint32_t l = qd_r32(q, ml + 4 * i);
                if (!l || l == 0xFFFFFFFFu) break;
                list_fix(q, l);
                cls_add_list(o, l, 0);
            }
        }
    }
    name_set(n, cls);
}

static void attach_category(qd_t *q, uint32_t cat)
{
    const char *cn = qd_str(q, qd_r32(q, cat + 4));
    uint32_t cls = cn ? ensure_class(q, cn) : 0;
    if (!cls) return;
    uint32_t im = qd_r32(q, cat + 8), cm = qd_r32(q, cat + 12);
    if (im) { list_fix(q, im); cls_add_list(cls_get(cls), im, 1); }
    if (cm) { list_fix(q, cm); cls_add_list(cls_get(isa_of(q, cls)), cm, 1); }
    /* protocols of the category: chained in front of the class's */
    uint32_t pl = qd_r32(q, cat + 16);
    if (pl) {
        qd_w32(q, pl, qd_r32(q, cls + C_PROTOCOLS));
        qd_w32(q, cls + C_PROTOCOLS, pl);
    }
}

static void call_load(qd_t *q, uint32_t cls, uint32_t imp)
{
    uint32_t a[2] = { cls, s_load };
    qd_call(q, imp, 2, a);
}

/* the __OBJC sections of one image (addresses after the slide) */
void qd_objc_map_image(qd_t *q, const qd_objc_section_t *sec, int nsec)
{
    qd_objc_init(q);
    uint32_t loadc[1024], ncl = 0, loadcat[512][2], ncat = 0;
    uint32_t clslist[8192], nclasses = 0, catlist[2048], ncats = 0;
    for (int s = 0; s < nsec; s++) {
        const char *n = sec[s].name;
        uint32_t a = sec[s].addr, size = sec[s].size;
        if (!strcmp(n, "__module_info")) {
            for (uint32_t m = a; m + 16 <= a + size; m += 16) {
                uint32_t st = qd_r32(q, m + 12);
                if (!st) continue;
                uint32_t nc = qd_r16(q, st + 8), nct = qd_r16(q, st + 10);
                for (uint32_t i = 0; i < nc; i++)
                    if (nclasses < 8192) clslist[nclasses++] = qd_r32(q, st + 12 + 4 * i);
                for (uint32_t i = 0; i < nct; i++)
                    if (ncats < 2048) catlist[ncats++] = qd_r32(q, st + 12 + 4 * (nc + i));
            }
        } else if (!strcmp(n, "__message_refs")) {
            for (uint32_t r = a; r < a + size; r += 4)
                qd_w32(q, r, sel_fix(q, qd_r32(q, r)));
        } else if (!strcmp(n, "__protocol")) {
            for (uint32_t p = a; p + 20 <= a + size; p += 20)
                qd_w32(q, p, proto_class);
        }
    }
    for (int s = 0; s < nsec; s++)      /* protocols: method description lists name selectors too */
        if (!strcmp(sec[s].name, "__protocol"))
            for (uint32_t p = sec[s].addr; p + 20 <= sec[s].addr + sec[s].size; p += 20)
                for (int k = 3; k < 5; k++) {
                    uint32_t dl = qd_r32(q, p + 4 * k);
                    if (dl) for (uint32_t i = 0, cnt = qd_r32(q, dl); i < cnt && i < 4096; i++)
                        qd_w32(q, dl + 4 + 8 * i, sel_fix(q, qd_r32(q, dl + 4 + 8 * i)));
                }
    for (uint32_t i = 0; i < nclasses; i++)
        register_class(q, clslist[i]);
    /* superclasses: in this image (registered above), an earlier image or native */
    for (uint32_t i = 0; i < nclasses; i++)
        if (cls_get(clslist[i]) && !cls_get(super_of(q, clslist[i])))
            link_class(q, clslist[i]);
    for (uint32_t i = 0; i < ncats; i++)
        attach_category(q, catlist[i]);
    for (int s = 0; s < nsec; s++)
        if (!strcmp(sec[s].name, "__cls_refs"))
            for (uint32_t r = sec[s].addr; r < sec[s].addr + sec[s].size; r += 4) {
                uint32_t v = qd_r32(q, r);
                if (v && !cls_get(v)) qd_w32(q, r, class_by_ref(q, v));
            }
    /* +load: classes (superclasses first: they come first in the module lists), then categories */
    for (uint32_t i = 0; i < nclasses; i++) {
        uint32_t c = clslist[i], m = method_own(q, isa_of(q, c), s_load);
        if (m && ncl < 1024) loadc[ncl++] = c;
    }
    for (uint32_t i = 0; i < ncats; i++) {
        uint32_t cm = qd_r32(q, catlist[i] + 12), n = cm ? qd_r32(q, cm + 4) : 0;
        for (uint32_t k = 0; k < n; k++)
            if (qd_r32(q, cm + 8 + 12 * k) == s_load && ncat < 512) {
                loadcat[ncat][0] = class_by_ref(q, qd_r32(q, catlist[i] + 4));
                loadcat[ncat++][1] = qd_r32(q, cm + 8 + 12 * k + 8);
            }
    }
    for (uint32_t i = 0; i < ncl && !q->exited; i++) {
        uint32_t m = method_own(q, isa_of(q, loadc[i]), s_load);
        if (m) call_load(q, loadc[i], qd_r32(q, m + 8));
    }
    for (uint32_t i = 0; i < ncat && !q->exited; i++)
        call_load(q, loadcat[i][0], loadcat[i][1]);
}

/* ---- the runtime's C interface ---- */
static void f_objc_msgSend_fallback(qd_t *q) { m_msgSend(q); }
static void f_objc_getClass(qd_t *q)
{
    const char *n = qd_str(q, A(0));
    uint32_t c = n ? name_get(n) : 0;
    if (!c && n) c = qd_objc_native_class(q, n);
    if (c && cls_get(c)->placeholder) c = 0;
    if (!c && n && missing_log) fprintf(stderr, "qrx-darwin: objc: objc_getClass(%s): no such class\n", n);
    RET(c);
}
static void f_objc_getRequiredClass(qd_t *q)
{
    const char *n = qd_str(q, A(0));
    RET(n ? ensure_class(q, n) : 0);
}
static void f_objc_getMetaClass(qd_t *q)
{
    const char *n = qd_str(q, A(0));
    uint32_t c = n ? ensure_class(q, n) : 0;
    RET(isa_of(q, c));
}
static void f_sel_registerName(qd_t *q) { const char *n = qd_str(q, A(0)); RET(n ? qd_objc_sel(q, n) : 0); }
static void f_sel_getName(qd_t *q) { RET(A(0)); }
static void f_sel_isEqual(qd_t *q) { RET(A(0) == A(1)); }
static void f_object_getClass(qd_t *q) { RET(isa_of(q, A(0))); }
static void f_object_setClass(qd_t *q) { uint32_t o = A(0), old = isa_of(q, o); if (o) qd_w32(q, o, A(1)); RET(old); }
static void f_object_getClassName(qd_t *q) { RET(A(0) ? qd_r32(q, isa_of(q, A(0)) + C_NAME) : 0); }
static void f_class_getName(qd_t *q) { RET(A(0) ? qd_r32(q, A(0) + C_NAME) : 0); }
static void f_class_getSuperclass(qd_t *q) { RET(super_of(q, A(0))); }
static void f_class_isMetaClass(qd_t *q) { RET(A(0) && is_meta(q, A(0))); }
static void f_class_getInstanceSize(qd_t *q) { RET(A(0) ? qd_r32(q, A(0) + C_ISIZE) : 0); }
static void f_class_getInstanceMethod(qd_t *q) { RET(A(0) ? method_find(q, A(0), A(1)) : 0); }
static void f_class_getClassMethod(qd_t *q) { RET(A(0) ? method_find(q, isa_of(q, A(0)), A(1)) : 0); }
static void f_class_respondsToSelector(qd_t *q) { RET(A(0) && imp_lookup(q, A(0), A(1))); }
static void f_class_getMethodImplementation(qd_t *q)
{
    uint32_t imp = A(0) ? imp_lookup(q, A(0), A(1)) : 0;
    RET(imp ? imp : nil_word);
}
static void f_class_lookupMethod(qd_t *q) { f_class_getMethodImplementation(q); }
static void f_method_getName(qd_t *q) { RET(A(0) ? qd_r32(q, A(0)) : 0); }
static void f_method_getTypeEncoding(qd_t *q) { RET(A(0) ? qd_r32(q, A(0) + 4) : 0); }
static void f_method_getImplementation(qd_t *q) { RET(A(0) ? qd_r32(q, A(0) + 8) : 0); }
static void f_method_setImplementation(qd_t *q)
{
    uint32_t m = A(0), old = m ? qd_r32(q, m + 8) : 0;
    if (m) qd_w32(q, m + 8, A(1));
    cache_flush();
    RET(old);
}
static void f_method_exchangeImplementations(qd_t *q)
{
    uint32_t a = A(0), b = A(1);
    if (a && b) {
        uint32_t t = qd_r32(q, a + 8);
        qd_w32(q, a + 8, qd_r32(q, b + 8));
        qd_w32(q, b + 8, t);
    }
    cache_flush();
}
static void f_class_addMethod(qd_t *q)
{
    uint32_t cls = A(0), sel = A(1), imp = A(2), types = A(3);
    if (!cls_get(cls) || method_own(q, cls, sel)) { RET(0); return; }
    uint32_t list = qd_malloc(q, 20);
    qd_w32(q, list, 0);
    qd_w32(q, list + 4, 1);
    qd_w32(q, list + 8, sel);
    qd_w32(q, list + 12, types);
    qd_w32(q, list + 16, imp);
    cls_add_list(cls_get(cls), list, 1);
    RET(1);
}
static void f_class_addMethods(qd_t *q)       /* ObjC 1: class_addMethods(cls, method_list) */
{
    if (A(1) && cls_get(A(0))) { list_fix(q, A(1)); cls_add_list(cls_get(A(0)), A(1), 1); }
}
static void f_class_removeMethods(qd_t *q)
{
    ocls_t *c = cls_get(A(0));
    for (int i = 0; c && i < c->nlists; i++)
        if (c->lists[i] == A(1)) {
            memmove(c->lists + i, c->lists + i + 1, (c->nlists - i - 1) * sizeof *c->lists);
            c->nlists--;
            cache_flush();
            break;
        }
}
/* class_nextMethodList(cls, &iterator) */
static void f_class_nextMethodList(qd_t *q)
{
    ocls_t *c = cls_get(A(0));
    uint32_t it = A(1), i = it ? qd_r32(q, it) : 0;
    if (!c || (int)i >= c->nlists) { RET(0); return; }
    if (it) qd_w32(q, it, i + 1);
    RET(c->lists[i]);
}
static void f_class_copyMethodList(qd_t *q)
{
    ocls_t *c = cls_get(A(0));
    uint32_t n = 0;
    for (int l = 0; c && l < c->nlists; l++) n += qd_r32(q, c->lists[l] + 4);
    uint32_t out = n ? qd_malloc(q, 4 * (n + 1)) : 0, k = 0;
    for (int l = 0; c && l < c->nlists; l++)
        for (uint32_t i = 0; i < qd_r32(q, c->lists[l] + 4); i++)
            qd_w32(q, out + 4 * k++, c->lists[l] + 8 + 12 * i);
    if (out) qd_w32(q, out + 4 * k, 0);
    if (A(1)) qd_w32(q, A(1), n);
    RET(out);
}
/* ivar lists: count, {name, type, offset}... */
static void f_class_copyIvarList(qd_t *q)
{
    uint32_t il = A(0) ? qd_r32(q, A(0) + C_IVARS) : 0, n = il ? qd_r32(q, il) : 0;
    uint32_t out = n ? qd_malloc(q, 4 * (n + 1)) : 0;
    for (uint32_t i = 0; i < n; i++) qd_w32(q, out + 4 * i, il + 4 + 12 * i);
    if (out) qd_w32(q, out + 4 * n, 0);
    if (A(1)) qd_w32(q, A(1), n);
    RET(out);
}
static void f_class_getInstanceVariable(qd_t *q)
{
    const char *n = qd_str(q, A(1));
    for (uint32_t c = A(0), d = 0; c && n && d < 64; c = super_of(q, c), d++) {
        uint32_t il = qd_r32(q, c + C_IVARS), cnt = il ? qd_r32(q, il) : 0;
        for (uint32_t i = 0; i < cnt; i++) {
            const char *in = qd_str(q, qd_r32(q, il + 4 + 12 * i));
            if (in && !strcmp(in, n)) { RET(il + 4 + 12 * i); return; }
        }
    }
    RET(0);
}
static void f_ivar_getName(qd_t *q) { RET(A(0) ? qd_r32(q, A(0)) : 0); }
static void f_ivar_getTypeEncoding(qd_t *q) { RET(A(0) ? qd_r32(q, A(0) + 4) : 0); }
static void f_ivar_getOffset(qd_t *q) { RET(A(0) ? qd_r32(q, A(0) + 8) : 0); }
static void f_object_getInstanceVariable(qd_t *q)
{
    uint32_t o = A(0), out = A(2), args[2] = { isa_of(q, o), A(1) };
    (void)args;
    q->p.cpu.gpr[3] = isa_of(q, o);
    f_class_getInstanceVariable(q);
    uint32_t iv = q->p.cpu.gpr[3];
    if (iv && out) qd_w32(q, out, qd_r32(q, o + qd_r32(q, iv + 8)));
    RET(iv);
}
static void f_objc_allocateClassPair(qd_t *q)
{
    const char *n = qd_str(q, A(1));
    if (!n || name_get(n)) { RET(0); return; }
    uint32_t c = class_new(q, n, A(0), A(0) ? qd_r32(q, A(0) + C_ISIZE) : 4);
    RET(c);
}
static void f_objc_registerClassPair(qd_t *q)
{
    const char *n = qd_str(q, qd_r32(q, A(0) + C_NAME));
    if (n) name_set(n, A(0));
}
static void f_class_addIvar(qd_t *q)
{
    /* class_addIvar(cls, name, size, alignment, types): appended to the instance size */
    uint32_t cls = A(0), size = A(2), al = 1u << A(3), off = (qd_r32(q, cls + C_ISIZE) + al - 1) & ~(al - 1);
    uint32_t il = qd_r32(q, cls + C_IVARS), n = il ? qd_r32(q, il) : 0, nl = qd_malloc(q, 4 + 12 * (n + 1));
    if (il) memcpy(qd_ptr(q, nl), qd_ptr(q, il), 4 + 12 * n);
    qd_w32(q, nl, n + 1);
    qd_w32(q, nl + 4 + 12 * n, A(1) ? qd_strdup(q, qd_str(q, A(1))) : 0);
    qd_w32(q, nl + 8 + 12 * n, A(4) ? qd_strdup(q, qd_str(q, A(4))) : 0);
    qd_w32(q, nl + 12 + 12 * n, off);
    qd_w32(q, cls + C_IVARS, nl);
    qd_w32(q, cls + C_ISIZE, off + size);
    RET(1);
}
static void f_class_getVersion(qd_t *q) { RET(A(0) ? qd_r32(q, A(0) + C_VERSION) : 0); }
static void f_class_setVersion(qd_t *q) { if (A(0)) qd_w32(q, A(0) + C_VERSION, A(1)); }
static void f_class_createInstance(qd_t *q) { RET(A(0) ? qd_objc_alloc(q, A(0), A(1)) : 0); }
static void f_object_dispose(qd_t *q) { RET(0); }
static void f_class_conformsToProtocol(qd_t *q)
{
    uint32_t pn = A(1) ? qd_r32(q, A(1) + 4) : 0;
    const char *n = qd_str(q, pn);
    for (uint32_t c = A(0), d = 0; c && n && d < 64; c = super_of(q, c), d++)
        for (uint32_t pl = qd_r32(q, c + C_PROTOCOLS), k = 0; pl && k < 64; pl = qd_r32(q, pl), k++)
            for (uint32_t i = 0, cnt = qd_r32(q, pl + 4); i < cnt && i < 256; i++)
                if (protocol_conforms(q, qd_r32(q, pl + 8 + 4 * i), n, 0)) { RET(1); return; }
    RET(0);
}
static int protocol_conforms(qd_t *q, uint32_t proto, const char *name, int depth)
{
    if (!proto || depth > 16) return 0;
    const char *pn = qd_str(q, qd_r32(q, proto + 4));
    if (pn && !strcmp(pn, name)) return 1;
    for (uint32_t pl = qd_r32(q, proto + 8), k = 0; pl && k < 64; pl = qd_r32(q, pl), k++)
        for (uint32_t i = 0, cnt = qd_r32(q, pl + 4); i < cnt && i < 256; i++)
            if (protocol_conforms(q, qd_r32(q, pl + 8 + 4 * i), name, depth + 1)) return 1;
    return 0;
}
static void f_objc_getProtocol(qd_t *q) { RET(0); }
static void f_protocol_getName(qd_t *q) { RET(A(0) ? qd_r32(q, A(0) + 4) : 0); }

/* exceptions: objc_exception_try_enter(&localData) is followed by the program's own _setjmp(localData);
 * a throw stores the object in localData's pointers[0] and returns from that _setjmp again with 1 */
#define LD_POINTERS 768
static struct { uint32_t thread, ld; } xstack[1024];
static int nx;
static void f_objc_exception_try_enter(qd_t *q)
{
    if (nx < 1024) { xstack[nx].thread = qd_thread_self(q); xstack[nx++].ld = A(0); }
}
static void f_objc_exception_try_exit(qd_t *q)
{
    uint32_t t = qd_thread_self(q);
    for (int i = nx - 1; i >= 0; i--)
        if (xstack[i].thread == t) {
            memmove(xstack + i, xstack + i + 1, (nx - i - 1) * sizeof *xstack);
            nx--;
            return;
        }
}
static void f_objc_exception_extract(qd_t *q) { RET(A(0) ? qd_r32(q, A(0) + LD_POINTERS) : 0); }
static void f_objc_exception_match(qd_t *q) { RET(A(1) && qd_objc_is_kind(q, A(1), A(0))); }
static uint32_t uncaught_handler;
static void f_objc_setUncaughtExceptionHandler(qd_t *q) { uint32_t o = uncaught_handler; uncaught_handler = A(0); RET(o); }
static void f_NSSetUncaughtExceptionHandler(qd_t *q) { uncaught_handler = A(0); }
static void f_NSGetUncaughtExceptionHandler(qd_t *q) { RET(uncaught_handler); }

void qd_objc_throw(qd_t *q, uint32_t exc)
{
    uint32_t t = qd_thread_self(q);
    for (int i = nx - 1; i >= 0; i--)
        if (xstack[i].thread == t) {
            uint32_t b = xstack[i].ld;
            memmove(xstack + i, xstack + i + 1, (nx - i - 1) * sizeof *xstack);
            nx--;
            qd_w32(q, b + LD_POINTERS, exc);
            qrx_ppc_state_t *c = &q->p.cpu;     /* longjmp(localData, 1): the layout of qd_libsystem's _setjmp */
            c->gpr[1] = qd_r32(q, b); c->gpr[2] = qd_r32(q, b + 4); c->lr = qd_r32(q, b + 8); c->cr = qd_r32(q, b + 12);
            for (int r = 13; r < 32; r++) c->gpr[r] = qd_r32(q, b + 16 + 4 * (r - 13));
            for (int f = 14; f < 32; f++)
                c->fpr[f] = (uint64_t)qd_r32(q, b + 96 + 8 * (f - 14)) << 32 | qd_r32(q, b + 100 + 8 * (f - 14));
            c->gpr[3] = 1;
            c->ctr = c->lr;
            return;
        }
    const char *name = NULL, *reason = NULL;
    if (qd_objc_responds(q, exc, "name")) name = qd_cf_cstr(q, qd_objc_send0(q, exc, "name"));
    if (qd_objc_responds(q, exc, "reason")) reason = qd_cf_cstr(q, qd_objc_send0(q, exc, "reason"));
    fprintf(stderr, "qrx-darwin: objc: uncaught exception %s (%s): %s (lr %08x)\n", qd_objc_class_name(q, exc),
            name ? name : "?", reason ? reason : "?", q->p.cpu.lr);
    if (uncaught_handler) {
        uint32_t a[1] = { exc };
        qd_call(q, uncaught_handler, 1, a);
    }
    qd_exit(q, 134);
}
/* the stub ends in bctr: CTR is where it continues (the _setjmp return point, or the caller) */
static void f_objc_exception_throw(qd_t *q)
{
    q->p.cpu.ctr = q->p.cpu.lr;
    qd_objc_throw(q, A(0));
}

static void f_objc_sync(qd_t *q) { RET(0); }
static void f_zero(qd_t *q) { RET(0); }
static void f_noop(qd_t *q) { (void)q; }
static void f_objc_assign(qd_t *q) { if (A(1)) qd_w32(q, A(1), A(0)); RET(A(0)); }       /* (value, dest) */
static void f_objc_assign_ivar(qd_t *q) { qd_w32(q, A(1) + A(2), A(0)); RET(A(0)); }     /* (value, base, offset) */
static void f_objc_memmove_collectable(qd_t *q) { memmove(qd_ptr(q, A(0)), qd_ptr(q, A(1)), A(2)); RET(A(0)); }
static void f_objc_read_weak(qd_t *q) { RET(A(0) ? qd_r32(q, A(0)) : 0); }
static void f_objc_enumerationMutation(qd_t *q)
{
    fprintf(stderr, "qrx-darwin: objc: collection %08x mutated during enumeration\n", A(0));
}
/* properties: objc_getProperty(self, _cmd, offset, atomic), objc_setProperty(self, _cmd, offset, value,
 * atomic, copy), objc_copyStruct(dest, src, size, atomic, strong) */
static void f_objc_getProperty(qd_t *q) { RET(qd_r32(q, A(0) + A(2))); }
static void f_objc_setProperty(qd_t *q)
{
    uint32_t self = A(0), off = A(2), v = A(3), copy = A(5), old = qd_r32(q, self + off);
    if (v == old) return;
    if (v) v = copy ? qd_objc_send0(q, v, "copy") : qd_objc_retain(q, v);
    qd_w32(q, self + off, v);
    if (old) qd_objc_release(q, old);
}
static void f_objc_copyStruct(qd_t *q) { memmove(qd_ptr(q, A(0)), qd_ptr(q, A(1)), A(2)); }
static void f_NSAllocateCollectable(qd_t *q) { uint32_t a = qd_malloc(q, A(0) ? A(0) : 4); memset(qd_ptr(q, a), 0, A(0)); RET(a); }
static void f_NSReallocateCollectable(qd_t *q) { RET(qd_realloc(q, A(0), A(1))); }
static void f_NSPushAutoreleasePool(qd_t *q)
{
    static uint32_t tok = 0x50000000u;
    pool_push(q, ++tok);
    RET(tok);
}
static void f_NSPopAutoreleasePool(qd_t *q) { pool_pop(q, A(0)); }
static void f_objc_retain(qd_t *q) { RET(qd_objc_retain(q, A(0))); }
static void f_objc_release(qd_t *q) { qd_objc_release(q, A(0)); }
static void f_objc_autorelease(qd_t *q) { RET(qd_objc_autorelease(q, A(0))); }

/* objc_msgSendv(self, sel, argsize, marg_list): arguments as the caller's stack image */
static void f_objc_msgSendv(qd_t *q)
{
    uint32_t self = A(0), sel = A(1), size = A(2), args = A(3);
    if (!self) { RET(0); return; }
    uint32_t imp = resolve(q, self, isa_of(q, self), sel);
    if (!imp) { RET(0); return; }
    uint32_t a[8] = { self, sel };
    /* marg_list: the register words first (r3..r10 image at offset 0..), then the stack words */
    for (uint32_t i = 2; i < 8 && 4 * i < size; i++) a[i] = qd_r32(q, args + 4 * i);
    RET(qd_call(q, imp, size / 4 < 8 ? (int)(size / 4) : 8, a));
}

/* ---- native root classes ---- */
static uint32_t c_NSAutoreleasePool;
#define SELF A(0)
#define CMD A(1)

static void o_alloc(qd_t *q) { RET(qd_objc_alloc(q, SELF, 0)); }
static void o_new(qd_t *q)
{
    uint32_t o = qd_objc_send0(q, SELF, "alloc");
    RET(qd_objc_send0(q, o, "init"));
}
static void o_self(qd_t *q) { RET(SELF); }
static void o_class(qd_t *q) { RET(isa_of(q, SELF)); }
static void o_superclass(qd_t *q) { RET(super_of(q, isa_of(q, SELF))); }
static void oc_superclass(qd_t *q) { RET(super_of(q, SELF)); }
static void o_retain(qd_t *q) { RET(qd_objc_retain(q, SELF)); }
static void o_retainCount(qd_t *q) { RET(qd_objc_retain_count(SELF)); }
static void rc_trace(qd_t *q, uint32_t o, const char *what, uint32_t rc)
{
    static const char *want;
    if (!want) { want = getenv("QRX_DARWIN_TRACE_RC"); if (!want) want = ""; }
    if (*want && !strcmp(cname(q, isa_of(q, o)), want))
        fprintf(stderr, "qrx-darwin: %s %08x %s -> %u (lr %08x)\n", want, o, what, rc, q->p.cpu.lr);
}
static void o_release(qd_t *q)
{
    uint32_t o = SELF;
    rc_trace(q, o, "release", qd_objc_retain_count(o) - 1);
    if (rc_release(o)) {
        uint32_t imp = imp_lookup(q, isa_of(q, o), s_dealloc);
        if (imp) { uint32_t a[2] = { o, s_dealloc }; qd_call(q, imp, 2, a); }
    }
}
static void o_autorelease(qd_t *q) { RET(qd_objc_autorelease(q, SELF)); }
static int nofree = -1;
static void o_dealloc(qd_t *q)
{
    if (nofree < 0) nofree = getenv("QRX_DARWIN_OBJC_FREE") == NULL;   /* freeing on request: a refcount bug costs memory, not a crash */
    if (!nofree && SELF >= QD_MMAP_LO && SELF < QD_MMAP_HI) qd_free(q, SELF);
    else qd_w32(q, SELF, qd_r32(q, SELF));
}
static void o_zone(qd_t *q) { RET(0); }
static void o_hash(qd_t *q) { RET(SELF >> 2); }
static void o_isEqual(qd_t *q) { RET(SELF == A(2)); }
static void o_isKindOfClass(qd_t *q) { RET(qd_objc_is_kind(q, SELF, A(2))); }
static void o_isMemberOfClass(qd_t *q) { RET(isa_of(q, SELF) == A(2)); }
static void o_respondsToSelector(qd_t *q) { RET(A(2) && imp_lookup(q, isa_of(q, SELF), A(2)) != 0); }
static void oc_instancesRespond(qd_t *q) { RET(A(2) && imp_lookup(q, SELF, A(2)) != 0); }
static void oc_isSubclassOfClass(qd_t *q)
{
    for (uint32_t c = SELF, d = 0; c && d < 64; c = super_of(q, c), d++)
        if (c == A(2)) { RET(1); return; }
    RET(0);
}
static void o_conformsToProtocol(qd_t *q)
{
    uint32_t c = is_meta(q, isa_of(q, SELF)) ? SELF : isa_of(q, SELF);
    q->p.cpu.gpr[3] = c;
    q->p.cpu.gpr[4] = A(2);
    f_class_conformsToProtocol(q);
}
static void oc_conformsToProtocol(qd_t *q)
{
    q->p.cpu.gpr[4] = A(2);
    f_class_conformsToProtocol(q);
}
static void o_perform(qd_t *q)
{
    uint32_t self = SELF, sel = A(2), imp = resolve(q, self, isa_of(q, self), sel);
    uint32_t a[4] = { self, sel, A(3), A(4) };
    RET(imp ? qd_call(q, imp, 4, a) : 0);
}
static void o_methodForSelector(qd_t *q)
{
    uint32_t imp = imp_lookup(q, isa_of(q, SELF), A(2));
    RET(imp ? imp : nil_word);
}
static void oc_instanceMethodForSelector(qd_t *q)
{
    uint32_t imp = imp_lookup(q, SELF, A(2));
    RET(imp ? imp : nil_word);
}
static void o_copy(qd_t *q) { uint32_t z = 0; RET(qd_objc_send(q, SELF, "copyWithZone:", 1, &z)); }
static void o_mutableCopy(qd_t *q) { uint32_t z = 0; RET(qd_objc_send(q, SELF, "mutableCopyWithZone:", 1, &z)); }
static void o_description(qd_t *q)
{
    char b[256];
    snprintf(b, sizeof b, "<%s: 0x%x>", qd_objc_class_name(q, SELF), SELF);
    RET(qd_objc_autorelease(q, qd_cf_string(q, b)));
}
static void oc_description(qd_t *q) { RET(qd_objc_autorelease(q, qd_cf_string(q, cname(q, SELF)))); }
static void o_className(qd_t *q) { RET(qd_objc_autorelease(q, qd_cf_string(q, qd_objc_class_name(q, SELF)))); }
static void o_no(qd_t *q) { RET(0); }
static void o_yes(qd_t *q) { RET(1); }
static void o_doesNotRecognize(qd_t *q)
{
    fprintf(stderr, "qrx-darwin: objc: %s does not recognize %s\n", qd_objc_class_name(q, SELF), sel_name(q, A(2)));
}
static void oc_version(qd_t *q) { RET(qd_r32(q, SELF + C_VERSION)); }
static void oc_setVersion(qd_t *q) { qd_w32(q, SELF + C_VERSION, A(2)); }
static void oc_poseAsClass(qd_t *q)
{
    /* the posing class takes the name and the place of the other in the class hierarchy: its methods
     * answer messages sent to the other's instances */
    uint32_t me = SELF, other = A(2);
    if (!cls_get(other)) return;
    ocls_t *o = cls_get(other), *m = cls_get(me), *om = cls_get(isa_of(q, other)), *mm = cls_get(isa_of(q, me));
    for (int i = m->nlists - 1; i >= 0; i--) cls_add_list(o, m->lists[i], 1);
    for (int i = mm->nlists - 1; i >= 0; i--) cls_add_list(om, mm->lists[i], 1);
}
static void oc_load(qd_t *q) { (void)q; }

static void pool_init(qd_t *q) { pool_push(q, SELF); RET(SELF); }
static void pool_drain(qd_t *q) { pool_pop(q, SELF); }
static void poolc_add(qd_t *q) { qd_objc_autorelease(q, A(2)); }
static void pool_add(qd_t *q) { qd_objc_autorelease(q, A(2)); }

static const qd_objc_method_t m_NSObject[] = {
    { "+alloc", o_alloc }, { "+allocWithZone:", o_alloc }, { "+new", o_new }, { "+class", o_self }, { "-class", o_class },
    { "+superclass", oc_superclass }, { "-superclass", o_superclass }, { "+initialize", oc_load }, { "+load", oc_load },
    { "-init", o_self }, { "-self", o_self }, { "-retain", o_retain }, { "-release", o_release },
    { "-autorelease", o_autorelease }, { "-retainCount", o_retainCount }, { "-dealloc", o_dealloc },
    { "-finalize", oc_load }, { "-zone", o_zone }, { "-hash", o_hash }, { "-isEqual:", o_isEqual },
    { "-isKindOfClass:", o_isKindOfClass }, { "-isMemberOfClass:", o_isMemberOfClass },
    { "-respondsToSelector:", o_respondsToSelector }, { "+instancesRespondToSelector:", oc_instancesRespond },
    { "+isSubclassOfClass:", oc_isSubclassOfClass }, { "-conformsToProtocol:", o_conformsToProtocol },
    { "+conformsToProtocol:", oc_conformsToProtocol }, { "-performSelector:", o_perform },
    { "-performSelector:withObject:", o_perform }, { "-performSelector:withObject:withObject:", o_perform },
    { "-methodForSelector:", o_methodForSelector }, { "+instanceMethodForSelector:", oc_instanceMethodForSelector },
    { "-copy", o_copy }, { "-mutableCopy", o_mutableCopy }, { "-description", o_description },
    { "+description", oc_description }, { "-debugDescription", o_description }, { "-className", o_className },
    { "-isProxy", o_no }, { "-doesNotRecognizeSelector:", o_doesNotRecognize }, { "+version", oc_version },
    { "+setVersion:", oc_setVersion }, { "+poseAsClass:", oc_poseAsClass }, { "-isFault", o_no },
    { "+automaticallyNotifiesObserversForKey:", o_yes }, { "-allowsWeakReference", o_yes },
    { NULL }
};
static const qd_objc_method_t m_NSAutoreleasePool[] = {
    { "-init", pool_init }, { "-drain", pool_drain }, { "-release", pool_drain }, { "-retain", o_self },
    { "+addObject:", poolc_add }, { "-addObject:", pool_add }, { NULL }
};
static const qd_objc_method_t m_Protocol[] = { { NULL } };

/* ---- set-up ---- */
uint32_t qd_objc_nil_imp(void) { return nil_word; }
static uint32_t msgsend_stub;

void qd_objc_init(qd_t *q)
{
    if (objc_ready) return;
    objc_ready = 1;
    if (missing_log < 0) missing_log = getenv("QRX_DARWIN_OBJC_QUIET") == NULL;
    nil_word = qd_data_alloc(q, 4, 4);
    qd_w32(q, nil_word, 0x4E800020u);
    s_initialize = qd_objc_sel(q, "initialize");
    s_load = qd_objc_sel(q, "load");
    s_dealloc = qd_objc_sel(q, "dealloc");
    s_release = qd_objc_sel(q, "release");
    s_retain = qd_objc_sel(q, "retain");
    s_autorelease = qd_objc_sel(q, "autorelease");
    s_forward = qd_objc_sel(q, "forwardInvocation:");
    fwd_stub = qd_stub_for(q, "__qrx_objc_forward", m_forward);
    s_resolveI = qd_objc_sel(q, "resolveInstanceMethod:");
    s_resolveC = qd_objc_sel(q, "resolveClassMethod:");
    root_class = qd_objc_define(q, "NSObject", NULL, 4, m_NSObject);
    c_NSAutoreleasePool = qd_objc_define(q, "NSAutoreleasePool", "NSObject", 16, m_NSAutoreleasePool);
    proto_class = qd_objc_define(q, "Protocol", "NSObject", 20, m_Protocol);
    /* -fobjc-direct-dispatch: bla 0xfffeff00 (objc_msgSend), 0xfffefec0 (objc_assign_ivar) */
    msgsend_stub = jump_stub(q, "_objc_msgSend", m_msgSend);
    uint32_t ai = qd_stub_for(q, "_objc_assign_ivar", f_objc_assign_ivar);
    uint32_t tramp[2][2] = { { 0xFFFEFF00u, msgsend_stub }, { 0xFFFEFEC0u, ai } };
    for (int i = 0; i < 2; i++) {
        uint32_t a = tramp[i][0], t = tramp[i][1];
        qd_w32(q, a, 0x3D800000u | t >> 16);             /* lis r12,hi */
        qd_w32(q, a + 4, 0x618C0000u | (t & 0xFFFF));    /* ori r12,r12,lo */
        qd_w32(q, a + 8, 0x7D8903A6u);                   /* mtctr r12 */
        qd_w32(q, a + 12, 0x4E800420u);                  /* bctr */
    }
    qd_objc_foundation_init(q);
}

/* the jump stubs are made by hand: the binder asks for them by name */
uint32_t qd_objc_jump_symbol(qd_t *q, const char *name)
{
    qd_objc_init(q);
    if (!strcmp(name, "_objc_msgSend")) return msgsend_stub;
    if (!strcmp(name, "_objc_msgSend_stret")) return jump_stub(q, "_objc_msgSend_stret", m_msgSend_stret);
    if (!strcmp(name, "_objc_msgSend_fpret")) return jump_stub(q, "_objc_msgSend_fpret", m_msgSend);
    if (!strcmp(name, "_objc_msgSendSuper")) return jump_stub(q, "_objc_msgSendSuper", m_msgSendSuper);
    if (!strcmp(name, "_objc_msgSendSuper_stret")) return jump_stub(q, "_objc_msgSendSuper_stret", m_msgSendSuper_stret);
    if (!strcmp(name, "_objc_exception_throw")) return jump_stub(q, "_objc_exception_throw", f_objc_exception_throw);
    return 0;
}

const qd_export_t qd_objc[] = {
    /* the jump stubs (bound through qd_objc_jump_symbol; the entries make the names known) */
    { "_objc_msgSend", f_objc_msgSend_fallback }, { "_objc_msgSend_stret", f_objc_msgSend_fallback },
    { "_objc_msgSend_fpret", f_objc_msgSend_fallback }, { "_objc_msgSendSuper", f_objc_msgSend_fallback },
    { "_objc_msgSendSuper_stret", f_objc_msgSend_fallback }, { "_objc_exception_throw", f_objc_msgSend_fallback },
    { "_objc_msgSendv", f_objc_msgSendv },
    { "_objc_getClass", f_objc_getClass }, { "_objc_lookUpClass", f_objc_getClass },
    { "_objc_getRequiredClass", f_objc_getRequiredClass }, { "_objc_getMetaClass", f_objc_getMetaClass },
    { "_objc_getOrigClass", f_objc_getClass }, { "_NSClassFromString_objc", f_objc_getClass },
    { "_sel_registerName", f_sel_registerName }, { "_sel_getUid", f_sel_registerName }, { "_sel_getName", f_sel_getName },
    { "_sel_isEqual", f_sel_isEqual }, { "_sel_isMapped", f_sel_isEqual },
    { "_object_getClass", f_object_getClass }, { "_object_setClass", f_object_setClass },
    { "_object_getClassName", f_object_getClassName }, { "_object_getInstanceVariable", f_object_getInstanceVariable },
    { "_class_getName", f_class_getName }, { "_class_getSuperclass", f_class_getSuperclass },
    { "_class_isMetaClass", f_class_isMetaClass }, { "_class_getInstanceSize", f_class_getInstanceSize },
    { "_class_getInstanceMethod", f_class_getInstanceMethod }, { "_class_getClassMethod", f_class_getClassMethod },
    { "_class_respondsToSelector", f_class_respondsToSelector },
    { "_class_getMethodImplementation", f_class_getMethodImplementation },
    { "_class_getMethodImplementation_stret", f_class_getMethodImplementation },
    { "_class_lookupMethod", f_class_lookupMethod }, { "_class_addMethod", f_class_addMethod },
    { "_class_addMethods", f_class_addMethods }, { "_class_removeMethods", f_class_removeMethods },
    { "_class_nextMethodList", f_class_nextMethodList }, { "_class_copyMethodList", f_class_copyMethodList },
    { "_class_copyIvarList", f_class_copyIvarList }, { "_class_getInstanceVariable", f_class_getInstanceVariable },
    { "_class_addIvar", f_class_addIvar }, { "_class_getVersion", f_class_getVersion },
    { "_class_setVersion", f_class_setVersion }, { "_class_createInstance", f_class_createInstance },
    { "_class_conformsToProtocol", f_class_conformsToProtocol },
    { "_object_dispose", f_object_dispose }, { "_objc_getProtocol", f_objc_getProtocol },
    { "_protocol_getName", f_protocol_getName },
    { "_ivar_getName", f_ivar_getName }, { "_ivar_getTypeEncoding", f_ivar_getTypeEncoding }, { "_ivar_getOffset", f_ivar_getOffset },
    { "_method_getName", f_method_getName }, { "_method_getTypeEncoding", f_method_getTypeEncoding },
    { "_method_getImplementation", f_method_getImplementation }, { "_method_setImplementation", f_method_setImplementation },
    { "_method_exchangeImplementations", f_method_exchangeImplementations },
    { "_objc_allocateClassPair", f_objc_allocateClassPair }, { "_objc_registerClassPair", f_objc_registerClassPair },
    { "_objc_exception_try_enter", f_objc_exception_try_enter }, { "_objc_exception_try_exit", f_objc_exception_try_exit },
    { "_objc_exception_extract", f_objc_exception_extract }, { "_objc_exception_match", f_objc_exception_match },
    { "_objc_setUncaughtExceptionHandler", f_objc_setUncaughtExceptionHandler },
    { "_NSSetUncaughtExceptionHandler", f_NSSetUncaughtExceptionHandler },
    { "_NSGetUncaughtExceptionHandler", f_NSGetUncaughtExceptionHandler },
    { "_objc_sync_enter", f_objc_sync }, { "_objc_sync_exit", f_objc_sync },
    { "_objc_collectingEnabled", f_zero }, { "_objc_collecting_enabled", f_zero }, { "_objc_finalizeOnMainThread", f_noop },
    { "_objc_startCollectorThread", f_noop }, { "_objc_clear_stack", f_noop }, { "_objc_collect", f_noop },
    { "_objc_assign_global", f_objc_assign }, { "_objc_assign_strongCast", f_objc_assign },
    { "_objc_assign_weak", f_objc_assign }, { "_objc_assign_ivar", f_objc_assign_ivar },
    { "_objc_read_weak", f_objc_read_weak }, { "_objc_memmove_collectable", f_objc_memmove_collectable },
    { "_objc_enumerationMutation", f_objc_enumerationMutation },
    { "_objc_getProperty", f_objc_getProperty }, { "_objc_setProperty", f_objc_setProperty },
    { "_objc_copyStruct", f_objc_copyStruct },
    { "_NSAllocateCollectable", f_NSAllocateCollectable }, { "_NSReallocateCollectable", f_NSReallocateCollectable },
    { "_NSPushAutoreleasePool", f_NSPushAutoreleasePool }, { "_NSPopAutoreleasePool", f_NSPopAutoreleasePool },
    { "_objc_retain", f_objc_retain }, { "_objc_release", f_objc_release }, { "_objc_autorelease", f_objc_autorelease },
    { NULL }
};
