/* QRX OS One - qrx-win64: Windows.Foundation.Uri and Windows.Web.Http (HttpClient, HttpStringContent),
 * included by qrx_win64.c.
 *
 * HttpClient's requests end as they do on a Windows without a network: the async operation finishes
 * at once with AsyncStatus.Error and WININET_E_NAME_NOT_RESOLVED. Objects: { vtbl, data, refs, kind }
 * from host_object; QueryInterface gives IClosable/IAsyncInfo tear-offs where the layout differs. */
#define WH_NAME_NOT_RESOLVED 0x80072EE7ull
static const char *g_wh_iid_closable = "30d5a829-7fa4-4026-83bb-d75bae4ea99e";
static const char *g_wh_iid_asyncinfo = "00000036-0000-0000-c000-000000000046";
static int iid_is(x64cpu *c, uint64_t p, const char *iid) { uint8_t g[16], k[16]; x64_read_mem(c, p, g, 16); guid_bytes(iid, k); return !memcmp(g, k, 16); }
static uint64_t wh_closable(qwin *w)
{
    static uint64_t vt, o;
    static const char *const n[] = { "Closable::QueryInterface", "Closable::AddRef", "Closable::Release", "GetIids", "GetRuntimeClassName", "GetTrustLevel", "Closable::Close" };
    if (!vt) vt = host_vtbl(w, n, 7);
    if (!o) o = host_object(w, vt, 0);
    return o;
}
static uint64_t cl_QueryInterface(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(2), A(0)); return 0; }
static uint64_t cl_one(qwin *w, x64cpu *c, uint64_t *a) { return 1; }
static uint64_t cl_Close(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
/* the QueryInterface of the objects here: IClosable is a tear-off, everything else the object itself */
static uint64_t wh_QueryInterface(qwin *w, x64cpu *c, uint64_t *a)
{
    if (iid_is(c, A(1), g_wh_iid_closable)) { wr64(A(2), wh_closable(w)); return 0; }
    hc_AddRef(w, c, a); wr64(A(2), A(0));
    return 0;
}

/* ---- the failed operation: IAsyncOperationWithProgress<HttpResponseMessage, HttpProgress>
 * { put_Progress 6, get_Progress 7, put_Completed 8, get_Completed 9, GetResults 10 } with IAsyncInfo
 * { get_Id 6, get_Status 7, get_ErrorCode 8, Cancel 9, Close 10 } as the tear-off (data: the operation) */
static uint64_t fo_QueryInterface(qwin *w, x64cpu *c, uint64_t *a)
{
    if (iid_is(c, A(1), g_wh_iid_asyncinfo)) { uint64_t o = rd64(A(0) + 8); hc_AddRef(w, c, &o); wr64(A(2), o); return 0; }
    return wh_QueryInterface(w, c, a);
}
static uint64_t fi_QueryInterface(qwin *w, x64cpu *c, uint64_t *a)
{
    if (iid_is(c, A(1), g_wh_iid_asyncinfo)) { hc_AddRef(w, c, a); wr64(A(2), A(0)); return 0; }
    {   uint64_t q[3] = { rd64(A(0) + 8), A(1), A(2) }; return fo_QueryInterface(w, c, q); }
}
/* operation { vtbl, info, refs, result }, info { vtbl, operation, refs, status | HRESULT << 32 } */
static uint64_t op_state(uint64_t op) { return rd64(rd64(op + 8) + 24); }
static uint64_t fo_put_Completed(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t h = A(1), b[3] = { h, A(0), (uint32_t)op_state(A(0)) };
    if (h) call64(w, rd64(rd64(h) + 3 * 8u), 3, b);
    return 0;
}
static uint64_t fo_GetResults(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t st = op_state(A(0)), r = rd64(A(0) + 24);
    if ((uint32_t)st != 1) { wr64(A(1), 0); return st >> 32; }
    if (r) hc_AddRef(w, c, &r);
    wr64(A(1), r);
    return 0;
}
static uint64_t fo_zero_out(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), 0); return 0; }
static uint64_t fi_get_Status(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(1), (uint32_t)rd64(A(0) + 24)); return 0; }
static uint64_t fi_get_ErrorCode(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(1), (uint32_t)(rd64(A(0) + 24) >> 32)); return 0; }
/* an operation that is done: status 1 (Completed) with a result, or 3 (Error) with an HRESULT */
static uint64_t done_async(qwin *w, uint32_t status, uint32_t hr, uint64_t result)
{
    static uint64_t vo, vi;
    static const char *const no[] = { "FailedOp::QueryInterface", "AddRef", "Release", "GetIids", "GetRuntimeClassName", "GetTrustLevel",
        "Closable::Close", "FailedOp::zero_out", "FailedOp::put_Completed", "FailedOp::zero_out", "FailedOp::GetResults" };
    static const char *const ni[] = { "FailedInfo::QueryInterface", "AddRef", "Release", "GetIids", "GetRuntimeClassName", "GetTrustLevel",
        "AsyncInfo::get_Id", "FailedInfo::get_Status", "FailedInfo::get_ErrorCode", "Closable::Close", "Closable::Close" };
    uint64_t op, info;
    if (!vo) { vo = host_vtbl(w, no, 11); vi = host_vtbl(w, ni, 11); }
    op = tmp32(w, 32); info = tmp32(w, 32);
    wr64(op, vo); wr64(op + 8, info); wr64(op + 16, 1); wr64(op + 24, result);
    wr64(info, vi); wr64(info + 8, op); wr64(info + 16, 1); wr64(info + 24, status | (uint64_t)hr << 32);
    return op;
}
static uint64_t failed_async(qwin *w) { return done_async(w, 3, (uint32_t)WH_NAME_NOT_RESOLVED, 0); }

