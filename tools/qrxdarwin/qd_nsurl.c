/* QRXDarwin: the URL loading system of Foundation (NSURLRequest, NSURLResponse, NSURLConnection,
 * NSURLCache, NSURLProtocol, credentials and cookies), NSAppleEventManager and NSTimeZone.
 *
 * NSURLConnection loads http and https through the host's libcurl (with QD_HAVE_CURL), file: and data:
 * URLs directly. The delegate hears from it on the run loop (qd_nsurl_pump from qd_ns_run_once), in the
 * order Apple documents: connection:willSendRequest:redirectResponse:, connection:didReceiveResponse:,
 * connection:didReceiveData: (or ...lengthReceived:), connectionDidFinishLoading: or
 * connection:didFailWithError:. Cookies live in curl's cookie engine (a file in ~/Library/Cookies).
 *
 * The objects' state is kept on the host in a table by object address, like the AppKit classes.
 * Written from Apple's public Foundation documentation. See docs/QRXDARWIN.md. */
#define _GNU_SOURCE
#include "qd.h"
#include "qd_objc.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#ifdef QD_HAVE_CURL
#include <curl/curl.h>
#endif

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))
#define SELF A(0)
#define ARG(i) A(2 + (i))

static uint32_t C(qd_t *q, const char *n) { uint32_t c = qd_objc_class(q, n); return c ? c : qd_objc_native_class(q, n); }
static const char *S(qd_t *q, uint32_t o) { const char *s = o ? qd_ns_cstr(q, o) : NULL; return s ? s : ""; }
static uint32_t str(qd_t *q, const char *s) { return qd_ns_string(q, s); }
static uint32_t retain(qd_t *q, uint32_t o) { return o ? qd_objc_retain(q, o) : 0; }
static void release(qd_t *q, uint32_t o) { if (o) qd_objc_release(q, o); }
static uint32_t ar(qd_t *q, uint32_t o) { return o ? qd_objc_autorelease(q, o) : 0; }
static uint32_t send0(qd_t *q, uint32_t o, const char *s) { return o ? qd_objc_send0(q, o, s) : 0; }
static uint32_t send1(qd_t *q, uint32_t o, const char *s, uint32_t a) { return o ? qd_objc_send1(q, o, s, a) : 0; }
static uint32_t send2(qd_t *q, uint32_t o, const char *s, uint32_t a, uint32_t b)
{
    uint32_t v[2] = { a, b };
    return o ? qd_objc_send(q, o, s, 2, v) : 0;
}
static uint32_t send3(qd_t *q, uint32_t o, const char *s, uint32_t a, uint32_t b, uint32_t c)
{
    uint32_t v[3] = { a, b, c };
    return o ? qd_objc_send(q, o, s, 3, v) : 0;
}
static int responds(qd_t *q, uint32_t o, const char *s) { return o && qd_objc_responds(q, o, s); }
static uint32_t obj_new(qd_t *q, const char *cls) { return qd_objc_alloc(q, C(q, cls), 0); }
static void self_ret(qd_t *q) { RET(SELF); }
static void nil_ret(qd_t *q) { RET(0); }
static void yes_ret(qd_t *q) { RET(1); }
static void noop(qd_t *q) { (void)q; }
static void ret64(qd_t *q, int64_t v) { q->p.cpu.gpr[3] = (uint32_t)((uint64_t)v >> 32); q->p.cpu.gpr[4] = (uint32_t)v; }
static uint32_t mdict(qd_t *q) { return qd_cf_dict(q); }   /* a CF dictionary: +alloc of the class makes the same */
static uint32_t url_obj(qd_t *q, const char *s) { return qd_url_from_text(q, s); }
static const char *url_s(qd_t *q, uint32_t u, char *b, size_t n)
{
    if (!u) { b[0] = 0; return b; }
    const char *t = qd_url_text(q, u, b, n);
    return t ? t : (b[0] = 0, b);
}

/* ---- host records by object address ---- */
typedef struct rec {
    uint32_t self;
    struct rec *hnext;
    /* request */
    uint32_t url, main_url, method, headers, body, props;
    int policy, cookies, mutable_;
    double timeout;
    /* response */
    uint32_t mime, enc, filename;
    int64_t expected;
    int status;
    /* cache, cached response, time zone */
    uint32_t data, info, name;
    int32_t tz_offset;
    int storage;
} rec_t;
#define BUCKETS 4096
static rec_t *tab[BUCKETS];
static rec_t *recx(uint32_t o)
{
    for (rec_t *r = tab[(o >> 3) & (BUCKETS - 1)]; r; r = r->hnext)
        if (r->self == o) return r;
    return NULL;
}
/* noipa: rec() can return fresh calloc memory, and GCC would otherwise treat it like malloc and drop the stores
   made through its result (the same trap as ak() in qd_appkit.c) */
__attribute__((noipa)) static rec_t *rec(uint32_t o)
{
    rec_t *r = recx(o);
    if (r || !o) return r ? r : (rec_t *)calloc(1, sizeof(rec_t));
    r = calloc(1, sizeof *r);
    r->self = o;
    r->hnext = tab[(o >> 3) & (BUCKETS - 1)];
    tab[(o >> 3) & (BUCKETS - 1)] = r;
    r->cookies = 1;
    r->timeout = 60;
    r->expected = -1;
    return r;
}
static void rec_drop(qd_t *q, uint32_t o)
{
    rec_t **pp = &tab[(o >> 3) & (BUCKETS - 1)];
    for (; *pp; pp = &(*pp)->hnext)
        if ((*pp)->self == o) {
            rec_t *r = *pp;
            *pp = r->hnext;
            uint32_t objs[] = { r->url, r->main_url, r->method, r->headers, r->body, r->props, r->mime, r->enc, r->filename, r->data, r->info, r->name };
            for (unsigned i = 0; i < sizeof objs / sizeof objs[0]; i++) release(q, objs[i]);
            free(r);
            return;
        }
}
static void set_obj(qd_t *q, uint32_t *slot, uint32_t v)
{
    uint32_t o = *slot;
    *slot = retain(q, v);
    release(q, o);
}
static void set_copy(qd_t *q, uint32_t *slot, uint32_t v)
{
    uint32_t o = *slot;
    *slot = v ? send0(q, v, "copy") : 0;
    release(q, o);
}

