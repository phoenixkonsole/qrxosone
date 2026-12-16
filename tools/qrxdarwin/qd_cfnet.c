/* QRXDarwin: the parts of CFNetwork that WebKit and Safari call directly. CFHTTPMessage keeps a
 * request or response (method, URL, version, status, headers, body) and can serialize and parse
 * one; the network itself goes through NSURLConnection (qd_nsurl.c). CFHTTPAuthentication knows
 * Basic credentials. Proxies: none. Cookies: the storage is empty. CFHost lookups are not offered
 * (callers fall back to their own resolution). */
#define _GNU_SOURCE
#include "qd.h"
#include "qd_objc.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))

enum { TID_HTTPMSG = 35, TID_HTTPAUTH = 36, TID_HOST = 37 };
enum { M_REQ = 8, M_METHOD = 12, M_STATUS = 16, M_URL = 20, M_VERSION = 24, M_HEADERS = 28, M_BODY = 32,
       M_LINE = 36, M_RAW = 40, M_DONE = 44, M_SIZE = 48 };

static int is(qd_t *q, uint32_t o, int tid) { return o && qd_cf_type(q, o) == tid; }
static uint32_t copy_dict(qd_t *q, uint32_t d)
{
    uint32_t r = qd_cf_dict(q), n = qd_cf_dict_count(q, d);
    for (uint32_t i = 0; i < n; i++) qd_cf_dict_set(q, r, qd_cf_dict_key(q, d, i), qd_cf_dict_value(q, d, i));
    return r;
}
static uint32_t copy_data(qd_t *q, uint32_t d)
{
    uint32_t n = qd_cf_data_len(q, d);
    return qd_cf_data(q, n ? qd_ptr(q, qd_cf_data_ptr(q, d)) : (const uint8_t *)"", n);
}
static uint32_t msg_new(qd_t *q, int req)
{
    uint32_t m = qd_cf_new(q, TID_HTTPMSG, M_SIZE);
    qd_w32(q, m + M_REQ, (uint32_t)req);
    qd_w32(q, m + M_HEADERS, qd_cf_dict(q));
    qd_w32(q, m + M_BODY, qd_cf_data(q, "", 0));
    qd_w32(q, m + M_VERSION, qd_cf_string(q, "HTTP/1.1"));
    return m;
}
/* headers: names compare without case */
static int hdr_find(qd_t *q, uint32_t m, const char *name)
{
    uint32_t d = qd_r32(q, m + M_HEADERS), n = qd_cf_dict_count(q, d);
    for (uint32_t i = 0; name && i < n; i++) {
        const char *k = qd_cf_cstr(q, qd_cf_dict_key(q, d, i));
        if (k && !strcasecmp(k, name)) return (int)i;
    }
    return -1;
}
static void hdr_set(qd_t *q, uint32_t m, const char *name, uint32_t value)
{
    uint32_t d = qd_r32(q, m + M_HEADERS);
    int i = hdr_find(q, m, name);
    if (i >= 0) {
        if (value) { qd_cf_dict_set(q, d, qd_cf_dict_key(q, d, (uint32_t)i), value); return; }
        qd_cf_dict_remove_at(q, d, (uint32_t)i);
        return;
    }
    if (value) qd_cf_dict_set(q, d, qd_cf_string(q, name), value);
}