/* ---- Windows.Foundation.Uri: data = a host copy of the absolute URI */
static char *uri_str(uint64_t o) { return (char *)(uintptr_t)rd64(o + 8); }
static uint64_t uri_new(qwin *w, const char *s)
{
    static uint64_t vt;
    static const char *const n[] = { "Uri::QueryInterface", "AddRef", "Release", "GetIids", "GetRuntimeClassName", "GetTrustLevel",
        "Uri::get_AbsoluteUri", "Uri::get_DisplayUri", "Uri::get_Domain", "Uri::get_Extension", "Uri::get_Fragment", "Uri::get_Host",
        "Uri::get_Password", "Uri::get_Path", "Uri::get_Query", "Uri::get_QueryParsed", "Uri::get_RawUri", "Uri::get_SchemeName",
        "Uri::get_UserName", "Uri::get_Port", "Uri::get_Suspicious", "Uri::Equals", "Uri::CombineUri" };
    if (!vt) vt = host_vtbl(w, n, 23);
    return host_object(w, vt, (uint64_t)(uintptr_t)strdup(s));
}
/* base + relative the way RFC 3986 does the common cases */
static void uri_combine(const char *base, const char *rel, char *out, size_t max)
{
    const char *p;
    if (strstr(rel, "://")) { snprintf(out, max, "%s", rel); return; }
    p = strstr(base, "://");
    p = p ? strchr(p + 3, '/') : NULL;
    if (rel[0] == '/') { snprintf(out, max, "%.*s%s", p ? (int)(p - base) : (int)strlen(base), base, rel); return; }
    {   const char *last = strrchr(base, '/');
        if (!p || last < p) snprintf(out, max, "%s/%s", base, rel); else snprintf(out, max, "%.*s%s", (int)(last + 1 - base), base, rel); }
}
static uint64_t uf_CreateUri(qwin *w, x64cpu *c, uint64_t *a) { char s[1024]; hstr_name(w, A(1), s, sizeof s); wr64(A(2), uri_new(w, s)); return 0; }
static uint64_t uf_CreateWithRelativeUri(qwin *w, x64cpu *c, uint64_t *a)
{
    char b[1024], r[1024], o[2048];
    hstr_name(w, A(1), b, sizeof b); hstr_name(w, A(2), r, sizeof r);
    uri_combine(b, r, o, sizeof o);
    wr64(A(3), uri_new(w, o));
    return 0;
}
/* the parts: scheme://user:pass@host:port/path?query#fragment */
static void uri_part(const char *u, int which, char *out, size_t max)
{
    const char *s = strstr(u, "://"), *auth = s ? s + 3 : u, *pe = auth + strcspn(auth, "/?#"), *at, *host, *colon;
    out[0] = 0;
    at = memchr(auth, '@', (size_t)(pe - auth));
    host = at ? at + 1 : auth;
    colon = memchr(host, ':', (size_t)(pe - host));
    switch (which) {
    case 0: if (s) snprintf(out, max, "%.*s", (int)(s - u), u); break;                                     /* scheme */
    case 1: snprintf(out, max, "%.*s", (int)((colon ? colon : pe) - host), host); break;                   /* host */
    case 2: snprintf(out, max, "%.*s", (int)strcspn(pe, "?#"), pe); if (!out[0]) snprintf(out, max, "/"); break;   /* path */
    case 3: { const char *q = strchr(pe, '?'); if (q) snprintf(out, max, "%.*s", (int)strcspn(q, "#"), q); } break;   /* ?query */
    case 4: { const char *f = strchr(pe, '#'); if (f) snprintf(out, max, "%s", f); } break;                /* #fragment */
    case 5: if (colon) snprintf(out, max, "%.*s", (int)(pe - colon - 1), colon + 1); break;                /* port */
    case 6: if (at) snprintf(out, max, "%.*s", (int)strcspn(auth, ":@"), auth); break;                     /* user */
    }
}
static uint64_t uri_get(qwin *w, x64cpu *c, uint64_t *a, int which) { char p[1024]; uri_part(uri_str(A(0)), which, p, sizeof p); wr64(A(1), new_hstring(w, c, p)); return 0; }
static uint64_t u_get_AbsoluteUri(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), new_hstring(w, c, uri_str(A(0)))); return 0; }
static uint64_t u_get_Domain(qwin *w, x64cpu *c, uint64_t *a)
{
    char h[512], *d;
    uri_part(uri_str(A(0)), 1, h, sizeof h);
    d = strrchr(h, '.');
    if (d) { while (d > h && d[-1] != '.') d--; } else d = h;
    wr64(A(1), new_hstring(w, c, d));
    return 0;
}
static uint64_t u_get_Extension(qwin *w, x64cpu *c, uint64_t *a) { char p[1024], *e, *sl; uri_part(uri_str(A(0)), 2, p, sizeof p); e = strrchr(p, '.'); sl = strrchr(p, '/'); wr64(A(1), new_hstring(w, c, e && e > sl ? e : "")); return 0; }
static uint64_t u_get_Fragment(qwin *w, x64cpu *c, uint64_t *a) { return uri_get(w, c, a, 4); }
static uint64_t u_get_Host(qwin *w, x64cpu *c, uint64_t *a) { return uri_get(w, c, a, 1); }
static uint64_t u_get_Password(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), 0); return 0; }
static uint64_t u_get_Path(qwin *w, x64cpu *c, uint64_t *a) { return uri_get(w, c, a, 2); }
static uint64_t u_get_Query(qwin *w, x64cpu *c, uint64_t *a) { return uri_get(w, c, a, 3); }
static uint64_t u_get_SchemeName(qwin *w, x64cpu *c, uint64_t *a) { return uri_get(w, c, a, 0); }
static uint64_t u_get_UserName(qwin *w, x64cpu *c, uint64_t *a) { return uri_get(w, c, a, 6); }
static uint64_t u_get_Port(qwin *w, x64cpu *c, uint64_t *a)
{
    char p[32], s[16];
    uri_part(uri_str(A(0)), 5, p, sizeof p); uri_part(uri_str(A(0)), 0, s, sizeof s);
    wr32(A(1), p[0] ? (uint32_t)atoi(p) : !strcasecmp(s, "https") ? 443u : !strcasecmp(s, "http") ? 80u : 0u);
    return 0;
}
static uint64_t u_get_Suspicious(qwin *w, x64cpu *c, uint64_t *a) { x64_write_mem(c, A(1), "\0", 1); return 0; }
static uint64_t u_Equals(qwin *w, x64cpu *c, uint64_t *a) { uint8_t r = A(1) && rd64(A(1)) == rd64(A(0)) && !strcmp(uri_str(A(0)), uri_str(A(1))); x64_write_mem(c, A(2), &r, 1); return 0; }
static uint64_t u_CombineUri(qwin *w, x64cpu *c, uint64_t *a) { char r[1024], o[2048]; hstr_name(w, A(1), r, sizeof r); uri_combine(uri_str(A(0)), r, o, sizeof o); wr64(A(2), uri_new(w, o)); return 0; }
static uint64_t u_get_QueryParsed(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), 0); return 0x80004001ull; }

