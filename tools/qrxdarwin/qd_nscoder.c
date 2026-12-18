/* QRXDarwin: NSCoder and NSKeyedUnarchiver natively on the host, for nib files (keyedobjects.nib) and the
 * programs' own archives.
 *
 * A keyed archive is a property list {$archiver, $version, $top, $objects}; objects refer to each other
 * through UIDs (indexes into $objects; the property list parser turns them into {CF$UID: n}). An object
 * entry is a dictionary with $class (-> {$classname, $classes}) and its keys. Foundation's value classes
 * are built here directly; every other class gets +alloc and -initWithCoder: with the unarchiver, which
 * answers the decode...ForKey: messages from the entry being decoded. See docs/QRXDARWIN.md. */
#define _GNU_SOURCE
#include "qd.h"
#include "qd_objc.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))
#define SELF A(0)
#define ARG(i) A(2 + (i))

static uint32_t C(qd_t *q, const char *n) { uint32_t c = qd_objc_class(q, n); return c ? c : qd_objc_native_class(q, n); }
static const char *S(qd_t *q, uint32_t o) { const char *s = qd_ns_cstr(q, o); return s ? s : ""; }

typedef struct {
    uint32_t self, plist, objects, delegate;
    uint32_t *cache;          /* decoded objects by UID (retained), 0 = not yet */
    uint32_t n;
    uint32_t stack[128];      /* the entries being decoded */
    int sp;
    struct { char *name; uint32_t cls; } map[32];
    int nmap;
} ku_t;

#define MAX_KU 64
static ku_t *kus[MAX_KU];
static struct { char *name; uint32_t cls; } gmap[64];
static int ngmap;

static ku_t *ku_of(qd_t *q, uint32_t self)
{
    uint32_t i = qd_r32(q, self + 4);
    return i && i <= MAX_KU && kus[i - 1] && kus[i - 1]->self == self ? kus[i - 1] : NULL;
}

static int uid_of(qd_t *q, uint32_t v)
{
    if (!v || qd_cf_type(q, v) != QD_TID_DICT)
        return -1;
    uint32_t n = qd_cf_dict_get(q, v, "CF$UID");
    return n ? (int)qd_cf_number_value(q, n) : -1;
}

static uint32_t entry_get(qd_t *q, ku_t *k, const char *key)
{
    if (!k || !k->sp)
        return 0;
    uint32_t e = k->stack[k->sp - 1];
    return qd_cf_type(q, e) == QD_TID_DICT ? qd_cf_dict_get(q, e, key) : 0;
}

static uint32_t decode_uid(qd_t *q, ku_t *k, int uid);

static uint32_t decode_value(qd_t *q, ku_t *k, uint32_t v)
{
    int u = uid_of(q, v);
    return u >= 0 ? decode_uid(q, k, u) : v;
}

static uint32_t map_class(qd_t *q, ku_t *k, const char *name)
{
    for (int i = 0; k && i < k->nmap; i++)
        if (!strcmp(k->map[i].name, name)) return k->map[i].cls;
    for (int i = 0; i < ngmap; i++)
        if (!strcmp(gmap[i].name, name)) return gmap[i].cls;
    return 0;
}

static uint32_t send2(qd_t *q, uint32_t o, const char *sel, uint32_t a, uint32_t b)
{
    uint32_t args[2] = { a, b };
    return qd_objc_send(q, o, sel, 2, args);
}