/* (alloc, requestMethod, url, httpVersion) */
static void f_CFHTTPMessageCreateRequest(qd_t *q)
{
    uint32_t m = msg_new(q, 1);
    qd_w32(q, m + M_METHOD, A(1) ? A(1) : qd_cf_string(q, "GET"));
    qd_w32(q, m + M_URL, A(2));
    if (A(3)) qd_w32(q, m + M_VERSION, A(3));
    qd_w32(q, m + M_DONE, 1);
    RET(m);
}
static const char *reason(int code)
{
    switch (code) {
    case 200: return "OK"; case 201: return "Created"; case 204: return "No Content"; case 206: return "Partial Content";
    case 301: return "Moved Permanently"; case 302: return "Found"; case 303: return "See Other"; case 304: return "Not Modified";
    case 307: return "Temporary Redirect"; case 400: return "Bad Request"; case 401: return "Unauthorized"; case 403: return "Forbidden";
    case 404: return "Not Found"; case 407: return "Proxy Authentication Required"; case 500: return "Internal Server Error";
    case 502: return "Bad Gateway"; case 503: return "Service Unavailable";
    }
    return "";
}
/* (alloc, statusCode, statusDescription, httpVersion) */
static void f_CFHTTPMessageCreateResponse(qd_t *q)
{
    uint32_t m = msg_new(q, 0);
    int code = (int)A(1);
    const char *d = qd_cf_cstr(q, A(2)), *v = qd_cf_cstr(q, A(3));
    char line[512];
    snprintf(line, sizeof line, "%s %d %s", v ? v : "HTTP/1.1", code, d && *d ? d : reason(code));
    qd_w32(q, m + M_STATUS, (uint32_t)code);
    if (A(3)) qd_w32(q, m + M_VERSION, A(3));
    qd_w32(q, m + M_LINE, qd_cf_string(q, line));
    qd_w32(q, m + M_DONE, 1);
    RET(m);
}
static void f_CFHTTPMessageCreateEmpty(qd_t *q) { RET(msg_new(q, A(1) ? 1 : 0)); }   /* (alloc, isRequest) */
static void f_CFHTTPMessageCreateCopy(qd_t *q)
{
    uint32_t s = A(1);
    if (!is(q, s, TID_HTTPMSG)) { RET(0); return; }
    uint32_t m = qd_cf_new(q, TID_HTTPMSG, M_SIZE);
    memcpy(qd_ptr(q, m + 8), qd_ptr(q, s + 8), M_SIZE - 8);
    qd_w32(q, m + M_HEADERS, copy_dict(q, qd_r32(q, s + M_HEADERS)));
    qd_w32(q, m + M_BODY, copy_data(q, qd_r32(q, s + M_BODY)));
    qd_w32(q, m + M_RAW, 0);
    RET(m);
}
static void f_CFHTTPMessageIsRequest(qd_t *q) { RET(is(q, A(0), TID_HTTPMSG) && qd_r32(q, A(0) + M_REQ)); }
static uint32_t field(qd_t *q, uint32_t m, int off) { return is(q, m, TID_HTTPMSG) ? qd_r32(q, m + off) : 0; }
static void f_CFHTTPMessageCopyRequestMethod(qd_t *q) { RET(field(q, A(0), M_METHOD)); }
static void f_CFHTTPMessageCopyRequestURL(qd_t *q) { RET(field(q, A(0), M_URL)); }
static void f_CFHTTPMessageCopyVersion(qd_t *q) { RET(field(q, A(0), M_VERSION)); }
static void f_CFHTTPMessageGetResponseStatusCode(qd_t *q) { RET(field(q, A(0), M_STATUS)); }
static void f_CFHTTPMessageCopyResponseStatusLine(qd_t *q) { RET(field(q, A(0), M_LINE)); }
static void f_CFHTTPMessageIsHeaderComplete(qd_t *q) { RET(field(q, A(0), M_DONE)); }
static void f_CFHTTPMessageSetResponseURL(qd_t *q) { if (is(q, A(0), TID_HTTPMSG)) qd_w32(q, A(0) + M_URL, A(1)); }
static void f_CFHTTPMessageCopyHeaderFieldValue(qd_t *q)
{
    uint32_t m = A(0);
    int i = is(q, m, TID_HTTPMSG) ? hdr_find(q, m, qd_cf_cstr(q, A(1))) : -1;
    RET(i >= 0 ? qd_cf_dict_value(q, qd_r32(q, m + M_HEADERS), (uint32_t)i) : 0);
}
static void f_CFHTTPMessageCopyAllHeaderFields(qd_t *q) { RET(is(q, A(0), TID_HTTPMSG) ? copy_dict(q, qd_r32(q, A(0) + M_HEADERS)) : 0); }
static void f_CFHTTPMessageSetHeaderFieldValue(qd_t *q)
{
    const char *n = qd_cf_cstr(q, A(1));
    if (is(q, A(0), TID_HTTPMSG) && n) hdr_set(q, A(0), n, A(2));
}
static void f_CFHTTPMessageCopyBody(qd_t *q) { RET(is(q, A(0), TID_HTTPMSG) ? copy_data(q, qd_r32(q, A(0) + M_BODY)) : 0); }
static void f_CFHTTPMessageSetBody(qd_t *q) { if (is(q, A(0), TID_HTTPMSG)) qd_w32(q, A(0) + M_BODY, A(1) ? copy_data(q, A(1)) : qd_cf_data(q, "", 0)); }