/* ---- HttpStringContent: data = a host copy of the text (headers and reading are not needed so far) */
static uint64_t content_new(qwin *w, x64cpu *c, uint64_t hs)
{
    static uint64_t vt;
    static const char *const n[] = { "Content::QueryInterface", "AddRef", "Release", "GetIids", "GetRuntimeClassName", "GetTrustLevel",
        "Content::get_Headers", "Content::BufferAllAsync", "Content::ReadAsBufferAsync", "Content::ReadAsInputStreamAsync",
        "Content::ReadAsStringAsync", "Content::TryComputeLength", "Content::WriteToStreamAsync" };
    char s[4096];
    if (!vt) vt = host_vtbl(w, n, 13);
    hstr_name(w, hs, s, sizeof s);
    return host_object(w, vt, (uint64_t)(uintptr_t)strdup(s));
}
static uint64_t sc_Create(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(2), content_new(w, c, A(1))); return 0; }
static uint64_t sc_CreateEnc(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(3), content_new(w, c, A(1))); return 0; }
static uint64_t sc_CreateEncMedia(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(4), content_new(w, c, A(1))); return 0; }
static uint64_t ct_ReadAsStringAsync(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), done_async(w, 1, 0, new_hstring(w, c, (char *)(uintptr_t)rd64(A(0) + 8)))); return 0; }
static uint64_t ct_failed(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), failed_async(w)); return 0; }
static uint64_t ct_TryComputeLength(qwin *w, x64cpu *c, uint64_t *a) { uint8_t t = 1; wr64(A(1), strlen((char *)(uintptr_t)rd64(A(0) + 8))); x64_write_mem(c, A(2), &t, 1); return 0; }
static uint64_t ct_notimpl(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), 0); return 0x80004001ull; }