/* ---- NSURLRequest / NSMutableURLRequest ---- */
static double default_timeout = 60;
static uint32_t req_make(qd_t *q, uint32_t o, uint32_t url, int policy, double timeout)
{
    rec_t *r = rec(o);
    set_obj(q, &r->url, url);
    r->policy = policy;
    r->timeout = timeout > 0 ? timeout : default_timeout;
    r->headers = retain(q, mdict(q));
    r->method = retain(q, str(q, "GET"));
    return o;
}
static int is_mutable_req(qd_t *q, uint32_t o) { return qd_objc_is_kind(q, o, C(q, "NSMutableURLRequest")); }
static void reqc_requestWithURL(qd_t *q)
{
    uint32_t o = qd_objc_alloc(q, SELF, 0);
    RET(ar(q, req_make(q, o, ARG(0), 0, default_timeout)));
}
static void reqc_requestWithURLPolicy(qd_t *q)
{
    uint32_t o = qd_objc_alloc(q, SELF, 0);
    RET(ar(q, req_make(q, o, ARG(0), (int)ARG(1), qd_farg(q, 0))));
}
static void req_initWithURL(qd_t *q) { RET(req_make(q, SELF, ARG(0), 0, default_timeout)); }
static void req_initWithURLPolicy(qd_t *q) { RET(req_make(q, SELF, ARG(0), (int)ARG(1), qd_farg(q, 0))); }
static void req_init(qd_t *q) { RET(req_make(q, SELF, 0, 0, default_timeout)); }
static void reqc_setDefaultTimeout(qd_t *q) { default_timeout = qd_farg(q, 0); }
static void reqc_defaultTimeout(qd_t *q) { qd_fret(q, default_timeout); }
static void req_URL(qd_t *q) { if (getenv("QRX_DARWIN_DEBUG_REQ")) fprintf(stderr, "qrx-darwin: req %08x URL -> %08x\n", SELF, rec(SELF)->url); RET(rec(SELF)->url); }
static void req_cachePolicy(qd_t *q) { RET(rec(SELF)->policy); }
static void req_timeout(qd_t *q) { qd_fret(q, rec(SELF)->timeout); }
static void req_mainDocumentURL(qd_t *q) { RET(rec(SELF)->main_url); }
static void req_method(qd_t *q) { RET(rec(SELF)->method); }
static void req_headers(qd_t *q) { RET(rec(SELF)->headers); }
static uint32_t header_get(qd_t *q, uint32_t d, const char *name)
{
    uint32_t keys = send0(q, d, "allKeys");
    for (uint32_t i = 0, n = send0(q, keys, "count"); i < n; i++) {
        uint32_t k = send1(q, keys, "objectAtIndex:", i);
        if (!strcasecmp(S(q, k), name)) return send1(q, d, "objectForKey:", k);
    }
    return 0;
}
static void header_set(qd_t *q, uint32_t d, uint32_t key, uint32_t v)
{
    uint32_t keys = send0(q, d, "allKeys");
    for (uint32_t i = 0, n = send0(q, keys, "count"); i < n; i++) {
        uint32_t k = send1(q, keys, "objectAtIndex:", i);
        if (!strcasecmp(S(q, k), S(q, key))) { send1(q, d, "removeObjectForKey:", k); break; }
    }
    if (v) send2(q, d, "setObject:forKey:", v, key);
}
static void req_valueForHeader(qd_t *q) { RET(header_get(q, rec(SELF)->headers, S(q, ARG(0)))); }
static void req_body(qd_t *q) { RET(rec(SELF)->body); }
static void req_handlesCookies(qd_t *q) { RET(rec(SELF)->cookies); }
static uint32_t req_copy_as(qd_t *q, uint32_t self, const char *cls)
{
    rec_t *r = rec(self);
    uint32_t o = req_make(q, obj_new(q, cls), r->url, r->policy, r->timeout);
    rec_t *n = rec(o);
    set_obj(q, &n->main_url, r->main_url);
    set_copy(q, &n->method, r->method);
    release(q, n->headers);
    n->headers = send0(q, r->headers, "mutableCopy");
    set_obj(q, &n->body, r->body);
    if (r->props) n->props = send0(q, r->props, "mutableCopy");
    n->cookies = r->cookies;
    return o;
}
static void req_copy(qd_t *q) { RET(is_mutable_req(q, SELF) ? req_copy_as(q, SELF, "NSURLRequest") : retain(q, SELF)); }
static void req_mutableCopy(qd_t *q) { RET(req_copy_as(q, SELF, "NSMutableURLRequest")); }
static void req_isEqual(qd_t *q)
{
    uint32_t o = ARG(0);
    if (o == SELF) { RET(1); return; }
    if (!o || !qd_objc_is_kind(q, o, C(q, "NSURLRequest"))) { RET(0); return; }
    char a[4096], b[4096];
    RET(!strcmp(url_s(q, rec(SELF)->url, a, sizeof a), url_s(q, rec(o)->url, b, sizeof b)) &&
        !strcmp(S(q, rec(SELF)->method), S(q, rec(o)->method)));
}
static void req_hash(qd_t *q) { RET(send0(q, rec(SELF)->url, "hash")); }
static void req_description(qd_t *q)
{
    char b[4096], d[4200];
    snprintf(d, sizeof d, "<NSURLRequest %s>", url_s(q, rec(SELF)->url, b, sizeof b));
    RET(str(q, d));
}
static void req_dealloc(qd_t *q) { rec_drop(q, SELF); }
static void req_propertyForKey(qd_t *q) { rec_t *r = rec(SELF); RET(r->props ? send1(q, r->props, "objectForKey:", ARG(0)) : 0); }
static void req_setPropertyForKey(qd_t *q)
{
    rec_t *r = rec(SELF);
    if (!r->props) r->props = retain(q, mdict(q));
    if (ARG(0)) send2(q, r->props, "setObject:forKey:", ARG(0), ARG(1));
}
/* mutable */
static void mreq_setURL(qd_t *q) { if (getenv("QRX_DARWIN_DEBUG_REQ")) fprintf(stderr, "qrx-darwin: req %08x setURL %08x(%s)\n", SELF, ARG(0), qd_objc_class_name(q, ARG(0))); set_obj(q, &rec(SELF)->url, ARG(0)); }
static void mreq_setPolicy(qd_t *q) { rec(SELF)->policy = (int)ARG(0); }
static void mreq_setTimeout(qd_t *q) { rec(SELF)->timeout = qd_farg(q, 0); }
static void mreq_setMainDocumentURL(qd_t *q) { set_obj(q, &rec(SELF)->main_url, ARG(0)); }
static void mreq_setMethod(qd_t *q) { set_copy(q, &rec(SELF)->method, ARG(0) ? ARG(0) : str(q, "GET")); }
static void mreq_setHeaders(qd_t *q)
{
    rec_t *r = rec(SELF);
    release(q, r->headers);
    r->headers = ARG(0) ? send0(q, ARG(0), "mutableCopy") : retain(q, mdict(q));
}
static void mreq_setValueForHeader(qd_t *q) { header_set(q, rec(SELF)->headers, ARG(1), ARG(0)); }
static void mreq_addValueForHeader(qd_t *q)
{
    rec_t *r = rec(SELF);
    uint32_t old = header_get(q, r->headers, S(q, ARG(1)));
    if (!old) { header_set(q, r->headers, ARG(1), ARG(0)); return; }
    char *b = malloc(strlen(S(q, old)) + strlen(S(q, ARG(0))) + 3);
    sprintf(b, "%s,%s", S(q, old), S(q, ARG(0)));
    header_set(q, r->headers, ARG(1), str(q, b));
    free(b);
}
static void mreq_setBody(qd_t *q) { set_copy(q, &rec(SELF)->body, ARG(0)); }
static void mreq_setCookies(qd_t *q) { rec(SELF)->cookies = ARG(0) & 0xFF; }

static const qd_objc_method_t m_NSURLRequest[] = {
    { "+requestWithURL:", reqc_requestWithURL }, { "+requestWithURL:cachePolicy:timeoutInterval:", reqc_requestWithURLPolicy },
    { "+setDefaultTimeoutInterval:", reqc_setDefaultTimeout }, { "+defaultTimeoutInterval", reqc_defaultTimeout },
    { "+allowsAnyHTTPSCertificateForHost:", yes_ret }, { "+setAllowsAnyHTTPSCertificate:forHost:", noop },
    { "-init", req_init }, { "-initWithURL:", req_initWithURL }, { "-initWithURL:cachePolicy:timeoutInterval:", req_initWithURLPolicy },
    { "-URL", req_URL }, { "-cachePolicy", req_cachePolicy }, { "-timeoutInterval", req_timeout },
    { "-mainDocumentURL", req_mainDocumentURL }, { "-HTTPMethod", req_method }, { "-allHTTPHeaderFields", req_headers },
    { "-valueForHTTPHeaderField:", req_valueForHeader }, { "-HTTPBody", req_body }, { "-HTTPBodyStream", nil_ret },
    { "-HTTPShouldHandleCookies", req_handlesCookies }, { "-copy", req_copy }, { "-copyWithZone:", req_copy },
    { "-mutableCopy", req_mutableCopy }, { "-mutableCopyWithZone:", req_mutableCopy }, { "-isEqual:", req_isEqual },
    { "-hash", req_hash }, { "-description", req_description }, { "-dealloc", req_dealloc },
    { "-_propertyForKey:", req_propertyForKey }, { "-_setProperty:forKey:", req_setPropertyForKey },
    { "-contentDispositionEncodingFallbackArray", nil_ret }, { "-networkServiceType", nil_ret },
    { "-HTTPShouldUsePipelining", nil_ret },
    { NULL }
};
static const qd_objc_method_t m_NSMutableURLRequest[] = {
    { "-setURL:", mreq_setURL }, { "-setCachePolicy:", mreq_setPolicy }, { "-setTimeoutInterval:", mreq_setTimeout },
    { "-setMainDocumentURL:", mreq_setMainDocumentURL }, { "-setHTTPMethod:", mreq_setMethod },
    { "-setAllHTTPHeaderFields:", mreq_setHeaders }, { "-setValue:forHTTPHeaderField:", mreq_setValueForHeader },
    { "-addValue:forHTTPHeaderField:", mreq_addValueForHeader }, { "-setHTTPBody:", mreq_setBody },
    { "-setHTTPBodyStream:", noop }, { "-setHTTPShouldHandleCookies:", mreq_setCookies },
    { "-setContentDispositionEncodingFallbackArray:", noop }, { "-setHTTPShouldUsePipelining:", noop },
    { "-setNetworkServiceType:", noop },
    { NULL }
};