/* text buffers */
typedef struct { char *b; size_t n, cap; } buf_t;
static void put(buf_t *b, const void *s, size_t n)
{
    if (b->n + n + 1 > b->cap) b->b = realloc(b->b, b->cap = (b->n + n + 1) * 2);
    memcpy(b->b + b->n, s, n);
    b->n += n;
    b->b[b->n] = 0;
}
static void puts_(buf_t *b, const char *s) { put(b, s, strlen(s)); }

/* the request target and host of a URL text */
static void url_target(const char *u, char *host, size_t hn, char *target, size_t tn)
{
    const char *p = strstr(u, "://");
    *host = 0;
    if (!p) { snprintf(target, tn, "%s", *u ? u : "/"); return; }
    p += 3;
    const char *e = p + strcspn(p, "/?#"), *at = memchr(p, '@', (size_t)(e - p));
    if (at) p = at + 1;
    snprintf(host, hn, "%.*s", (int)(e - p), p);
    size_t l = strcspn(e, "#");
    snprintf(target, tn, "%s%.*s", *e == '/' ? "" : "/", (int)l, e);
}
static void f_CFHTTPMessageCopySerializedMessage(qd_t *q)
{
    uint32_t m = A(0);
    if (!is(q, m, TID_HTTPMSG)) { RET(0); return; }
    buf_t b = { 0 };
    const char *v = qd_cf_cstr(q, qd_r32(q, m + M_VERSION));
    int has_host = hdr_find(q, m, "Host") >= 0;
    char host[512], target[4096];
    if (qd_r32(q, m + M_REQ)) {
        const char *meth = qd_cf_cstr(q, qd_r32(q, m + M_METHOD)), *u = qd_cf_url_path(q, qd_r32(q, m + M_URL));
        url_target(u ? u : "/", host, sizeof host, target, sizeof target);
        puts_(&b, meth ? meth : "GET"); puts_(&b, " "); puts_(&b, target); puts_(&b, " "); puts_(&b, v ? v : "HTTP/1.1"); puts_(&b, "\r\n");
        if (!has_host && *host) { puts_(&b, "Host: "); puts_(&b, host); puts_(&b, "\r\n"); }
    } else {
        const char *l = qd_cf_cstr(q, qd_r32(q, m + M_LINE));
        if (l) puts_(&b, l);
        else { char s[64]; snprintf(s, sizeof s, "%s %u %s", v ? v : "HTTP/1.1", qd_r32(q, m + M_STATUS), reason((int)qd_r32(q, m + M_STATUS))); puts_(&b, s); }
        puts_(&b, "\r\n");
    }
    uint32_t d = qd_r32(q, m + M_HEADERS), n = qd_cf_dict_count(q, d);
    for (uint32_t i = 0; i < n; i++) {
        const char *k = qd_cf_cstr(q, qd_cf_dict_key(q, d, i)), *val = qd_cf_cstr(q, qd_cf_dict_value(q, d, i));
        if (!k) continue;
        puts_(&b, k); puts_(&b, ": "); puts_(&b, val ? val : ""); puts_(&b, "\r\n");
    }
    puts_(&b, "\r\n");
    uint32_t body = qd_r32(q, m + M_BODY), bl = qd_cf_data_len(q, body);
    if (bl) put(&b, qd_ptr(q, qd_cf_data_ptr(q, body)), bl);
    RET(qd_cf_data(q, b.b, (uint32_t)b.n));
    free(b.b);
}
/* parse the start line and headers once they are complete; what follows is body */
static void msg_parse(qd_t *q, uint32_t m, const char *s, size_t hl)
{
    const char *e = s + hl, *l = s;
    int first = 1;
    while (l < e) {
        const char *nl = memchr(l, '\n', (size_t)(e - l));
        size_t n = nl ? (size_t)(nl - l) : (size_t)(e - l);
        size_t t = n;
        while (t && (l[t - 1] == '\r')) t--;
        if (first) {
            char *line = strndup(l, t);
            if (qd_r32(q, m + M_REQ)) {
                char meth[32] = "", tgt[4096] = "", ver[32] = "";
                sscanf(line, "%31s %4095s %31s", meth, tgt, ver);
                qd_w32(q, m + M_METHOD, qd_cf_string(q, meth));
                qd_w32(q, m + M_URL, qd_cf_url(q, tgt, 0));
                if (*ver) qd_w32(q, m + M_VERSION, qd_cf_string(q, ver));
            } else {
                char ver[32] = "";
                unsigned code = 0;
                sscanf(line, "%31s %u", ver, &code);
                qd_w32(q, m + M_STATUS, code);
                if (*ver) qd_w32(q, m + M_VERSION, qd_cf_string(q, ver));
                qd_w32(q, m + M_LINE, qd_cf_string(q, line));
            }
            free(line);
            first = 0;
        } else if (t) {
            const char *c = memchr(l, ':', t);
            if (c) {
                char *k = strndup(l, (size_t)(c - l));
                const char *v = c + 1, *ve = l + t;
                while (v < ve && (*v == ' ' || *v == '\t')) v++;
                uint32_t val = qd_cf_string_n(q, v, (size_t)(ve - v));
                int i = hdr_find(q, m, k);
                if (i >= 0) {                     /* repeated: joined with commas */
                    const char *old = qd_cf_cstr(q, qd_cf_dict_value(q, qd_r32(q, m + M_HEADERS), (uint32_t)i));
                    char *j = malloc(strlen(old ? old : "") + (size_t)(ve - v) + 3);
                    sprintf(j, "%s, %.*s", old ? old : "", (int)(ve - v), v);
                    val = qd_cf_string(q, j);
                    free(j);
                }
                hdr_set(q, m, k, val);
                free(k);
            }
        }
        l += n + 1;
    }
}
/* (message, bytes, length) */
static void f_CFHTTPMessageAppendBytes(qd_t *q)
{
    uint32_t m = A(0), len = A(2);
    if (!is(q, m, TID_HTTPMSG)) { RET(0); return; }
    if (qd_r32(q, m + M_DONE)) {
        uint32_t body = qd_r32(q, m + M_BODY), bl = qd_cf_data_len(q, body), p = qd_malloc(q, bl + len + 1);
        if (bl) memcpy(qd_ptr(q, p), qd_ptr(q, qd_cf_data_ptr(q, body)), bl);
        if (len) memcpy(qd_ptr(q, p + bl), qd_ptr(q, A(1)), len);
        qd_cf_data_set(q, body, p, bl + len);
        RET(1);
        return;
    }
    uint32_t raw = qd_r32(q, m + M_RAW);
    if (!raw) { raw = qd_cf_data(q, "", 0); qd_w32(q, m + M_RAW, raw); }
    uint32_t rl = qd_cf_data_len(q, raw), p = qd_malloc(q, rl + len + 1);
    if (rl) memcpy(qd_ptr(q, p), qd_ptr(q, qd_cf_data_ptr(q, raw)), rl);
    if (len) memcpy(qd_ptr(q, p + rl), qd_ptr(q, A(1)), len);
    qd_cf_data_set(q, raw, p, rl + len);
    const char *s = (const char *)qd_ptr(q, p);
    size_t n = rl + len, skip = 0;
    while (skip < n && (s[skip] == '\r' || s[skip] == '\n')) skip++;   /* blank lines before the start line */
    const char *h = NULL;
    size_t sep = 0;
    for (size_t i = skip; i + 1 < n; i++) {
        if (s[i] == '\n' && s[i + 1] == '\n') { h = s + i; sep = 2; break; }
        if (i + 3 < n && !memcmp(s + i, "\r\n\r\n", 4)) { h = s + i; sep = 4; break; }
    }
    if (!h) { RET(1); return; }
    msg_parse(q, m, s + skip, (size_t)(h - s) - skip);
    qd_w32(q, m + M_DONE, 1);
    size_t rest = n - (size_t)(h - s) - sep;
    qd_w32(q, m + M_BODY, qd_cf_data(q, h + sep, (uint32_t)rest));
    qd_w32(q, m + M_RAW, 0);
    RET(1);
}
static void f_CFHTTPMessageGetTypeID(qd_t *q) { RET(TID_HTTPMSG); }