/* ---- HttpResponseMessage: 503 Service Unavailable, empty content
 * { get_Content 6, put_Content 7, get_Headers 8, get_IsSuccessStatusCode 9, get_ReasonPhrase 10, put_ReasonPhrase 11,
 *   get_RequestMessage 12, put_RequestMessage 13, get_Source 14, put_Source 15, get_StatusCode 16, put_StatusCode 17,
 *   get_Version 18, put_Version 19, EnsureSuccessStatusCode 20 } */
static uint64_t rs_get_Content(qwin *w, x64cpu *c, uint64_t *a) { uint64_t o = rd64(A(0) + 8); hc_AddRef(w, c, &o); wr64(A(1), o); return 0; }
static uint64_t rs_false(qwin *w, x64cpu *c, uint64_t *a) { x64_write_mem(c, A(1), "\0", 1); return 0; }
static uint64_t rs_get_ReasonPhrase(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), new_hstring(w, c, "Service Unavailable")); return 0; }
static uint64_t rs_get_Source(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(1), 2); return 0; }                    /* HttpResponseMessageSource.Network */
static uint64_t rs_get_StatusCode(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(1), 503); return 0; }
static uint64_t rs_get_Version(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(1), 2); return 0; }                   /* HttpVersion.Http11 */
/* the response's headers: none; as IHttpResponseHeaderCollection (typed getters: null) and as IMap<String, String>
   { Lookup 6, get_Size 7, HasKey 8, GetView 9, Insert 10, Remove 11, Clear 12 } on the same empty object */