/* Foundation's value classes, straight from the entry (cached before the contents, for cycles) */
static int decode_foundation(qd_t *q, ku_t *k, int uid, const char *cn, uint32_t e, uint32_t *out)
{
    #define IS(s) (!strcmp(cn, s))
    uint32_t r = 0;
    if (IS("NSString") || IS("NSMutableString")) {
        uint32_t s = qd_cf_dict_get(q, e, "NS.string");
        if (!s) {
            uint32_t d = qd_cf_dict_get(q, e, "NS.bytes");
            s = d && qd_cf_type(q, d) == QD_TID_DATA ? qd_cf_string_n(q, (const char *)qd_ptr(q, qd_cf_data_ptr(q, d)), qd_cf_data_len(q, d)) : 0;
        }
        r = qd_objc_send1(q, qd_objc_send0(q, C(q, cn), "alloc"), "initWithString:", s ? decode_value(q, k, s) : qd_cf_string(q, ""));
        k->cache[uid] = r;
    } else if (IS("NSArray") || IS("NSMutableArray")) {
        r = qd_objc_send0(q, qd_objc_send0(q, C(q, "NSMutableArray"), "alloc"), "init");
        k->cache[uid] = r;
        uint32_t a = qd_cf_dict_get(q, e, "NS.objects");
        for (uint32_t i = 0, n = a ? qd_cf_array_count(q, a) : 0; i < n; i++) {
            uint32_t o = decode_value(q, k, qd_cf_array_get(q, a, i));
            if (o) qd_objc_send1(q, r, "addObject:", o);
        }
    } else if (IS("NSSet") || IS("NSMutableSet") || IS("NSCountedSet")) {
        r = qd_objc_send0(q, qd_objc_send0(q, C(q, IS("NSCountedSet") ? "NSCountedSet" : "NSMutableSet"), "alloc"), "init");
        k->cache[uid] = r;
        uint32_t a = qd_cf_dict_get(q, e, "NS.objects");
        for (uint32_t i = 0, n = a ? qd_cf_array_count(q, a) : 0; i < n; i++) {
            uint32_t o = decode_value(q, k, qd_cf_array_get(q, a, i));
            if (o) qd_objc_send1(q, r, "addObject:", o);
        }
    } else if (IS("NSDictionary") || IS("NSMutableDictionary")) {
        r = qd_objc_send0(q, qd_objc_send0(q, C(q, "NSMutableDictionary"), "alloc"), "init");
        k->cache[uid] = r;
        uint32_t ks = qd_cf_dict_get(q, e, "NS.keys"), vs = qd_cf_dict_get(q, e, "NS.objects");
        for (uint32_t i = 0, n = ks && vs ? qd_cf_array_count(q, ks) : 0; i < n && i < qd_cf_array_count(q, vs); i++) {
            uint32_t kk = decode_value(q, k, qd_cf_array_get(q, ks, i)), vv = decode_value(q, k, qd_cf_array_get(q, vs, i));
            if (kk && vv) send2(q, r, "setObject:forKey:", vv, kk);
        }
    } else if (IS("NSData") || IS("NSMutableData")) {
        uint32_t d = decode_value(q, k, qd_cf_dict_get(q, e, "NS.data"));
        r = qd_objc_send1(q, qd_objc_send0(q, C(q, "NSMutableData"), "alloc"), "initWithData:", d);
        k->cache[uid] = r;
    } else if (IS("NSDate")) {
        uint32_t t = qd_cf_dict_get(q, e, "NS.time");
        r = qd_objc_retain(q, qd_ns_date(q, t ? qd_cf_number_value(q, t) : 0));
        k->cache[uid] = r;
    } else if (IS("NSURL")) {
        uint32_t base = decode_value(q, k, qd_cf_dict_get(q, e, "NS.base"));
        uint32_t rel = decode_value(q, k, qd_cf_dict_get(q, e, "NS.relative"));
        r = qd_objc_retain(q, send2(q, C(q, "NSURL"), "URLWithString:relativeToURL:", rel, base));
        k->cache[uid] = r;
    } else if (IS("NSNull")) {
        r = qd_objc_send0(q, C(q, "NSNull"), "null");
        k->cache[uid] = r;
    } else {
        return 0;
    }
    #undef IS
    *out = r;
    return 1;
}