/* ---- authentication: the scheme and realm of WWW-Authenticate; Basic credentials ---- */
static void b64(const char *in, char *out)
{
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t n = strlen(in), i;
    const uint8_t *s = (const uint8_t *)in;
    for (i = 0; i + 2 < n; i += 3) {
        *out++ = t[s[i] >> 2]; *out++ = t[(s[i] & 3) << 4 | s[i + 1] >> 4];
        *out++ = t[(s[i + 1] & 15) << 2 | s[i + 2] >> 6]; *out++ = t[s[i + 2] & 63];
    }
    if (n - i == 1) { *out++ = t[s[i] >> 2]; *out++ = t[(s[i] & 3) << 4]; *out++ = '='; *out++ = '='; }
    else if (n - i == 2) { *out++ = t[s[i] >> 2]; *out++ = t[(s[i] & 3) << 4 | s[i + 1] >> 4]; *out++ = t[(s[i + 1] & 15) << 2]; *out++ = '='; }
    *out = 0;
}
/* (alloc, response): method at +8, realm at +12 */
static void f_CFHTTPAuthenticationCreateFromResponse(qd_t *q)
{
    uint32_t r = A(1);
    if (!is(q, r, TID_HTTPMSG)) { RET(0); return; }
    int i = hdr_find(q, r, qd_r32(q, r + M_STATUS) == 407 ? "Proxy-Authenticate" : "WWW-Authenticate");
    const char *h = i >= 0 ? qd_cf_cstr(q, qd_cf_dict_value(q, qd_r32(q, r + M_HEADERS), (uint32_t)i)) : NULL;
    char scheme[32] = "Basic", realm[512] = "";
    if (h) {
        sscanf(h, "%31[A-Za-z0-9-]", scheme);
        const char *p = strcasestr(h, "realm=");
        if (p) { p += 6; if (*p == '"') { p++; snprintf(realm, sizeof realm, "%.*s", (int)strcspn(p, "\""), p); } else snprintf(realm, sizeof realm, "%.*s", (int)strcspn(p, ", "), p); }
    }
    uint32_t a = qd_cf_new(q, TID_HTTPAUTH, 16);
    qd_w32(q, a + 8, qd_cf_string(q, scheme));
    qd_w32(q, a + 12, qd_cf_string(q, realm));
    RET(a);
}
static void f_CFHTTPAuthenticationCopyMethod(qd_t *q) { RET(is(q, A(0), TID_HTTPAUTH) ? qd_r32(q, A(0) + 8) : 0); }
static void f_CFHTTPAuthenticationCopyRealm(qd_t *q) { RET(is(q, A(0), TID_HTTPAUTH) ? qd_r32(q, A(0) + 12) : 0); }
static void f_CFHTTPAuthenticationCopyDomains(qd_t *q) { RET(qd_cf_array(q)); }
static void f_CFHTTPAuthenticationRequiresUserNameAndPassword(qd_t *q) { RET(1); }
static void f_CFHTTPAuthenticationRequiresAccountDomain(qd_t *q) { RET(0); }
static void f_CFHTTPAuthenticationRequiresOrderedRequests(qd_t *q) { RET(0); }
static void f_CFHTTPAuthenticationIsValid(qd_t *q) { if (A(1)) { qd_w32(q, A(1), 0); qd_w32(q, A(1) + 4, 0); } RET(is(q, A(0), TID_HTTPAUTH)); }
static void f_CFHTTPAuthenticationGetTypeID(qd_t *q) { RET(TID_HTTPAUTH); }
/* (request, auth, username, password, CFStreamError *error): Basic only */
static void f_CFHTTPMessageApplyCredentials(qd_t *q)
{
    uint32_t m = A(0);
    const char *meth = is(q, A(1), TID_HTTPAUTH) ? qd_cf_cstr(q, qd_r32(q, A(1) + 8)) : "Basic";
    const char *u = qd_cf_cstr(q, A(2)), *p = qd_cf_cstr(q, A(3));
    if (A(4)) { qd_w32(q, A(4), 0); qd_w32(q, A(4) + 4, 0); }
    if (!is(q, m, TID_HTTPMSG) || !meth || strcasecmp(meth, "Basic")) {
        if (A(4)) { qd_w32(q, A(4), 4); qd_w32(q, A(4) + 4, (uint32_t)-1000); }   /* kCFStreamErrorDomainHTTP, unsupported */
        RET(0);
        return;
    }
    size_t n = strlen(u ? u : "") + strlen(p ? p : "") + 2;
    char *up = malloc(n), *enc = malloc(n * 2 + 16), *hv = malloc(n * 2 + 32);
    snprintf(up, n, "%s:%s", u ? u : "", p ? p : "");
    b64(up, enc);
    sprintf(hv, "Basic %s", enc);
    hdr_set(q, m, qd_r32(q, m + M_STATUS) == 407 ? "Proxy-Authorization" : "Authorization", qd_cf_string(q, hv));
    free(up); free(enc); free(hv);
    RET(1);
}
static void f_CFHTTPMessageAddAuthentication(qd_t *q) { RET(0); }