/* ---- NSURLResponse / NSHTTPURLResponse ---- */
static uint32_t resp_make(qd_t *q, uint32_t o, uint32_t url, const char *mime, int64_t expected, const char *enc)
{
    rec_t *r = rec(o);
    set_obj(q, &r->url, url);
    r->mime = mime ? retain(q, str(q, mime)) : 0;
    r->enc = enc && *enc ? retain(q, str(q, enc)) : 0;
    r->expected = expected;
    return o;
}
static void resp_init(qd_t *q)    /* -initWithURL:MIMEType:expectedContentLength:textEncodingName: (length: 32 bits) */
{
    rec_t *r = rec(SELF);
    set_obj(q, &r->url, ARG(0));
    set_copy(q, &r->mime, ARG(1));
    r->expected = (int32_t)ARG(2);
    set_copy(q, &r->enc, ARG(3));
    RET(SELF);
}
static void resp_URL(qd_t *q) { RET(rec(SELF)->url); }
static void resp_MIMEType(qd_t *q) { RET(rec(SELF)->mime); }
static void resp_expected(qd_t *q) { ret64(q, rec(SELF)->expected); }
static void resp_encoding(qd_t *q) { RET(rec(SELF)->enc); }
static void resp_statusCode(qd_t *q) { RET(rec(SELF)->status); }
static void resp_headers(qd_t *q) { rec_t *r = rec(SELF); RET(r->headers ? r->headers : ar(q, mdict(q))); }
static void resp_filename(qd_t *q)
{
    rec_t *r = rec(SELF);
    if (r->filename) { RET(r->filename); return; }
    char b[4096];
    const char *u = url_s(q, r->url, b, sizeof b), *e = strchr(u, '?');
    size_t n = e ? (size_t)(e - u) : strlen(u);
    while (n && u[n - 1] == '/') n--;
    size_t s = n;
    while (s && u[s - 1] != '/') s--;
    char name[1024];
    snprintf(name, sizeof name, "%.*s", (int)(n - s), u + s);
    if (!name[0] || strstr(name, ":")) snprintf(name, sizeof name, "%s", "index.html");
    RET(str(q, name));
}
static void resp_copy(qd_t *q) { RET(retain(q, SELF)); }
static void resp_dealloc(qd_t *q) { rec_drop(q, SELF); }
static void respc_statusString(qd_t *q)
{
    int c = (int)ARG(0);
    RET(str(q, c < 200 ? "informational" : c < 300 ? "no error" : c < 400 ? "redirected" : c < 500 ? "client error" : "server error"));
}
static void resp_initHTTP(qd_t *q)  /* -initWithURL:statusCode:HTTPVersion:headerFields: (10.7, but harmless) */
{
    rec_t *r = rec(SELF);
    set_obj(q, &r->url, ARG(0));
    r->status = (int)ARG(1);
    r->headers = ARG(3) ? send0(q, ARG(3), "copy") : 0;
    RET(SELF);
}
static const qd_objc_method_t m_NSURLResponse[] = {
    { "-initWithURL:MIMEType:expectedContentLength:textEncodingName:", resp_init }, { "-URL", resp_URL },
    { "-MIMEType", resp_MIMEType }, { "-expectedContentLength", resp_expected }, { "-textEncodingName", resp_encoding },
    { "-suggestedFilename", resp_filename }, { "-copy", resp_copy }, { "-copyWithZone:", resp_copy },
    { "-dealloc", resp_dealloc }, { "-_calculatedExpiration", nil_ret }, { "-_freshnessLifetime", nil_ret },
    { NULL }
};
static const qd_objc_method_t m_NSHTTPURLResponse[] = {
    { "-statusCode", resp_statusCode }, { "-allHeaderFields", resp_headers },
    { "+localizedStringForStatusCode:", respc_statusString },
    { "-initWithURL:statusCode:HTTPVersion:headerFields:", resp_initHTTP },
    { NULL }
};

/* ---- NSURLCache and NSCachedURLResponse: nothing is cached (the HTTP layer below has no cache either) ---- */
static uint32_t shared_cache;
static void cachec_shared(qd_t *q)
{
    if (!shared_cache) shared_cache = obj_new(q, "NSURLCache");
    RET(shared_cache);
}
static void cachec_setShared(qd_t *q) { if (ARG(0)) { retain(q, ARG(0)); shared_cache = ARG(0); } }
static void cache_init(qd_t *q) { RET(SELF); }
static const qd_objc_method_t m_NSURLCache[] = {
    { "+sharedURLCache", cachec_shared }, { "+setSharedURLCache:", cachec_setShared },
    { "-initWithMemoryCapacity:diskCapacity:diskPath:", cache_init }, { "-memoryCapacity", nil_ret },
    { "-diskCapacity", nil_ret }, { "-setMemoryCapacity:", noop }, { "-setDiskCapacity:", noop },
    { "-currentMemoryUsage", nil_ret }, { "-currentDiskUsage", nil_ret }, { "-cachedResponseForRequest:", nil_ret },
    { "-storeCachedResponse:forRequest:", noop }, { "-removeCachedResponseForRequest:", noop },
    { "-removeAllCachedResponses", noop }, { "-_CFURLCache", nil_ret },
    { NULL }
};
static void cr_init(qd_t *q)        /* -initWithResponse:data:(userInfo:storagePolicy:) */
{
    rec_t *r = rec(SELF);
    set_obj(q, &r->url, ARG(0));
    set_copy(q, &r->data, ARG(1));
    if (!strcmp(qd_str(q, A(1)), "initWithResponse:data:userInfo:storagePolicy:")) { set_obj(q, &r->info, ARG(2)); r->storage = (int)ARG(3); }
    RET(SELF);
}
static void cr_response(qd_t *q) { RET(rec(SELF)->url); }
static void cr_data(qd_t *q) { RET(rec(SELF)->data); }
static void cr_userInfo(qd_t *q) { RET(rec(SELF)->info); }
static void cr_storage(qd_t *q) { RET(rec(SELF)->storage); }
static void cr_dealloc(qd_t *q) { rec_drop(q, SELF); }
static const qd_objc_method_t m_NSCachedURLResponse[] = {
    { "-initWithResponse:data:", cr_init }, { "-initWithResponse:data:userInfo:storagePolicy:", cr_init },
    { "-response", cr_response }, { "-data", cr_data }, { "-userInfo", cr_userInfo }, { "-storagePolicy", cr_storage },
    { "-dealloc", cr_dealloc },
    { NULL }
};

/* ---- NSURLProtocol: classes are registered; the connection below does http, https, file and data ---- */
static uint32_t protocols;
static void protoc_register(qd_t *q)
{
    if (!protocols) protocols = retain(q, send0(q, send0(q, C(q, "NSMutableArray"), "alloc"), "init"));
    send2(q, protocols, "insertObject:atIndex:", SELF == C(q, "NSURLProtocol") ? ARG(0) : ARG(0), 0);
    RET(1);
}
static void protoc_unregister(qd_t *q) { if (protocols) send1(q, protocols, "removeObject:", ARG(0)); }
static void protoc_classFor(qd_t *q)  /* +_protocolClassForRequest: a registered class that takes it, else nil */
{
    for (uint32_t i = 0, n = protocols ? send0(q, protocols, "count") : 0; i < n; i++) {
        uint32_t c = send1(q, protocols, "objectAtIndex:", i);
        if (responds(q, c, "canInitWithRequest:") && (send1(q, c, "canInitWithRequest:", ARG(0)) & 0xFF)) { RET(c); return; }
    }
    RET(0);
}
static void protoc_propertyForKey(qd_t *q) { RET(send1(q, ARG(1), "_propertyForKey:", ARG(0))); }
static void protoc_setProperty(qd_t *q) { send2(q, ARG(2), "_setProperty:forKey:", ARG(0), ARG(1)); }
static void proto_initWith(qd_t *q)   /* -initWithRequest:cachedResponse:client: */
{
    rec_t *r = rec(SELF);
    set_obj(q, &r->url, ARG(0));
    set_obj(q, &r->data, ARG(1));
    set_obj(q, &r->info, ARG(2));
    RET(SELF);
}
static void proto_request(qd_t *q) { RET(rec(SELF)->url); }
static void proto_cached(qd_t *q) { RET(rec(SELF)->data); }
static void proto_client(qd_t *q) { RET(rec(SELF)->info); }
static void proto_dealloc(qd_t *q) { rec_drop(q, SELF); }
static const qd_objc_method_t m_NSURLProtocol[] = {
    { "+registerClass:", protoc_register }, { "+unregisterClass:", protoc_unregister },
    { "+_protocolClassForRequest:", protoc_classFor }, { "+canInitWithRequest:", nil_ret },
    { "+propertyForKey:inRequest:", protoc_propertyForKey }, { "+setProperty:forKey:inRequest:", protoc_setProperty },
    { "+removePropertyForKey:inRequest:", noop }, { "+canonicalRequestForRequest:", nil_ret },
    { "-initWithRequest:cachedResponse:client:", proto_initWith }, { "-request", proto_request },
    { "-cachedResponse", proto_cached }, { "-client", proto_client }, { "-dealloc", proto_dealloc },
    { NULL }
};