static uint32_t decode_uid(qd_t *q, ku_t *k, int uid)
{
    if (uid <= 0 || (uint32_t)uid >= k->n)
        return 0;
    if (k->cache[uid])
        return k->cache[uid];
    uint32_t e = qd_cf_array_get(q, k->objects, (uint32_t)uid);
    uint32_t cref = qd_cf_type(q, e) == QD_TID_DICT ? qd_cf_dict_get(q, e, "$class") : 0;
    if (!cref) {                       /* a property list value */
        if (qd_cf_type(q, e) == QD_TID_STRING && !strcmp(S(q, e), "$null"))
            return 0;
        k->cache[uid] = qd_objc_retain(q, e);
        return e;
    }
    int cu = uid_of(q, cref);
    uint32_t cd = cu > 0 && (uint32_t)cu < k->n ? qd_cf_array_get(q, k->objects, (uint32_t)cu) : 0;
    const char *cn = cd ? S(q, qd_cf_dict_get(q, cd, "$classname")) : "";
    if (k->sp >= 128)
        return 0;
    k->stack[k->sp++] = e;
    uint32_t r = 0;
    if (decode_foundation(q, k, uid, cn, e, &r)) {
        k->sp--;
        return r;
    }
    /* the class, or the first superclass that is known */
    uint32_t cls = map_class(q, k, cn);
    if (!cls && k->delegate && qd_objc_responds(q, k->delegate, "unarchiver:cannotDecodeObjectOfClassName:originalClasses:"))
        cls = 0;
    if (!cls) cls = C(q, cn);
    if (!cls && cd) {
        uint32_t list = qd_cf_dict_get(q, cd, "$classes");
        for (uint32_t i = 1, n = list ? qd_cf_array_count(q, list) : 0; i < n && !cls; i++) {
            const char *sn = S(q, qd_cf_array_get(q, list, i));
            if (decode_foundation(q, k, uid, sn, e, &r)) {
                k->sp--;
                return r;
            }
            cls = C(q, sn);
        }
    }
    if (!cls) {
        fprintf(stderr, "qrx-darwin: NSKeyedUnarchiver: no class %s\n", cn);
        k->sp--;
        return 0;
    }
    uint32_t o = qd_objc_send0(q, cls, "alloc");
    k->cache[uid] = o;
    uint32_t o2 = qd_objc_send1(q, o, "initWithCoder:", k->self);
    k->cache[uid] = o2;
    if (o2 && qd_objc_responds(q, o2, "awakeAfterUsingCoder:")) {
        uint32_t o3 = qd_objc_send1(q, o2, "awakeAfterUsingCoder:", k->self);
        if (o3 && o3 != o2) k->cache[uid] = o2 = o3;
    }
    if (o2 && k->delegate && qd_objc_responds(q, k->delegate, "unarchiver:didDecodeObject:")) {
        uint32_t o3 = send2(q, k->delegate, "unarchiver:didDecodeObject:", k->self, o2);
        if (o3) k->cache[uid] = o2 = o3;
    }
    k->sp--;
    return o2;
}

static uint32_t ku_new(qd_t *q, uint32_t self, uint32_t data)
{
    uint32_t plist = data ? qd_plist_parse(q, qd_ptr(q, qd_cf_data_ptr(q, data)), qd_cf_data_len(q, data)) : 0;
    if (!plist || qd_cf_type(q, plist) != QD_TID_DICT) return 0;
    uint32_t objs = qd_cf_dict_get(q, plist, "$objects");
    if (!objs || qd_cf_type(q, objs) != QD_TID_ARRAY) return 0;
    int slot = -1;
    for (int i = 0; i < MAX_KU; i++) if (!kus[i]) { slot = i; break; }
    if (slot < 0) return 0;
    ku_t *k = calloc(1, sizeof *k);
    k->self = self;
    k->plist = plist;
    k->objects = objs;
    k->n = qd_cf_array_count(q, objs);
    k->cache = calloc(k->n + 1, sizeof *k->cache);
    k->stack[k->sp++] = qd_cf_dict_get(q, plist, "$top");
    kus[slot] = k;
    qd_w32(q, self + 4, (uint32_t)slot + 1);
    return self;
}

static void ku_free(qd_t *q, uint32_t self)
{
    ku_t *k = ku_of(q, self);
    if (!k) return;
    for (uint32_t i = 0; i < k->n; i++)
        if (k->cache[i]) qd_objc_release(q, k->cache[i]);
    free(k->cache);
    for (int i = 0; i < k->nmap; i++) free(k->map[i].name);
    kus[qd_r32(q, self + 4) - 1] = NULL;
    free(k);
    qd_w32(q, self + 4, 0);
}

/* ---- methods ---- */
static void m_initForReadingWithData(qd_t *q) { RET(ku_new(q, SELF, ARG(0))); }
static void m_dealloc(qd_t *q) { ku_free(q, SELF); }

static void m_decodeObjectForKey(qd_t *q)
{
    ku_t *k = ku_of(q, SELF);
    uint32_t v = k ? entry_get(q, k, S(q, ARG(0))) : 0;
    RET(v ? decode_value(q, k, v) : 0);
}

static double num_for(qd_t *q, uint32_t self, uint32_t key)
{
    ku_t *k = ku_of(q, self);
    uint32_t v = k ? entry_get(q, k, S(q, key)) : 0;
    if (!v) return 0;
    if (qd_cf_type(q, v) == QD_TID_BOOLEAN) return qd_cf_bool_value(q, v);
    if (qd_cf_type(q, v) == QD_TID_NUMBER) return qd_cf_number_value(q, v);
    return 0;
}