/* ---- cookies: an empty storage that accepts the policy ---- */
static uint32_t cookie_policy = 2;          /* NSHTTPCookieAcceptPolicyOnlyFromMainDocumentDomain */
static void f_CFHTTPCookieStorageGetDefault(qd_t *q) { RET(0x51434B53); }
static void f_CFHTTPCookieStorageCopyCookiesForURL(qd_t *q) { RET(qd_cf_array(q)); }
static void f_CFHTTPCookieStorageCopyCookies(qd_t *q) { RET(qd_cf_array(q)); }
static void f_CFHTTPCookieStorageSetCookies(qd_t *q) { (void)q; }
static void f_CFHTTPCookieStorageSetCookie(qd_t *q) { (void)q; }
static void f_CFHTTPCookieStorageDeleteCookie(qd_t *q) { (void)q; }
static void f_CFHTTPCookieStorageGetCookieAcceptPolicy(qd_t *q) { RET(cookie_policy); }
static void f_CFHTTPCookieStorageSetCookieAcceptPolicy(qd_t *q) { cookie_policy = A(1); }
static void f_CFHTTPCookieStorageScheduleWithRunLoop(qd_t *q) { (void)q; }
static void f_CFHTTPCookieStorageUnscheduleFromRunLoop(qd_t *q) { (void)q; }
static void f_CFHTTPCookieStorageAddObserver(qd_t *q) { (void)q; }
static void f_CFHTTPCookieStorageRemoveObserver(qd_t *q) { (void)q; }