static uint64_t hd_Lookup(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(2), 0); return 0x8000000Bull; }   /* E_BOUNDS */
static uint64_t hd_get_Size(qwin *w, x64cpu *c, uint64_t *a) { wr32(A(1), 0); return 0; }
static uint64_t hd_HasKey(qwin *w, x64cpu *c, uint64_t *a) { x64_write_mem(c, A(2), "\0", 1); return 0; }
static uint64_t hd_GetView(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), 0); return 0x80004001ull; }
static uint64_t hd_Insert(qwin *w, x64cpu *c, uint64_t *a) { x64_write_mem(c, A(3), "\0", 1); return 0; }
static uint64_t rs_get_Headers(qwin *w, x64cpu *c, uint64_t *a)
{
    static uint64_t vt, o;
    static const char *const n[] = { "Uri::QueryInterface", "AddRef", "Release", "GetIids", "GetRuntimeClassName", "GetTrustLevel",
        "Headers::Lookup", "Headers::get_Size", "Headers::HasKey", "Headers::GetView", "Headers::Insert", "Response::put", "Response::put" };
    if (!vt) { vt = host_vtbl(w, n, 13); o = host_object(w, vt, 0); }
    hc_AddRef(w, c, &o);
    wr64(A(1), o);
    return 0;
}
static uint64_t rs_put(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
static uint64_t rs_Ensure(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), 0); return 0x80190000ull | 503; }    /* HTTP_E_STATUS_... */
static uint64_t response_new(qwin *w, x64cpu *c)
{
    static uint64_t vt;
    static const char *const n[] = { "Uri::QueryInterface", "AddRef", "Release", "GetIids", "GetRuntimeClassName", "GetTrustLevel",
        "Response::get_Content", "Response::put", "Response::get_Headers", "Response::false", "Response::get_ReasonPhrase", "Response::put",
        "FailedOp::zero_out", "Response::put", "Response::get_Source", "Response::put", "Response::get_StatusCode", "Response::put",
        "Response::get_Version", "Response::put", "Response::Ensure" };
    if (!vt) vt = host_vtbl(w, n, 21);
    return host_object(w, vt, content_new(w, c, 0));
}
/* ---- HttpClient: every request answered with 503 (no network here) */
static uint64_t http_client_new(qwin *w)
{
    static uint64_t vt;
    static const char *const n[] = { "HttpClient::QueryInterface", "AddRef", "Release", "GetIids", "GetRuntimeClassName", "GetTrustLevel",
        "HttpClient::Req2", "HttpClient::Req2", "HttpClient::Req3", "HttpClient::Req2", "HttpClient::Req2", "HttpClient::Req2",
        "HttpClient::Req3", "HttpClient::Req3", "HttpClient::Req2", "HttpClient::Req3", "HttpClient::get_DefaultRequestHeaders" };
    if (!vt) vt = host_vtbl(w, n, 17);
    return host_object(w, vt, 0);
}
static void http_log(qwin *w, uint64_t uri)
{
    if (uri && rd64(uri + 8) && rd64(uri) && w->verbose) qw_log(w, "HttpClient: %s: no network here, answered 503", uri_str(uri));
}
static uint64_t hc_Req2(qwin *w, x64cpu *c, uint64_t *a) { http_log(w, A(1)); wr64(A(2), done_async(w, 1, 0, response_new(w, c))); return 0; }   /* (uri|request, op*) */
static uint64_t hc_Req3(qwin *w, x64cpu *c, uint64_t *a) { http_log(w, A(1)); wr64(A(3), done_async(w, 1, 0, response_new(w, c))); return 0; }   /* (uri|request, content|option, op*) */
static uint64_t hc_get_DefaultRequestHeaders(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), 0); return 0x80004001ull; }
/* the factories: IActivationFactory::ActivateInstance and IHttpClientFactory::Create(filter, client*) share slot 6 */
static uint64_t hf_QueryInterface(qwin *w, x64cpu *c, uint64_t *a)
{
    static uint64_t vt2, f2;
    static const char *const n[] = { "HttpFactory::QueryInterface", "AddRef", "Release", "GetIids", "GetRuntimeClassName", "GetTrustLevel", "HttpFactory::Create" };
    if (iid_is(c, A(1), "00000035-0000-0000-c000-000000000046") || iid_is(c, A(1), "00000000-0000-0000-c000-000000000046")
        || iid_is(c, A(1), "af86e2e0-b12d-4c6a-9c5a-d7aa65101e90") || iid_is(c, A(1), "94ea2b94-e9cc-49e0-c0ff-ee64ca8f5b90")) { wr64(A(2), A(0)); return 0; }
    if (!vt2) { vt2 = host_vtbl(w, n, 7); f2 = host_object(w, vt2, 0); }
    wr64(A(2), f2);                                                    /* IHttpClientFactory */
    return 0;
}
static uint64_t hf_ActivateInstance(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), http_client_new(w)); return 0; }
static uint64_t hf_Create(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(2), http_client_new(w)); return 0; }