static void m_decodeInt(qd_t *q) { RET((int32_t)(int64_t)num_for(q, SELF, ARG(0))); }
static void m_decodeBool(qd_t *q) { RET(num_for(q, SELF, ARG(0)) != 0); }
static void m_decodeDouble(qd_t *q) { qd_fret(q, num_for(q, SELF, ARG(0))); }
static void m_decodeFloat(qd_t *q) { qd_fret(q, (float)num_for(q, SELF, ARG(0))); }

static void m_decodeInt64(qd_t *q)
{
    int64_t v = (int64_t)num_for(q, SELF, ARG(0));
    q->p.cpu.gpr[3] = (uint32_t)((uint64_t)v >> 32);
    q->p.cpu.gpr[4] = (uint32_t)v;
}

static void m_containsValueForKey(qd_t *q)
{
    ku_t *k = ku_of(q, SELF);
    RET(k && entry_get(q, k, S(q, ARG(0))) != 0);
}

/* decodeBytesForKey:returnedLength: -> pointer into the archive's data */
static void m_decodeBytes(qd_t *q)
{
    ku_t *k = ku_of(q, SELF);
    uint32_t v = k ? entry_get(q, k, S(q, ARG(0))) : 0, len = 0, p = 0;
    if (v && qd_cf_type(q, v) == QD_TID_DATA) {
        len = qd_cf_data_len(q, v);
        p = qd_cf_data_ptr(q, v);
    } else if (v && qd_cf_type(q, v) == QD_TID_STRING) {
        p = qd_strdup(q, S(q, v));
        len = (uint32_t)strlen(S(q, v));
    }
    if (ARG(1)) qd_w32(q, ARG(1), len);
    RET(p);
}

static void scan_floats(const char *s, float *v, int n)
{
    int k = 0;
    while (*s && k < n) {
        while (*s && !(isdigit((unsigned char)*s) || *s == '-' || *s == '.')) s++;
        if (!*s) break;
        char *e;
        v[k++] = strtof(s, &e);
        s = e;
    }
    while (k < n) v[k++] = 0;
}