/* ---- CFHost: a name; lookups are not started (callers resolve themselves) ---- */
static void f_CFHostCreateWithName(qd_t *q)
{
    uint32_t h = qd_cf_new(q, TID_HOST, 12);
    qd_w32(q, h + 8, A(1));
    RET(h);
}
static void f_CFHostGetTypeID(qd_t *q) { RET(TID_HOST); }
static void f_CFHostSetClient(qd_t *q) { RET(1); }
static void f_CFHostScheduleWithRunLoop(qd_t *q) { (void)q; }
static void f_CFHostUnscheduleFromRunLoop(qd_t *q) { (void)q; }
static void f_CFHostCancelInfoResolution(qd_t *q) { (void)q; }
/* (host, infoType, CFStreamError *error) */
static void f_CFHostStartInfoResolution(qd_t *q)
{
    if (A(2)) { qd_w32(q, A(2), 12); qd_w32(q, A(2) + 4, 4); }   /* kCFStreamErrorDomainNetDB, EAI_FAIL */
    RET(0);
}
static void f_CFHostGetAddressing(qd_t *q) { if (A(1)) qd_w32(q, A(1), 0); RET(0); }
static void f_CFHostGetNames(qd_t *q) { if (A(1)) qd_w32(q, A(1), 0); RET(0); }