/* ---- credentials, protection spaces, challenges: kept, never consulted ---- */
static uint32_t shared_creds;
static void credsc_shared(qd_t *q) { if (!shared_creds) shared_creds = obj_new(q, "NSURLCredentialStorage"); RET(shared_creds); }
static void creds_all(qd_t *q) { RET(ar(q, mdict(q))); }
static const qd_objc_method_t m_NSURLCredentialStorage[] = {
    { "+sharedCredentialStorage", credsc_shared }, { "-allCredentials", creds_all },
    { "-credentialsForProtectionSpace:", nil_ret }, { "-defaultCredentialForProtectionSpace:", nil_ret },
    { "-setCredential:forProtectionSpace:", noop }, { "-removeCredential:forProtectionSpace:", noop },
    { "-setDefaultCredential:forProtectionSpace:", noop }, { "-_web_setDefaultCredential:forProtectionSpace:", noop },
    { NULL }
};
static void cred_init(qd_t *q)  /* -initWithUser:password:persistence: */
{
    rec_t *r = rec(SELF);
    set_copy(q, &r->name, ARG(0));
    set_copy(q, &r->info, ARG(1));
    r->storage = (int)ARG(2);
    RET(SELF);
}
static void credc_cred(qd_t *q) { uint32_t o = obj_new(q, "NSURLCredential"); uint32_t v[3] = { ARG(0), ARG(1), ARG(2) }; RET(ar(q, qd_objc_send(q, o, "initWithUser:password:persistence:", 3, v))); }
static void cred_user(qd_t *q) { RET(rec(SELF)->name); }
static void cred_password(qd_t *q) { RET(rec(SELF)->info); }
static void cred_persistence(qd_t *q) { RET(rec(SELF)->storage); }
static void cred_has(qd_t *q) { RET(rec(SELF)->info != 0); }
static void any_dealloc(qd_t *q) { rec_drop(q, SELF); }
static const qd_objc_method_t m_NSURLCredential[] = {
    { "+credentialWithUser:password:persistence:", credc_cred }, { "-initWithUser:password:persistence:", cred_init },
    { "-user", cred_user }, { "-password", cred_password }, { "-persistence", cred_persistence },
    { "-hasPassword", cred_has }, { "-dealloc", any_dealloc },
    { NULL }
};
static void ps_init(qd_t *q)    /* -initWithHost:port:protocol:realm:authenticationMethod: */
{
    rec_t *r = rec(SELF);
    set_copy(q, &r->name, ARG(0));
    r->status = (int)ARG(1);
    set_copy(q, &r->method, ARG(2));
    set_copy(q, &r->info, ARG(3));
    set_copy(q, &r->mime, ARG(4));
    RET(SELF);
}
static void ps_host(qd_t *q) { RET(rec(SELF)->name); }
static void ps_port(qd_t *q) { RET(rec(SELF)->status); }
static void ps_protocol(qd_t *q) { RET(rec(SELF)->method); }
static void ps_realm(qd_t *q) { RET(rec(SELF)->info); }
static void ps_method(qd_t *q) { RET(rec(SELF)->mime); }
static const qd_objc_method_t m_NSURLProtectionSpace[] = {
    { "-initWithHost:port:protocol:realm:authenticationMethod:", ps_init }, { "-host", ps_host }, { "-port", ps_port },
    { "-protocol", ps_protocol }, { "-realm", ps_realm }, { "-authenticationMethod", ps_method },
    { "-isProxy", nil_ret }, { "-receivesCredentialSecurely", nil_ret }, { "-dealloc", any_dealloc },
    { NULL }
};
static const qd_objc_method_t m_NSURLAuthenticationChallenge[] = {
    { "-protectionSpace", nil_ret }, { "-proposedCredential", nil_ret }, { "-previousFailureCount", nil_ret },
    { "-failureResponse", nil_ret }, { "-error", nil_ret }, { "-sender", nil_ret },
    { NULL }
};

/* ---- cookies: curl's engine holds them; the Foundation API answers with empty lists ---- */
static uint32_t shared_jar;
static void jarc_shared(qd_t *q) { if (!shared_jar) shared_jar = obj_new(q, "NSHTTPCookieStorage"); RET(shared_jar); }
static void empty_array(qd_t *q) { RET(ar(q, send0(q, send0(q, C(q, "NSArray"), "alloc"), "init"))); }
static void empty_dict(qd_t *q) { RET(ar(q, mdict(q))); }
static int cookie_policy;
static void jar_policy(qd_t *q) { RET(cookie_policy); }
static void jar_setPolicy(qd_t *q) { cookie_policy = (int)ARG(0); }
static const qd_objc_method_t m_NSHTTPCookieStorage[] = {
    { "+sharedHTTPCookieStorage", jarc_shared }, { "-cookies", empty_array }, { "-cookiesForURL:", empty_array },
    { "-setCookie:", noop }, { "-deleteCookie:", noop }, { "-setCookies:forURL:mainDocumentURL:", noop },
    { "-cookieAcceptPolicy", jar_policy }, { "-setCookieAcceptPolicy:", jar_setPolicy },
    { "-_cookieStorage", nil_ret }, { "-_CFHTTPCookieStorage", nil_ret },
    { NULL }
};
static const qd_objc_method_t m_NSHTTPCookie[] = {
    { "+requestHeaderFieldsWithCookies:", empty_dict }, { "+cookiesWithResponseHeaderFields:forURL:", empty_array },
    { "+cookieWithProperties:", nil_ret },
    { NULL }
};

/* ---- NSURLConnection ---- */
typedef struct conn {
    uint32_t self, request, delegate;
    int state;                 /* 0 created, 1 started, 2 response sent, 3 done, 4 cancelled */
    int kind;                  /* 0 http(s), 1 file or data (whole body in buf) */
    char *buf;                 /* received and not yet delivered */
    size_t nbuf, capbuf;
    char *hdr;                 /* the last response's header block */
    size_t nhdr, caphdr;
    int done, failed, ferr;
    char errmsg[256];
    char final_url[4096], mime[128], charset[64];
    int64_t expected;
    int status;
    void *easy;
    struct curl_slist *slist;
    char *post;
    struct conn *next;
} conn_t;
static conn_t *conns;
static conn_t *conn_of(uint32_t o) { for (conn_t *c = conns; c; c = c->next) if (c->self == o) return c; return NULL; }
static void buf_add(char **b, size_t *n, size_t *cap, const void *p, size_t k)
{
    if (*n + k + 1 > *cap) { *cap = (*n + k + 1) * 2; *b = realloc(*b, *cap); }
    memcpy(*b + *n, p, k);
    *n += k;
    (*b)[*n] = 0;
}

static const char *mime_for(const char *path)
{
    const char *e = strrchr(path, '.');
    static const char *const m[][2] = {
        { "html", "text/html" }, { "htm", "text/html" }, { "xhtml", "application/xhtml+xml" }, { "txt", "text/plain" },
        { "css", "text/css" }, { "js", "application/x-javascript" }, { "png", "image/png" }, { "jpg", "image/jpeg" },
        { "jpeg", "image/jpeg" }, { "gif", "image/gif" }, { "ico", "image/x-icon" }, { "tif", "image/tiff" },
        { "tiff", "image/tiff" }, { "xml", "text/xml" }, { "svg", "image/svg+xml" }, { "pdf", "application/pdf" },
        { "plist", "text/xml" }, { "webarchive", "application/x-webarchive" }, { "rss", "application/rss+xml" },
    };
    if (e)
        for (unsigned i = 0; i < sizeof m / sizeof m[0]; i++)
            if (!strcasecmp(e + 1, m[i][0])) return m[i][1];
    return "application/octet-stream";
}
static int unhex(int c) { return isdigit(c) ? c - '0' : isxdigit(c) ? (tolower(c) - 'a' + 10) : 0; }
static void url_decode(const char *s, size_t n, char **out, size_t *on)
{
    *out = malloc(n + 1);
    size_t k = 0;
    for (size_t i = 0; i < n; i++)
        if (s[i] == '%' && i + 2 < n + 1 && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
            (*out)[k++] = (char)(unhex(s[i + 1]) * 16 + unhex(s[i + 2]));
            i += 2;
        } else (*out)[k++] = s[i];
    (*out)[k] = 0;
    *on = k;
}
static size_t b64_decode(const char *s, size_t n, char *out)
{
    size_t k = 0;
    uint32_t acc = 0;
    int bits = 0;
    for (size_t i = 0; i < n; i++) {
        int c = (unsigned char)s[i], v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+' || c == '-') v = 62;
        else if (c == '/' || c == '_') v = 63;
        else continue;
        acc = acc << 6 | (uint32_t)v;
        bits += 6;
        if (bits >= 8) { bits -= 8; out[k++] = (char)(acc >> bits); }
    }
    return k;
}

