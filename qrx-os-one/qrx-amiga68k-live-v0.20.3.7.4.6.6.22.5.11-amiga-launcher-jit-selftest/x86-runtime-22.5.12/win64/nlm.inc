/* QRX OS One - qrx-win64: CoCreateInstance for 64-bit programs, included by qrx_win64.c.
 *
 * The Network List Manager (CLSID_NetworkListManager) says the machine is connected to the internet:
 * programs such as Spotify ask it before they try (the host does the real networking, see net64.inc).
 * INetworkListManager is an IDispatch interface: QueryInterface AddRef Release, GetTypeInfoCount
 * GetTypeInfo GetIDsOfNames Invoke, then GetNetworks GetNetwork GetNetworkConnections GetNetworkConnection
 * get_IsConnectedToInternet get_IsConnected GetConnectivity SetSimulatedProfileInfo ClearSimulatedProfileInfo.
 * Events (IConnectionPointContainer) are not offered: nothing changes.
 * Other classes are not registered (REGDB_E_CLASSNOTREG), as before. */
static uint64_t g_nlm_vt;
static uint64_t nlm_QueryInterface(qwin *w, x64cpu *c, uint64_t *a)
{
    static const char *ok[] = { "00000000-0000-0000-c000-000000000046", "00020400-0000-0000-c000-000000000046",   /* IUnknown, IDispatch */
                                "dcb00000-570f-4a9b-8d69-199fdba5723b" };                                          /* INetworkListManager */
    uint8_t g[16], k[16];
    unsigned i;
    x64_read_mem(c, A(1), g, 16);
    for (i = 0; i < sizeof ok / sizeof ok[0]; i++) {
        guid_bytes(ok[i], k);
        if (!memcmp(g, k, 16)) { hc_AddRef(w, c, a); wr64(A(2), A(0)); return 0; }
    }
    wr64(A(2), 0);
    return 0x80004002ull;                                   /* E_NOINTERFACE */
}
static uint64_t nlm_zero_count(qwin *w, x64cpu *c, uint64_t *a) { if (A(1)) wr32(A(1), 0); return 0; }
static uint64_t nlm_notimpl1(qwin *w, x64cpu *c, uint64_t *a) { if (A(1)) wr64(A(1), 0); return 0x80004001ull; }
static uint64_t nlm_notimpl2(qwin *w, x64cpu *c, uint64_t *a) { if (A(2)) wr64(A(2), 0); return 0x80004001ull; }
static uint64_t nlm_notimpl(qwin *w, x64cpu *c, uint64_t *a) { return 0x80004001ull; }
static uint64_t nlm_true(qwin *w, x64cpu *c, uint64_t *a)                 /* VARIANT_BOOL: VARIANT_TRUE */
{
    if (!A(1)) return 0x80004003ull;
    x64_write_mem(c, A(1), (const uint8_t[2]){ 0xFF, 0xFF }, 2);
    return 0;
}
static uint64_t nlm_GetConnectivity(qwin *w, x64cpu *c, uint64_t *a)
{
    if (!A(1)) return 0x80004003ull;
    wr32(A(1), 0x40 | 0x400);                             /* NLM_CONNECTIVITY_IPV4_INTERNET, IPV6_NOTRAFFIC */
    return 0;
}
static uint64_t nlm_ok(qwin *w, x64cpu *c, uint64_t *a) { return 0; }
static uint64_t nlm_new(qwin *w)
{
    if (!g_nlm_vt) {
        static const w64fn f[16] = { nlm_QueryInterface, hc_AddRef, hc_Release, nlm_zero_count, nlm_notimpl, nlm_notimpl, nlm_notimpl,
            nlm_notimpl2, nlm_notimpl2, nlm_notimpl1, nlm_notimpl2, nlm_true, nlm_true, nlm_GetConnectivity, nlm_notimpl, nlm_ok };
        char n[32];
        unsigned k;
        g_nlm_vt = tmp32(w, 16 * 8);
        for (k = 0; k < 16; k++) { snprintf(n, sizeof n, "netlistmgr.%u", k); wr64(g_nlm_vt + k * 8u, stub_fn(w, n, f[k])); }
    }
    return host_object(w, g_nlm_vt, 0);
}
/* CoCreateInstance(clsid, outer, context, iid, ppv) */
static uint64_t o_CoCreateInstance(qwin *w, x64cpu *c, uint64_t *a)
{
    uint8_t g[16], k[16];
    if (!A(4)) return 0x80004003ull;
    wr64(A(4), 0);
    x64_read_mem(c, A(0), g, 16);
    guid_bytes("dcb00c01-570f-4a9b-8d69-199fdba5723b", k);    /* CLSID_NetworkListManager */
    if (!memcmp(g, k, 16)) {
        uint64_t o = nlm_new(w), q[3] = { o, A(3), A(4) };
        uint64_t r = nlm_QueryInterface(w, c, q);
        hc_Release(w, c, q);                                  /* the QueryInterface holds it */
        if (w->verbose) qw_log(w, "CoCreateInstance(NetworkListManager) = %llx", (unsigned long long)r);
        return r;
    }
    if (w->verbose) {
        char t[48];
        snprintf(t, sizeof t, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", g[3], g[2], g[1], g[0], g[5], g[4], g[7], g[6], g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
        qw_log(w, "CoCreateInstance(%s): not registered", t);
    }
    return 0x80040154ull;                                     /* REGDB_E_CLASSNOTREG */
}