/* ---- diagnostics and proxies ---- */
static void f_CFNetDiagnosticCreateWithURL(qd_t *q) { uint32_t d = qd_cf_new(q, 0, 12); qd_w32(q, d + 8, A(1)); RET(d); }
static void f_CFNetDiagnosticDiagnoseProblemInteractively(qd_t *q) { RET(0); }
static void f_CFNetDiagnosticCopyNetworkStatusPassively(qd_t *q) { if (A(1)) qd_w32(q, A(1), 0); RET(1); }   /* kCFNetDiagnosticConnectionUp */
/* (url, proxySettings): a direct connection */
static void f_CFNetworkCopyProxiesForURL(qd_t *q)
{
    uint32_t a = qd_cf_array(q), d = qd_cf_dict(q);
    qd_cf_dict_set(q, d, qd_cf_string(q, "kCFProxyTypeKey"), qd_cf_string(q, "kCFProxyTypeNone"));
    qd_cf_array_append(q, a, d);
    RET(a);
}
static void f_CFNetworkExecuteProxyAutoConfigurationURL(qd_t *q) { RET(0); }
static void f_CFNetworkExecuteProxyAutoConfigurationScript(qd_t *q) { RET(0); }
static void f_CFNetworkCopySystemProxySettings(qd_t *q) { RET(qd_cf_dict(q)); }

/* ---- constants that are not strings carrying their own name ---- */
#define CSTR(fn, s) static void fn(qd_t *q, uint32_t a) { qd_w32(q, a, qd_cf_string(q, s)); }
CSTR(k_http10, "HTTP/1.0")
CSTR(k_http11, "HTTP/1.1")
CSTR(k_basic, "Basic")
CSTR(k_digest, "Digest")
CSTR(k_ntlm, "NTLM")
CSTR(k_negotiate, "Negotiate")
CSTR(k_cfnetwork, "kCFErrorDomainCFNetwork")
CSTR(k_winsock, "kCFErrorDomainWinSock")