/* file: and data: URLs: the whole body at once */
static void load_local(qd_t *q, conn_t *c, const char *u)
{
    c->kind = 1;
    snprintf(c->final_url, sizeof c->final_url, "%s", u);
    c->status = 200;
    if (!strncasecmp(u, "data:", 5)) {
        const char *comma = strchr(u, ',');
        if (!comma) { c->failed = 1; c->ferr = -1000; snprintf(c->errmsg, sizeof c->errmsg, "bad data URL"); return; }
        char head[256];
        snprintf(head, sizeof head, "%.*s", (int)(comma - u - 5), u + 5);
        int b64 = strstr(head, ";base64") != NULL;
        char *semi = strchr(head, ';');
        if (semi) *semi = 0;
        snprintf(c->mime, sizeof c->mime, "%s", head[0] ? head : "text/plain");
        const char *cs = strstr(u, "charset=");
        if (cs && cs < comma) snprintf(c->charset, sizeof c->charset, "%.*s", (int)strcspn(cs + 8, ";,"), cs + 8);
        else if (!strncmp(c->mime, "text/", 5)) snprintf(c->charset, sizeof c->charset, "US-ASCII");
        char *d;
        size_t n;
        url_decode(comma + 1, strlen(comma + 1), &d, &n);
        if (b64) {
            char *o = malloc(n + 1);
            size_t k = b64_decode(d, n, o);
            buf_add(&c->buf, &c->nbuf, &c->capbuf, o, k);
            free(o);
        } else buf_add(&c->buf, &c->nbuf, &c->capbuf, d, n);
        free(d);
        c->expected = (int64_t)c->nbuf;
        c->done = 1;
        return;
    }
    /* file://[localhost]/path */
    const char *p = u + 5;
    if (!strncmp(p, "//", 2)) { p += 2; p = strchr(p, '/'); if (!p) p = "/"; }
    char *path;
    size_t pn;
    url_decode(p, strcspn(p, "?#"), &path, &pn);
    char hb[4096];
    const char *hp = qd_host_path(q, path, hb, sizeof hb);
    struct stat st;
    snprintf(c->mime, sizeof c->mime, "%s", mime_for(path));
    if (!strncmp(c->mime, "text/", 5)) c->charset[0] = 0;
    int fd = hp ? open(hp, O_RDONLY) : -1;
    if (fd < 0 || fstat(fd, &st) || S_ISDIR(st.st_mode)) {
        c->failed = 1;
        c->ferr = -1100;            /* NSURLErrorFileDoesNotExist */
        snprintf(c->errmsg, sizeof c->errmsg, "The file %s does not exist.", path);
        if (fd >= 0) close(fd);
        free(path);
        return;
    }
    char tmp[65536];
    ssize_t k;
    while ((k = read(fd, tmp, sizeof tmp)) > 0) buf_add(&c->buf, &c->nbuf, &c->capbuf, tmp, (size_t)k);
    close(fd);
    free(path);
    c->expected = (int64_t)c->nbuf;
    c->done = 1;
}