static uint32_t wf(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

/* NSPoint/NSSize/NSRect are stored as strings "{x, y}", "{{x, y}, {w, h}}"; results by hidden pointer */
static void decode_floats(qd_t *q, int n)
{
    uint32_t ret = A(0), self = A(1), key = A(3);
    ku_t *k = ku_of(q, self);
    uint32_t v = k ? entry_get(q, k, S(q, key)) : 0;
    float f[4] = { 0, 0, 0, 0 };
    if (v && qd_cf_type(q, v) == QD_TID_STRING) scan_floats(S(q, v), f, n);
    for (int i = 0; i < n; i++) qd_w32(q, ret + 4 * i, wf(f[i]));
}
static void m_decodePoint(qd_t *q) { decode_floats(q, 2); }
static void m_decodeRect(qd_t *q) { decode_floats(q, 4); }

static void m_setDelegate(qd_t *q) { ku_t *k = ku_of(q, SELF); if (k) k->delegate = ARG(0); }
static void m_delegate(qd_t *q) { ku_t *k = ku_of(q, SELF); RET(k ? k->delegate : 0); }

static void m_setClassForName(qd_t *q)       /* -setClass:forClassName: */
{
    ku_t *k = ku_of(q, SELF);
    if (!k || k->nmap >= 32) return;
    k->map[k->nmap].name = strdup(S(q, ARG(1)));
    k->map[k->nmap++].cls = ARG(0);
}

static void c_setClassForName(qd_t *q)       /* +setClass:forClassName: */
{
    const char *n = S(q, ARG(1));
    for (int i = 0; i < ngmap; i++)
        if (!strcmp(gmap[i].name, n)) { gmap[i].cls = ARG(0); return; }
    if (ngmap < 64) {
        gmap[ngmap].name = strdup(n);
        gmap[ngmap++].cls = ARG(0);
    }
}

static void m_classForName(qd_t *q) { RET(map_class(q, ku_of(q, SELF), S(q, ARG(0)))); }
static void c_classForName(qd_t *q) { RET(map_class(q, NULL, S(q, ARG(0)))); }

static void root_object(qd_t *q, uint32_t data)
{
    uint32_t u = qd_objc_send0(q, C(q, "NSKeyedUnarchiver"), "alloc");
    if (!ku_new(q, u, data)) {
        qd_objc_release(q, u);
        RET(0);
        return;
    }
    ku_t *k = ku_of(q, u);
    uint32_t r = decode_value(q, k, entry_get(q, k, "root"));
    if (r) qd_objc_autorelease(q, qd_objc_retain(q, r));
    qd_objc_release(q, u);
    RET(r);
}

static void c_unarchiveData(qd_t *q) { root_object(q, ARG(0)); }

static void c_unarchiveFile(qd_t *q)
{
    uint32_t d = qd_objc_send1(q, C(q, "NSData"), "dataWithContentsOfFile:", ARG(0));
    root_object(q, d);
}

static void m_yes(qd_t *q) { RET(1); }
static void m_zero(qd_t *q) { RET(0); }
static void m_noop(qd_t *q) { (void)q; }
static void m_version(qd_t *q) { RET(1000); }

/* the top of the current entry: for -initWithCoder: of classes that walk the archive themselves */
uint32_t qd_coder_current(qd_t *q, uint32_t coder)
{
    ku_t *k = ku_of(q, coder);
    return k && k->sp ? k->stack[k->sp - 1] : 0;
}

/* decode an object from an entry value (a UID) with the coder of the running unarchive */
uint32_t qd_coder_decode(qd_t *q, uint32_t coder, uint32_t v)
{
    ku_t *k = ku_of(q, coder);
    return k ? decode_value(q, k, v) : 0;
}

static const qd_objc_method_t m_NSCoder[] = {
    { "-allowsKeyedCoding", m_zero }, { "-systemVersion", m_version },
    { "-versionForClassName:", m_zero }, { "-decodeObject", m_zero },
    { NULL }
};

static const qd_objc_method_t m_NSKeyedUnarchiver[] = {
    { "+unarchiveObjectWithData:", c_unarchiveData }, { "+unarchiveObjectWithFile:", c_unarchiveFile },
    { "+setClass:forClassName:", c_setClassForName }, { "+classForClassName:", c_classForName },
    { "-initForReadingWithData:", m_initForReadingWithData }, { "-dealloc", m_dealloc },
    { "-allowsKeyedCoding", m_yes }, { "-finishDecoding", m_noop },
    { "-decodeObjectForKey:", m_decodeObjectForKey },
    { "-decodeIntForKey:", m_decodeInt }, { "-decodeIntegerForKey:", m_decodeInt },
    { "-decodeInt32ForKey:", m_decodeInt }, { "-decodeInt64ForKey:", m_decodeInt64 },
    { "-decodeBoolForKey:", m_decodeBool }, { "-decodeDoubleForKey:", m_decodeDouble },
    { "-decodeFloatForKey:", m_decodeFloat }, { "-containsValueForKey:", m_containsValueForKey },
    { "-decodeBytesForKey:returnedLength:", m_decodeBytes },
    { "-decodePointForKey:", m_decodePoint }, { "-decodeSizeForKey:", m_decodePoint },
    { "-decodeRectForKey:", m_decodeRect },
    { "-setDelegate:", m_setDelegate }, { "-delegate", m_delegate },
    { "-setClass:forClassName:", m_setClassForName }, { "-classForClassName:", m_classForName },
    { NULL }
};

/* archiving is not supported yet: the archivers answer nil */
static const qd_objc_method_t m_NSKeyedArchiver[] = {
    { "+archivedDataWithRootObject:", m_zero }, { "+archiveRootObject:toFile:", m_zero },
    { "-allowsKeyedCoding", m_yes },
    { NULL }
};

const qd_objc_ncls_t qd_coder_classes[] = {
    { "NSCoder", "NSObject", 4, m_NSCoder },
    { "NSKeyedUnarchiver", "NSCoder", 8, m_NSKeyedUnarchiver },
    { "NSKeyedArchiver", "NSCoder", 8, m_NSKeyedArchiver },
    { "NSArchiver", "NSCoder", 8, m_NSKeyedArchiver },
    { "NSUnarchiver", "NSCoder", 8, m_NSCoder },
    { NULL }
};

/* make the object a key of the current entry refers to a given object (the nib's File's Owner) */
void qd_coder_seed(qd_t *q, uint32_t coder, const char *key, uint32_t obj)
{
    ku_t *k = ku_of(q, coder);
    int u = k ? uid_of(q, entry_get(q, k, key)) : -1;
    if (u > 0 && (uint32_t)u < k->n && !k->cache[u])
        k->cache[u] = obj ? qd_objc_retain(q, obj) : 0;
}