#define X(n) { "_" #n, f_##n, 0, NULL }
const qd_export_t qd_cfnet[] = {
    X(CFHTTPMessageCreateRequest), X(CFHTTPMessageCreateResponse), X(CFHTTPMessageCreateEmpty), X(CFHTTPMessageCreateCopy),
    X(CFHTTPMessageIsRequest), X(CFHTTPMessageCopyRequestMethod), X(CFHTTPMessageCopyRequestURL), X(CFHTTPMessageCopyVersion),
    X(CFHTTPMessageGetResponseStatusCode), X(CFHTTPMessageCopyResponseStatusLine), X(CFHTTPMessageIsHeaderComplete),
    X(CFHTTPMessageSetResponseURL), X(CFHTTPMessageCopyHeaderFieldValue), X(CFHTTPMessageCopyAllHeaderFields),
    X(CFHTTPMessageSetHeaderFieldValue), X(CFHTTPMessageCopyBody), X(CFHTTPMessageSetBody), X(CFHTTPMessageCopySerializedMessage),
    X(CFHTTPMessageAppendBytes), X(CFHTTPMessageGetTypeID), X(CFHTTPMessageApplyCredentials), X(CFHTTPMessageAddAuthentication),
    X(CFHTTPAuthenticationCreateFromResponse), X(CFHTTPAuthenticationCopyMethod), X(CFHTTPAuthenticationCopyRealm),
    X(CFHTTPAuthenticationCopyDomains), X(CFHTTPAuthenticationRequiresUserNameAndPassword), X(CFHTTPAuthenticationRequiresAccountDomain),
    X(CFHTTPAuthenticationRequiresOrderedRequests), X(CFHTTPAuthenticationIsValid), X(CFHTTPAuthenticationGetTypeID),
    X(CFHTTPCookieStorageGetDefault), X(CFHTTPCookieStorageCopyCookiesForURL), X(CFHTTPCookieStorageCopyCookies),
    X(CFHTTPCookieStorageSetCookies), X(CFHTTPCookieStorageSetCookie), X(CFHTTPCookieStorageDeleteCookie),
    X(CFHTTPCookieStorageGetCookieAcceptPolicy), X(CFHTTPCookieStorageSetCookieAcceptPolicy),
    X(CFHTTPCookieStorageScheduleWithRunLoop), X(CFHTTPCookieStorageUnscheduleFromRunLoop),
    X(CFHTTPCookieStorageAddObserver), X(CFHTTPCookieStorageRemoveObserver),
    X(CFHostCreateWithName), X(CFHostGetTypeID), X(CFHostSetClient), X(CFHostScheduleWithRunLoop), X(CFHostUnscheduleFromRunLoop),
    X(CFHostCancelInfoResolution), X(CFHostStartInfoResolution), X(CFHostGetAddressing), X(CFHostGetNames),
    X(CFNetDiagnosticCreateWithURL), X(CFNetDiagnosticDiagnoseProblemInteractively), X(CFNetDiagnosticCopyNetworkStatusPassively),
    X(CFNetworkCopyProxiesForURL), X(CFNetworkExecuteProxyAutoConfigurationURL), X(CFNetworkExecuteProxyAutoConfigurationScript),
    X(CFNetworkCopySystemProxySettings),
    { "__CFHTTPMessageSetResponseURL", f_CFHTTPMessageSetResponseURL }, { "__CFHTTPCookieStorageGetDefault", f_CFHTTPCookieStorageGetDefault },
    { "_kCFHTTPVersion1_0", NULL, 4, k_http10 }, { "_kCFHTTPVersion1_1", NULL, 4, k_http11 },
    { "_kCFHTTPAuthenticationSchemeBasic", NULL, 4, k_basic }, { "_kCFHTTPAuthenticationSchemeDigest", NULL, 4, k_digest },
    { "_kCFHTTPAuthenticationSchemeNTLM", NULL, 4, k_ntlm }, { "_kCFHTTPAuthenticationSchemeNegotiate", NULL, 4, k_negotiate },
    { "_kCFErrorDomainCFNetwork", NULL, 4, k_cfnetwork }, { "_kCFErrorDomainWinSock", NULL, 4, k_winsock },
    { NULL, NULL, 0, NULL }
};