#ifdef QD_HAVE_CURL
static CURLM *multi;
static CURLSH *share;
static size_t on_body(char *p, size_t sz, size_t n, void *u)
{
    conn_t *c = u;
    buf_add(&c->buf, &c->nbuf, &c->capbuf, p, sz * n);
    return sz * n;
}
static size_t on_header(char *p, size_t sz, size_t n, void *u)
{
    conn_t *c = u;
    if (n * sz >= 5 && !strncmp(p, "HTTP/", 5)) c->nhdr = 0;        /* a new response (after a redirect or 100) */
    buf_add(&c->hdr, &c->nhdr, &c->caphdr, p, sz * n);
    return sz * n;
}
static const char *cookie_file(void)
{
    static char f[4200];
    if (!f[0]) snprintf(f, sizeof f, "%s/Library/Cookies/qrx-darwin-cookies.txt", qd_ns_home());
    return f;
}
static void start_http(qd_t *q, conn_t *c, const char *u)
{
    if (!multi) {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        multi = curl_multi_init();
        share = curl_share_init();
        curl_share_setopt(share, CURLSHOPT_SHARE, CURL_LOCK_DATA_COOKIE);
        curl_share_setopt(share, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
    }
    CURL *e = curl_easy_init();
    c->easy = e;
    curl_easy_setopt(e, CURLOPT_URL, u);
    curl_easy_setopt(e, CURLOPT_PRIVATE, c);
    curl_easy_setopt(e, CURLOPT_WRITEFUNCTION, on_body);
    curl_easy_setopt(e, CURLOPT_WRITEDATA, c);
    curl_easy_setopt(e, CURLOPT_HEADERFUNCTION, on_header);
    curl_easy_setopt(e, CURLOPT_HEADERDATA, c);
    curl_easy_setopt(e, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(e, CURLOPT_MAXREDIRS, 20L);
    curl_easy_setopt(e, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(e, CURLOPT_SHARE, share);
    curl_easy_setopt(e, CURLOPT_COOKIEFILE, cookie_file());
    curl_easy_setopt(e, CURLOPT_COOKIEJAR, cookie_file());
    curl_easy_setopt(e, CURLOPT_NOSIGNAL, 1L);
    rec_t *r = rec(c->request);
    curl_easy_setopt(e, CURLOPT_CONNECTTIMEOUT, (long)(r->timeout > 0 ? r->timeout : 60));
    const char *m = S(q, r->method);
    if (r->body) {
        uint32_t n = (uint32_t)send0(q, r->body, "length"), p = send0(q, r->body, "bytes");
        c->post = malloc(n + 1);
        if (n) memcpy(c->post, qd_ptr(q, p), n);
        curl_easy_setopt(e, CURLOPT_POSTFIELDSIZE, (long)n);
        curl_easy_setopt(e, CURLOPT_POSTFIELDS, c->post);
    }
    if (!strcmp(m, "HEAD")) curl_easy_setopt(e, CURLOPT_NOBODY, 1L);
    else if (strcmp(m, "GET") && strcmp(m, "POST")) curl_easy_setopt(e, CURLOPT_CUSTOMREQUEST, m);
    else if (!strcmp(m, "POST") && !r->body) { curl_easy_setopt(e, CURLOPT_POSTFIELDSIZE, 0L); curl_easy_setopt(e, CURLOPT_POSTFIELDS, ""); }
    int has_ua = 0;
    uint32_t keys = send0(q, r->headers, "allKeys");
    for (uint32_t i = 0, n = send0(q, keys, "count"); i < n; i++) {
        uint32_t k = send1(q, keys, "objectAtIndex:", i);
        const char *ks = S(q, k);
        if (!strcasecmp(ks, "Accept-Encoding") || !strcasecmp(ks, "Content-Length")) continue;
        if (!strcasecmp(ks, "User-Agent")) has_ua = 1;
        char line[8192];
        snprintf(line, sizeof line, "%s: %s", ks, S(q, send1(q, r->headers, "objectForKey:", k)));
        c->slist = curl_slist_append(c->slist, line);
    }
    if (!has_ua)
        c->slist = curl_slist_append(c->slist, "User-Agent: Mozilla/5.0 (Macintosh; U; PPC Mac OS X 10_5_8; en) "
                                               "AppleWebKit/533.22.3 (KHTML, like Gecko) Version/5.0.6 Safari/533.22.3");
    c->slist = curl_slist_append(c->slist, "Expect:");
    curl_easy_setopt(e, CURLOPT_HTTPHEADER, c->slist);
    curl_multi_add_handle(multi, e);
}
static void http_cleanup(conn_t *c)
{
    if (c->easy) { curl_multi_remove_handle(multi, c->easy); curl_easy_cleanup(c->easy); c->easy = NULL; }
    if (c->slist) { curl_slist_free_all(c->slist); c->slist = NULL; }
    free(c->post);
    c->post = NULL;
}
#else
static void start_http(qd_t *q, conn_t *c, const char *u)
{
    (void)q; (void)u;
    c->failed = 1;
    c->ferr = -1002;                /* NSURLErrorUnsupportedURL */
    snprintf(c->errmsg, sizeof c->errmsg, "this build has no network loading (libcurl)");
}
static void http_cleanup(conn_t *c) { (void)c; }
#endif

/* the response object from what came in */
static uint32_t make_response(qd_t *q, conn_t *c)
{
    uint32_t url = url_obj(q, c->final_url);
    int http = c->kind == 0;
    uint32_t o = obj_new(q, http ? "NSHTTPURLResponse" : "NSURLResponse");
    rec_t *r = rec(o);
    set_obj(q, &r->url, url);
    r->status = c->status;
    if (http) {
        uint32_t h = mdict(q);
        char *b = c->hdr ? strdup(c->hdr) : strdup("");
        for (char *line = strtok(b, "\r\n"); line; line = strtok(NULL, "\r\n")) {
            char *colon = strchr(line, ':');
            if (!colon || !strncmp(line, "HTTP/", 5)) continue;
            *colon = 0;
            char *v = colon + 1;
            while (*v == ' ' || *v == '\t') v++;
            if (!strcasecmp(line, "Content-Encoding") || !strcasecmp(line, "Transfer-Encoding")) continue;
            if (!strcasecmp(line, "Content-Type")) {
                snprintf(c->mime, sizeof c->mime, "%.*s", (int)strcspn(v, "; "), v);
                for (char *m = c->mime; *m; m++) *m = (char)tolower((unsigned char)*m);
                const char *cs = strcasestr(v, "charset=");
                if (cs) {
                    cs += 8;
                    if (*cs == '"') cs++;
                    snprintf(c->charset, sizeof c->charset, "%.*s", (int)strcspn(cs, "\"; "), cs);
                }
            }
            uint32_t key = str(q, line), old = header_get(q, h, line);
            if (old) {
                char *j = malloc(strlen(S(q, old)) + strlen(v) + 3);
                sprintf(j, "%s, %s", S(q, old), v);
                header_set(q, h, key, str(q, j));
                free(j);
            } else send2(q, h, "setObject:forKey:", str(q, v), key);
        }
        free(b);
        r->headers = retain(q, h);
        if (!c->mime[0]) {
            const char *path = c->final_url;
            snprintf(c->mime, sizeof c->mime, "%s", strchr(path + 8, '/') ? mime_for(path) : "text/html");
            if (!strcmp(c->mime, "application/octet-stream")) snprintf(c->mime, sizeof c->mime, "text/html");
        }
    }
    r->mime = retain(q, str(q, c->mime[0] ? c->mime : "application/octet-stream"));
    r->enc = c->charset[0] ? retain(q, str(q, c->charset)) : 0;
    r->expected = c->expected;
    return ar(q, o);
}
static uint32_t make_error(qd_t *q, conn_t *c)
{
    uint32_t info = mdict(q);
    send2(q, info, "setObject:forKey:", str(q, c->errmsg[0] ? c->errmsg : "The operation could not be completed."),
          str(q, "NSLocalizedDescription"));
    if (c->final_url[0]) {
        send2(q, info, "setObject:forKey:", url_obj(q, c->final_url), str(q, "NSErrorFailingURLKey"));
        send2(q, info, "setObject:forKey:", str(q, c->final_url), str(q, "NSErrorFailingURLStringKey"));
    }
    return send3(q, C(q, "NSError"), "errorWithDomain:code:userInfo:", str(q, "NSURLErrorDomain"), (uint32_t)c->ferr, info);
}

static void conn_start(qd_t *q, conn_t *c)
{
    if (c->state) return;
    c->state = 1;
    char u[8192];
    url_s(q, rec(c->request)->url, u, sizeof u);
    snprintf(c->final_url, sizeof c->final_url, "%s", u);
    if (getenv("QRX_DARWIN_TRACE_NET")) fprintf(stderr, "qrx-darwin: NSURLConnection %s %s\n", S(q, rec(c->request)->method), u);
    if (!strncasecmp(u, "http://", 7) || !strncasecmp(u, "https://", 8)) start_http(q, c, u);
    else if (!strncasecmp(u, "file:", 5) || !strncasecmp(u, "data:", 5)) load_local(q, c, u);
    else {
        c->failed = 1;
        c->ferr = -1002;
        snprintf(c->errmsg, sizeof c->errmsg, "unsupported URL");
    }
}
static void conn_finish(qd_t *q, conn_t *c)
{
    http_cleanup(c);
    if (c->state < 3) c->state = 3;
    release(q, c->delegate);
    c->delegate = 0;
    release(q, c->self);           /* the reference a running connection holds on itself */
}

/* deliver what came in; one pass over the connections */
static int pumping;
void qd_nsurl_pump(qd_t *q)
{
    qd_cfhttp_pump(q);
    if (pumping || !conns) return;
    pumping = 1;
#ifdef QD_HAVE_CURL
    if (multi) {
        int running = 0;
        curl_multi_perform(multi, &running);
        CURLMsg *m;
        int left;
        while ((m = curl_multi_info_read(multi, &left)))
            if (m->msg == CURLMSG_DONE) {
                conn_t *c = NULL;
                curl_easy_getinfo(m->easy_handle, CURLINFO_PRIVATE, (char **)&c);
                if (!c) continue;
                if (m->data.result != CURLE_OK) {
                    c->failed = 1;
                    CURLcode rc = m->data.result;
                    c->ferr = rc == CURLE_COULDNT_RESOLVE_HOST ? -1003 : rc == CURLE_COULDNT_CONNECT ? -1004
                            : rc == CURLE_OPERATION_TIMEDOUT ? -1001 : rc == CURLE_SSL_CONNECT_ERROR ? -1200 : -1005;
                    snprintf(c->errmsg, sizeof c->errmsg, "%s", curl_easy_strerror(rc));
                }
                c->done = 1;
            }
    }
#endif
    /* the delegate callbacks can release and so free any connection: walk a snapshot of the ids and look each
       one up again after a callback */
    uint32_t ids[256];
    int nid = 0;
    for (conn_t *c = conns; c && nid < 256; c = c->next) ids[nid++] = c->self;
    for (int k = 0; k < nid; k++) {
        conn_t *c = conn_of(ids[k]);
        if (!c || c->state < 1 || c->state >= 3) continue;
        uint32_t self = c->self, d = c->delegate;
        if (c->failed && c->state < 2) {
            uint32_t e = make_error(q, c);
            c->state = 3;
            retain(q, self);
            if (responds(q, d, "connection:didFailWithError:")) send2(q, d, "connection:didFailWithError:", self, e);
            conn_finish(q, c);
            release(q, self);
            continue;
        }
        /* the response: once the headers are in (http: a body byte or the end), at once for local URLs */
        if (c->state == 1 && (c->kind == 1 || c->nbuf || c->done)) {
#ifdef QD_HAVE_CURL
            if (c->easy) {
                long code = 0;
                char *eff = NULL;
                curl_off_t len = -1;
                curl_easy_getinfo(c->easy, CURLINFO_RESPONSE_CODE, &code);
                curl_easy_getinfo(c->easy, CURLINFO_EFFECTIVE_URL, &eff);
                curl_easy_getinfo(c->easy, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &len);
                c->status = (int)code;
                if (eff) snprintf(c->final_url, sizeof c->final_url, "%s", eff);
                c->expected = len >= 0 && !(c->hdr && strcasestr(c->hdr, "\ncontent-encoding:")) ? (int64_t)len : -1;
            }
#endif
            c->state = 2;
            uint32_t resp = make_response(q, c);
            retain(q, self);
            if (responds(q, d, "connection:didReceiveResponse:")) send2(q, d, "connection:didReceiveResponse:", self, resp);
            release(q, self);
            if (!(c = conn_of(self)) || c->state != 2) continue;        /* cancelled by the delegate */
        }
        if (c->state == 2 && c->nbuf) {
            size_t n = c->nbuf;
            uint32_t data = ar(q, qd_cf_data(q, c->buf, (uint32_t)n));
            c->nbuf = 0;
            retain(q, self);
            if (responds(q, d, "connection:didReceiveData:lengthReceived:")) {
                uint32_t v[3] = { self, data, (uint32_t)n };
                qd_objc_send(q, d, "connection:didReceiveData:lengthReceived:", 3, v);
            } else if (responds(q, d, "connection:didReceiveData:"))
                send2(q, d, "connection:didReceiveData:", self, data);
            release(q, self);
            if (!(c = conn_of(self)) || c->state != 2) continue;
        }
        if (c->state == 2 && c->done && !c->nbuf) {
            c->state = 3;
            retain(q, self);
            if (c->failed && responds(q, d, "connection:didFailWithError:"))
                send2(q, d, "connection:didFailWithError:", self, make_error(q, c));
            else if (!c->failed && responds(q, d, "connectionDidFinishLoading:")) send1(q, d, "connectionDidFinishLoading:", self);
            conn_finish(q, c);
            release(q, self);
        }
    }
    pumping = 0;
}
int qd_nsurl_busy(void)
{
    for (conn_t *c = conns; c; c = c->next) if (c->state == 1 || c->state == 2) return 1;
    return 0;
}

static uint32_t conn_make(qd_t *q, uint32_t self, uint32_t req, uint32_t delegate, int start)
{
    conn_t *c = calloc(1, sizeof *c);
    c->self = self;
    c->request = send0(q, req, "copy");
    c->delegate = retain(q, delegate);
    c->expected = -1;
    c->next = conns;
    conns = c;
    if (start) {
        retain(q, self);
        /* the request as it will go out: the delegate may change it */
        if (responds(q, delegate, "connection:willSendRequest:redirectResponse:")) {
            uint32_t v[3] = { self, c->request, 0 };
            uint32_t nr = qd_objc_send(q, delegate, "connection:willSendRequest:redirectResponse:", 3, v);
            if (getenv("QRX_DARWIN_TRACE_NET")) fprintf(stderr, "qrx-darwin: NSURLConnection willSendRequest -> %08x\n", nr);
            if (!nr) { c->state = 4; conn_finish(q, c); return self; }
            if (nr != c->request) { uint32_t o = c->request; c->request = send0(q, nr, "copy"); release(q, o); }
        }
        conn_start(q, c);
    }
    return self;
}
static void connc_connection(qd_t *q) { RET(ar(q, conn_make(q, obj_new(q, "NSURLConnection"), ARG(0), ARG(1), 1))); }
static void conn_initWith(qd_t *q) { RET(conn_make(q, SELF, ARG(0), ARG(1), 1)); }
static void conn_initWithStart(qd_t *q) { RET(conn_make(q, SELF, ARG(0), ARG(1), ARG(2) & 0xFF)); }
static void conn_private_init(qd_t *q)   /* _initWithRequest:delegate:usesCache:maxContentLength:startImmediately:connectionProperties: */
{
    /* maxContentLength is a long long: two argument words, so startImmediately is the sixth word */
    if (getenv("QRX_DARWIN_TRACE_NET")) {
        fprintf(stderr, "qrx-darwin: NSURLConnection private init start %u, called from", ARG(5) & 0xFF);
        uint32_t sp = q->p.cpu.gpr[1];
        for (int i = 0; i < 8 && sp && sp < QD_SPACE - 12; i++) { sp = qd_r32(q, sp); if (sp) fprintf(stderr, " %08x", qd_r32(q, sp + 8)); }
        fprintf(stderr, "\n");
    }
    RET(conn_make(q, SELF, ARG(0), ARG(1), ARG(5) & 0xFF));
}
static void conn_startm(qd_t *q)
{
    conn_t *c = conn_of(SELF);
    if (!c || c->state) return;
    retain(q, SELF);
    conn_start(q, c);
}
static void conn_cancel(qd_t *q)
{
    conn_t *c = conn_of(SELF);
    if (!c || c->state >= 3) return;
    int running = c->state >= 1;
    c->state = 4;
    http_cleanup(c);
    release(q, c->delegate);
    c->delegate = 0;
    if (running) release(q, SELF);
}
static void conn_dealloc(qd_t *q)
{
    for (conn_t **pp = &conns; *pp; pp = &(*pp)->next)
        if ((*pp)->self == SELF) {
            conn_t *c = *pp;
            *pp = c->next;
            http_cleanup(c);
            release(q, c->request);
            release(q, c->delegate);
            free(c->buf);
            free(c->hdr);
            free(c);
            return;
        }
}
static void connc_canHandle(qd_t *q)
{
    char u[4096];
    url_s(q, send0(q, ARG(0), "URL"), u, sizeof u);
    RET(!strncasecmp(u, "file:", 5) || !strncasecmp(u, "data:", 5)
#ifdef QD_HAVE_CURL
        || !strncasecmp(u, "http:", 5) || !strncasecmp(u, "https:", 6)
#endif
    );
}
/* +sendSynchronousRequest:returningResponse:error: runs the run loop until the load ends */
static void connc_sync(qd_t *q)
{
    uint32_t self = obj_new(q, "NSURLConnection");
    conn_make(q, self, ARG(0), 0, 1);
    conn_t *c = conn_of(self);
    uint32_t data = send0(q, send0(q, C(q, "NSMutableData"), "alloc"), "init");
    double until = 0;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    until = ts.tv_sec + ts.tv_nsec / 1e9 + (rec(c->request)->timeout > 0 ? rec(c->request)->timeout : 60);
    /* collect without a delegate: read the buffer here */
    while (c && !c->done && !c->failed) {
#ifdef QD_HAVE_CURL
        if (multi) {
            int running = 0;
            curl_multi_perform(multi, &running);
            CURLMsg *m;
            int left;
            while ((m = curl_multi_info_read(multi, &left)))
                if (m->msg == CURLMSG_DONE) {
                    conn_t *x = NULL;
                    curl_easy_getinfo(m->easy_handle, CURLINFO_PRIVATE, (char **)&x);
                    if (x) { x->done = 1; if (m->data.result != CURLE_OK) { x->failed = 1; x->ferr = -1005; snprintf(x->errmsg, sizeof x->errmsg, "%s", curl_easy_strerror(m->data.result)); } }
                }
            if (!c->done) curl_multi_wait(multi, NULL, 0, 50, NULL);
        }
#endif
        clock_gettime(CLOCK_MONOTONIC, &ts);
        if (ts.tv_sec + ts.tv_nsec / 1e9 > until) { c->failed = 1; c->ferr = -1001; snprintf(c->errmsg, sizeof c->errmsg, "timed out"); }
#ifdef QD_HAVE_CURL
        if (!multi && !c->done) break;
#else
        if (!c->done) break;
#endif
    }
#ifdef QD_HAVE_CURL
    if (c->easy) {
        long code = 0;
        char *eff = NULL;
        curl_easy_getinfo(c->easy, CURLINFO_RESPONSE_CODE, &code);
        curl_easy_getinfo(c->easy, CURLINFO_EFFECTIVE_URL, &eff);
        c->status = (int)code;
        if (eff) snprintf(c->final_url, sizeof c->final_url, "%s", eff);
    }
#endif
    uint32_t result = 0;
    if (!c->failed) {
        result = ar(q, qd_cf_data(q, c->buf ? c->buf : "", (uint32_t)c->nbuf));
        if (ARG(1)) qd_w32(q, ARG(1), make_response(q, c));
        if (ARG(2)) qd_w32(q, ARG(2), 0);
    } else {
        if (ARG(1)) qd_w32(q, ARG(1), 0);
        if (ARG(2)) qd_w32(q, ARG(2), make_error(q, c));
    }
    release(q, data);
    c->state = 3;
    http_cleanup(c);
    release(q, self);              /* the running reference */
    release(q, self);              /* ours */
    RET(result);
}
static const qd_objc_method_t m_NSURLConnection[] = {
    { "+connectionWithRequest:delegate:", connc_connection }, { "+canHandleRequest:", connc_canHandle },
    { "+sendSynchronousRequest:returningResponse:error:", connc_sync },
    { "-initWithRequest:delegate:", conn_initWith }, { "-initWithRequest:delegate:startImmediately:", conn_initWithStart },
    { "-_initWithRequest:delegate:usesCache:maxContentLength:startImmediately:connectionProperties:", conn_private_init },
    { "-start", conn_startm }, { "-cancel", conn_cancel }, { "-scheduleInRunLoop:forMode:", noop },
    { "-unscheduleFromRunLoop:forMode:", noop }, { "-setDelegateQueue:", noop }, { "-dealloc", conn_dealloc },
    { "-_setShouldSkipCancelOnRelease:", noop },
    { NULL }
};

/* ---- NSURLDownload: not supported yet (fails at once) ---- */
static void dl_init(qd_t *q) { RET(SELF); }
static const qd_objc_method_t m_NSURLDownload[] = {
    { "-initWithRequest:delegate:", dl_init }, { "-initWithResumeData:delegate:path:", dl_init },
    { "-cancel", noop }, { "-setDestination:allowOverwrite:", noop }, { "-request", nil_ret },
    { "-setDeletesFileUponFailure:", noop }, { "-deletesFileUponFailure", nil_ret }, { "-resumeData", nil_ret },
    { "+canResumeDownloadDecodedWithEncodingMIMEType:", nil_ret },
    { NULL }
};

/* ---- NSAppleEventManager: handlers are noted, no Apple events arrive ---- */
static uint32_t shared_aem;
static void aemc_shared(qd_t *q) { if (!shared_aem) shared_aem = obj_new(q, "NSAppleEventManager"); RET(shared_aem); }
static const qd_objc_method_t m_NSAppleEventManager[] = {
    { "+sharedAppleEventManager", aemc_shared }, { "-setEventHandler:andSelector:forEventClass:andEventID:", noop },
    { "-removeEventHandlerForEventClass:andEventID:", noop }, { "-currentAppleEvent", nil_ret },
    { "-currentReplyAppleEvent", nil_ret }, { "-suspendCurrentAppleEvent", nil_ret },
    { NULL }
};

/* ---- NSTimeZone: the host's local zone and fixed offsets ---- */
static uint32_t tz_new(qd_t *q, const char *name, int32_t off)
{
    uint32_t o = obj_new(q, "NSTimeZone");
    rec_t *r = rec(o);
    r->name = retain(q, str(q, name));
    r->tz_offset = off;
    return o;
}
static int32_t local_offset(time_t t, char *abbr, size_t n)
{
    struct tm tm;
    localtime_r(&t, &tm);
    if (abbr) snprintf(abbr, n, "%s", tm.tm_zone ? tm.tm_zone : "GMT");
    return (int32_t)tm.tm_gmtoff;
}
static uint32_t sys_tz, default_tz;
static uint32_t system_tz(qd_t *q)
{
    if (!sys_tz) {
        const char *n = getenv("TZ");
        char b[256] = "";
        if (!n || !*n) {
            ssize_t k = readlink("/etc/localtime", b, sizeof b - 1);
            if (k > 0) { b[k] = 0; char *z = strstr(b, "zoneinfo/"); n = z ? z + 9 : NULL; }
        }
        sys_tz = tz_new(q, n && *n ? n : "GMT", 0x7FFFFFFF);
    }
    return sys_tz;
}
static void tzc_system(qd_t *q) { RET(system_tz(q)); }
static void tzc_default(qd_t *q) { RET(default_tz ? default_tz : system_tz(q)); }
static void tzc_setDefault(qd_t *q) { uint32_t o = default_tz; default_tz = retain(q, ARG(0)); release(q, o); }
static void tzc_withName(qd_t *q)
{
    const char *n = S(q, ARG(0));
    if (!strcmp(n, "GMT") || !strcmp(n, "UTC")) { RET(ar(q, tz_new(q, n, 0))); return; }
    RET(ar(q, tz_new(q, n, 0x7FFFFFFF)));           /* other names: the host's rules for local time */
}
static void tzc_forSeconds(qd_t *q)
{
    int32_t s = (int32_t)ARG(0);
    char b[32];
    snprintf(b, sizeof b, "GMT%+03d%02d", s / 3600, abs(s / 60) % 60);
    RET(ar(q, tz_new(q, b, s)));
}
static void tzc_withAbbreviation(qd_t *q) { const char *n = S(q, ARG(0)); RET(ar(q, tz_new(q, n, !strcmp(n, "GMT") || !strcmp(n, "UTC") ? 0 : 0x7FFFFFFF))); }
static int32_t tz_offset_at(rec_t *r, double ref)
{
    if (r->tz_offset != 0x7FFFFFFF) return r->tz_offset;
    return local_offset((time_t)(ref + 978307200.0), NULL, 0);
}
static double now_ref(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (double)ts.tv_sec - 978307200.0 + ts.tv_nsec / 1e9;
}
static void tz_name(qd_t *q) { RET(rec(SELF)->name); }
static void tz_seconds(qd_t *q) { RET(tz_offset_at(rec(SELF), now_ref())); }
static void tz_secondsForDate(qd_t *q) { RET(tz_offset_at(rec(SELF), ARG(0) ? qd_ns_date_value(q, ARG(0)) : now_ref())); }
static void tz_abbreviation(qd_t *q)
{
    rec_t *r = rec(SELF);
    char b[64];
    if (r->tz_offset == 0x7FFFFFFF) local_offset(time(NULL), b, sizeof b);
    else if (!r->tz_offset) snprintf(b, sizeof b, "GMT");
    else snprintf(b, sizeof b, "GMT%+03d%02d", r->tz_offset / 3600, abs(r->tz_offset / 60) % 60);
    RET(str(q, b));
}
static void tz_isDST(qd_t *q)
{
    rec_t *r = rec(SELF);
    if (r->tz_offset != 0x7FFFFFFF) { RET(0); return; }
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    RET(tm.tm_isdst > 0);
}
static void tz_copy(qd_t *q) { RET(retain(q, SELF)); }
static void tz_dealloc(qd_t *q) { if (SELF != sys_tz) rec_drop(q, SELF); }
static void tz_isEqual(qd_t *q) { RET(ARG(0) == SELF || (ARG(0) && !strcmp(S(q, rec(SELF)->name), S(q, rec(ARG(0))->name)))); }
static const qd_objc_method_t m_NSTimeZone[] = {
    { "+systemTimeZone", tzc_system }, { "+localTimeZone", tzc_default }, { "+defaultTimeZone", tzc_default },
    { "+setDefaultTimeZone:", tzc_setDefault }, { "+resetSystemTimeZone", noop }, { "+timeZoneWithName:", tzc_withName },
    { "+timeZoneWithAbbreviation:", tzc_withAbbreviation }, { "+timeZoneForSecondsFromGMT:", tzc_forSeconds },
    { "-name", tz_name }, { "-description", tz_name }, { "-secondsFromGMT", tz_seconds },
    { "-secondsFromGMTForDate:", tz_secondsForDate }, { "-abbreviation", tz_abbreviation },
    { "-abbreviationForDate:", tz_abbreviation }, { "-isDaylightSavingTime", tz_isDST },
    { "-isDaylightSavingTimeForDate:", tz_isDST }, { "-copy", tz_copy }, { "-copyWithZone:", tz_copy },
    { "-isEqual:", tz_isEqual }, { "-isEqualToTimeZone:", tz_isEqual }, { "-dealloc", tz_dealloc },
    { NULL }
};


/* ---- NSScriptSuiteRegistry: scripting suites are not loaded (no Apple events arrive) ---- */
static uint32_t shared_ssr;
static void ssrc_shared(qd_t *q) { if (!shared_ssr) shared_ssr = obj_new(q, "NSScriptSuiteRegistry"); RET(shared_ssr); }
static void ssrc_setShared(qd_t *q) { if (ARG(0)) shared_ssr = retain(q, ARG(0)); }
static const qd_objc_method_t m_NSScriptSuiteRegistry[] = {
    { "+sharedScriptSuiteRegistry", ssrc_shared }, { "+setSharedScriptSuiteRegistry:", ssrc_setShared },
    { "-loadSuitesFromBundle:", noop }, { "-loadSuiteWithDictionary:fromBundle:", noop }, { "-suiteNames", empty_array },
    { "-classDescriptionWithAppleEventCode:", nil_ret }, { "-commandDescriptionWithAppleEventClass:andAppleEventCode:", nil_ret },
    { NULL }
};

/* ---- NSURLConnectionDelegateProxy: passes connection delegate messages to its delegate (ivar at +4) ---- */
static void dpx_setDelegate(qd_t *q) { qd_w32(q, SELF + 4, ARG(0)); }
static void dpx_delegate(qd_t *q) { RET(qd_r32(q, SELF + 4)); }
static void dpx_relay(qd_t *q)
{
    uint32_t d = qd_r32(q, SELF + 4);
    const char *s = qd_str(q, A(1));
    int n = 0;
    for (const char *p = s; *p; p++) n += *p == ':';
    if (d && qd_objc_responds(q, d, s)) {
        uint32_t a[6];
        for (int i = 0; i < n && i < 6; i++) a[i] = ARG(i);
        RET(qd_objc_send(q, d, s, n, a));
        return;
    }
    /* what NSURLConnection assumes for a delegate without the method */
    if (!strcmp(s, "connection:willSendRequest:redirectResponse:") || !strcmp(s, "connection:willCacheResponse:")) RET(ARG(1));
    else if (!strcmp(s, "connectionShouldUseCredentialStorage:")) RET(1);
    else RET(0);
}
static void dpx_responds(qd_t *q)
{
    uint32_t d = qd_r32(q, SELF + 4);
    const char *s = qd_str(q, ARG(0));
    RET(qd_objc_responds(q, SELF, s) || (d && qd_objc_responds(q, d, s)));
}
static const qd_objc_method_t m_NSURLConnectionDelegateProxy[] = {
    { "-setDelegate:", dpx_setDelegate }, { "-delegate", dpx_delegate }, { "-respondsToSelector:", dpx_responds },
    { "-connection:willSendRequest:redirectResponse:", dpx_relay }, { "-connection:didReceiveResponse:", dpx_relay },
    { "-connection:didReceiveData:lengthReceived:", dpx_relay }, { "-connection:didReceiveData:", dpx_relay },
    { "-connectionDidFinishLoading:", dpx_relay }, { "-connection:didFailWithError:", dpx_relay },
    { "-connection:willCacheResponse:", dpx_relay }, { "-connection:didReceiveAuthenticationChallenge:", dpx_relay },
    { "-connection:didCancelAuthenticationChallenge:", dpx_relay },
    { "-connection:canAuthenticateAgainstProtectionSpace:", dpx_relay },
    { "-connectionShouldUseCredentialStorage:", dpx_relay }, { "-connection:needNewBodyStream:", dpx_relay },
    { "-connection:didSendBodyData:totalBytesWritten:totalBytesExpectedToWrite:", dpx_relay },
    { NULL }
};

/* ---- NSScriptCommand: no Apple event is ever being handled ---- */
static const qd_objc_method_t m_NSScriptCommand[] = {
    { "+currentCommand", nil_ret }, { "-suspendExecution", noop }, { "-resumeExecutionWithResult:", noop },
    { "-evaluatedArguments", nil_ret }, { "-directParameter", nil_ret }, { "-evaluatedReceivers", nil_ret },
    { "-arguments", nil_ret }, { "-setScriptErrorNumber:", noop }, { "-setScriptErrorString:", noop },
    { NULL }
};

const qd_objc_ncls_t qd_nsurl_classes[] = {
    { "NSURLRequest", "NSObject", 8, m_NSURLRequest },
    { "NSMutableURLRequest", "NSURLRequest", 8, m_NSMutableURLRequest },
    { "NSURLResponse", "NSObject", 8, m_NSURLResponse },
    { "NSHTTPURLResponse", "NSURLResponse", 12, m_NSHTTPURLResponse },
    { "NSURLCache", "NSObject", 8, m_NSURLCache },
    { "NSCachedURLResponse", "NSObject", 8, m_NSCachedURLResponse },
    { "NSURLProtocol", "NSObject", 8, m_NSURLProtocol },
    { "NSURLCredentialStorage", "NSObject", 8, m_NSURLCredentialStorage },
    { "NSURLCredential", "NSObject", 8, m_NSURLCredential },
    { "NSURLProtectionSpace", "NSObject", 8, m_NSURLProtectionSpace },
    { "NSURLAuthenticationChallenge", "NSObject", 8, m_NSURLAuthenticationChallenge },
    { "NSHTTPCookieStorage", "NSObject", 8, m_NSHTTPCookieStorage },
    { "NSHTTPCookie", "NSObject", 8, m_NSHTTPCookie },
    { "NSURLConnection", "NSObject", 8, m_NSURLConnection },
    { "NSURLDownload", "NSObject", 8, m_NSURLDownload },
    { "NSAppleEventManager", "NSObject", 8, m_NSAppleEventManager },
    { "NSTimeZone", "NSObject", 8, m_NSTimeZone },
    { "NSScriptSuiteRegistry", "NSObject", 8, m_NSScriptSuiteRegistry },
    { "NSScriptCommand", "NSObject", 64, m_NSScriptCommand },
    { "NSURLConnectionDelegateProxy", "NSObject", 8, m_NSURLConnectionDelegateProxy },
    { NULL }
};