/* RoGetActivationFactory for these classes; 0 if the class is not one of them */
static uint64_t winrt_http_factory(qwin *w, x64cpu *c, const char *cn, uint64_t riid)
{
    if (!strcmp(cn, "Windows.Foundation.Uri")) {
        static uint64_t vt, f;
        static const char *const n[] = { "Closable::QueryInterface", "Closable::AddRef", "Closable::Release", "GetIids", "GetRuntimeClassName", "GetTrustLevel", "UriFactory::CreateUri", "UriFactory::CreateWithRelativeUri" };
        if (!vt) { vt = host_vtbl(w, n, 8); f = host_object(w, vt, 0); }
        return f;
    }
    if (!strcmp(cn, "Windows.Web.Http.HttpStringContent")) {
        static uint64_t vt, f;
        static const char *const n[] = { "Closable::QueryInterface", "Closable::AddRef", "Closable::Release", "GetIids", "GetRuntimeClassName", "GetTrustLevel", "StringContent::Create", "StringContent::CreateEnc", "StringContent::CreateEncMedia" };
        if (!vt) { vt = host_vtbl(w, n, 9); f = host_object(w, vt, 0); }
        return f;
    }
    if (!strcmp(cn, "Windows.Web.Http.HttpClient")) {
        static uint64_t vt, f;
        static const char *const n[] = { "HttpFactory::QueryInterface", "AddRef", "Release", "GetIids", "GetRuntimeClassName", "GetTrustLevel", "HttpFactory::ActivateInstance" };
        if (!vt) { vt = host_vtbl(w, n, 7); f = host_object(w, vt, 0); }
        if (riid && !iid_is(c, riid, "00000035-0000-0000-c000-000000000046") && !iid_is(c, riid, "00000000-0000-0000-c000-000000000046")) { uint64_t o = 0, q[3] = { f, riid, 0 }; uint32_t cell = tmp32(w, 8); q[2] = cell; hf_QueryInterface(w, c, q); o = rd64(cell); tfree(w, cell); return o; }
        return f;
    }
    return 0;
}
#define WINRT_HTTP_API \
    { "hostcom", "Closable::QueryInterface", cl_QueryInterface }, { "hostcom", "Closable::AddRef", cl_one }, { "hostcom", "Closable::Release", cl_one }, \
    { "hostcom", "Closable::Close", cl_Close }, { "hostcom", "FailedOp::QueryInterface", fo_QueryInterface }, { "hostcom", "FailedOp::zero_out", fo_zero_out }, \
    { "hostcom", "FailedOp::put_Completed", fo_put_Completed }, { "hostcom", "FailedOp::GetResults", fo_GetResults }, \
    { "hostcom", "FailedInfo::QueryInterface", fi_QueryInterface }, { "hostcom", "FailedInfo::get_Status", fi_get_Status }, { "hostcom", "FailedInfo::get_ErrorCode", fi_get_ErrorCode }, \
    { "hostcom", "Uri::QueryInterface", wh_QueryInterface }, { "hostcom", "Uri::get_AbsoluteUri", u_get_AbsoluteUri }, { "hostcom", "Uri::get_DisplayUri", u_get_AbsoluteUri }, \
    { "hostcom", "Uri::get_Domain", u_get_Domain }, { "hostcom", "Uri::get_Extension", u_get_Extension }, { "hostcom", "Uri::get_Fragment", u_get_Fragment }, \
    { "hostcom", "Uri::get_Host", u_get_Host }, { "hostcom", "Uri::get_Password", u_get_Password }, { "hostcom", "Uri::get_Path", u_get_Path }, \
    { "hostcom", "Uri::get_Query", u_get_Query }, { "hostcom", "Uri::get_QueryParsed", u_get_QueryParsed }, { "hostcom", "Uri::get_RawUri", u_get_AbsoluteUri }, \
    { "hostcom", "Uri::get_SchemeName", u_get_SchemeName }, { "hostcom", "Uri::get_UserName", u_get_UserName }, { "hostcom", "Uri::get_Port", u_get_Port }, \
    { "hostcom", "Uri::get_Suspicious", u_get_Suspicious }, { "hostcom", "Uri::Equals", u_Equals }, { "hostcom", "Uri::CombineUri", u_CombineUri }, \
    { "hostcom", "UriFactory::CreateUri", uf_CreateUri }, { "hostcom", "UriFactory::CreateWithRelativeUri", uf_CreateWithRelativeUri }, \
    { "hostcom", "StringContent::Create", sc_Create }, { "hostcom", "StringContent::CreateEnc", sc_CreateEnc }, { "hostcom", "StringContent::CreateEncMedia", sc_CreateEncMedia }, \
    { "hostcom", "Content::QueryInterface", wh_QueryInterface }, { "hostcom", "Content::get_Headers", ct_notimpl }, { "hostcom", "Content::BufferAllAsync", ct_failed }, \
    { "hostcom", "Content::ReadAsBufferAsync", ct_failed }, { "hostcom", "Content::ReadAsInputStreamAsync", ct_failed }, \
    { "hostcom", "Content::ReadAsStringAsync", ct_ReadAsStringAsync }, { "hostcom", "Content::TryComputeLength", ct_TryComputeLength }, \
    { "hostcom", "Content::WriteToStreamAsync", ct_failed }, \
    { "hostcom", "Response::get_Content", rs_get_Content }, { "hostcom", "Response::put", rs_put }, { "hostcom", "Response::get_Headers", rs_get_Headers }, \
    { "hostcom", "Headers::Lookup", hd_Lookup }, { "hostcom", "Headers::get_Size", hd_get_Size }, { "hostcom", "Headers::HasKey", hd_HasKey }, \
    { "hostcom", "Headers::GetView", hd_GetView }, { "hostcom", "Headers::Insert", hd_Insert }, { "hostcom", "Response::false", rs_false }, \
    { "hostcom", "Response::get_ReasonPhrase", rs_get_ReasonPhrase }, { "hostcom", "Response::get_Source", rs_get_Source }, { "hostcom", "Response::get_StatusCode", rs_get_StatusCode }, \
    { "hostcom", "Response::get_Version", rs_get_Version }, { "hostcom", "Response::Ensure", rs_Ensure }, \
    { "hostcom", "HttpClient::QueryInterface", wh_QueryInterface }, { "hostcom", "HttpClient::Req2", hc_Req2 }, { "hostcom", "HttpClient::Req3", hc_Req3 }, \
    { "hostcom", "HttpClient::get_DefaultRequestHeaders", hc_get_DefaultRequestHeaders }, \
    { "hostcom", "HttpFactory::QueryInterface", hf_QueryInterface }, { "hostcom", "HttpFactory::ActivateInstance", hf_ActivateInstance }, { "hostcom", "HttpFactory::Create", hf_Create },
