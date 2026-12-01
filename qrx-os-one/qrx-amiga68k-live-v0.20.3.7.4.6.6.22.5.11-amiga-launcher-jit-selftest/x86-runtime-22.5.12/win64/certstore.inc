/* QRX OS One - qrx-win64: certificate stores (crypt32), included by qrx_win64.c.
 *
 * The system store "ROOT" holds the host's trusted certificates (QRX_WIN_ROOT_CERTS, else SSL_CERT_FILE, else
 * /etc/ssl/certs/ca-certificates.crt; PEM), as Windows holds the ones its administrator trusts: Chromium's
 * verifier and programs that read the store (CertOpenSystemStore "ROOT") trust what the host trusts. Other
 * system stores are empty; memory and collection stores work. Certificates are not verified here.
 *
 * CERT_CONTEXT (x64): encoding 0, pbCertEncoded 8, cbCertEncoded 16, pCertInfo 24, hCertStore 32.
 * CERT_INFO (x64): version 0, SerialNumber 8, SignatureAlgorithm 24, Issuer 48, NotBefore 64, NotAfter 72,
 * Subject 80, SubjectPublicKeyInfo 96, ... (208 bytes). A blob is { u32 cb; ptr pb }. */
#define CS_MAX 256
#define CS_CERTS 1024
typedef struct { int used, coll, kids[16], nkid; uint32_t h; uint32_t *ctx; int n, cap; } cstore;
static cstore g_cs[CS_MAX];
static int cs_of(uint64_t h) { int i; for (i = 0; i < CS_MAX; i++) if (g_cs[i].used && g_cs[i].h == h) return i; return -1; }
static int cs_new(qwin *w, int coll)
{
    int i;
    for (i = 0; i < CS_MAX && g_cs[i].used; i++) ;
    if (i == CS_MAX) return -1;
    memset(&g_cs[i], 0, sizeof g_cs[i]);
    g_cs[i].used = 1; g_cs[i].coll = coll;
    g_cs[i].h = tmp32(w, 16);
    wr64(g_cs[i].h, 0x53435851ull); wr64(g_cs[i].h + 8, (uint64_t)i);   /* "QXCS" */
    return i;
}
/* DER: the element at p (tag, contents, total length); 0 when broken */
static int der_el(const uint8_t *p, const uint8_t *end, int *tag, const uint8_t **body, size_t *blen)
{
    size_t len, k, hl = 2;
    if (end - p < 2) return 0;
    *tag = p[0];
    len = p[1];
    if (len & 0x80) {
        k = len & 0x7F;
        if (k < 1 || k > 4 || (size_t)(end - p) < 2 + k) return 0;
        for (len = 0, hl = 2; k; k--) len = len << 8 | p[hl++];
    }
    if ((size_t)(end - p) < hl + len) return 0;
    *body = p + hl; *blen = len;
    return (int)(hl + len);
}
/* the issuer and subject Name elements (with tag and length) of a certificate */
static int cert_names(const uint8_t *d, size_t n, const uint8_t **iss, size_t *issn, const uint8_t **sub, size_t *subn, const uint8_t **ser, size_t *sern)
{
    const uint8_t *b, *t, *end; size_t bl, tl; int tag, k, i;
    if (!der_el(d, d + n, &tag, &b, &bl) || tag != 0x30) return 0;             /* Certificate */
    if (!der_el(b, b + bl, &tag, &t, &tl) || tag != 0x30) return 0;            /* TBSCertificate */
    end = t + tl;
    for (i = 0; i < 6 && t < end; i++) {
        const uint8_t *eb; size_t el;
        if (!(k = der_el(t, end, &tag, &eb, &el))) return 0;
        if (i == 0 && tag == 0xA0) { t += k; i--; continue; }                     /* [0] version */
        if (i == 0) { *ser = eb; *sern = el; }
        if (i == 2) { *iss = t; *issn = (size_t)k; }
        if (i == 4) { *sub = t; *subn = (size_t)k; return 1; }
        t += k;
    }
    return 0;
}
/* a certificate context in guest memory */
static uint32_t cert_ctx(qwin *w, const uint8_t *der, uint32_t n, uint32_t store)
{
    uint32_t ctx = tmp32(w, 40 + 208 + n), info = ctx + 40, pb = info + 208, k;
    const uint8_t *iss = der, *sub = der, *ser = der; size_t issn = 0, subn = 0, sern = 0;
    for (k = 0; k < 248; k += 8) wr64(ctx + k, 0);
    x64_write_mem(&g_cur->c, pb, der, n);
    wr32(ctx, 1); wr64(ctx + 8, pb); wr32(ctx + 16, n); wr64(ctx + 24, info); wr64(ctx + 32, store);
    wr32(info, 2);
    if (cert_names(der, n, &iss, &issn, &sub, &subn, &ser, &sern)) {
        wr32(info + 8, (uint32_t)sern); wr64(info + 16, pb + (uint32_t)(ser - der));   /* (big-endian; Windows keeps it reversed) */
        wr32(info + 48, (uint32_t)issn); wr64(info + 56, pb + (uint32_t)(iss - der));
        wr32(info + 80, (uint32_t)subn); wr64(info + 88, pb + (uint32_t)(sub - der));
    }
    return ctx;
}
static void cs_add(qwin *w, int s, uint32_t ctx)
{
    if (g_cs[s].n == g_cs[s].cap) { g_cs[s].cap = g_cs[s].cap ? g_cs[s].cap * 2 : 16; g_cs[s].ctx = realloc(g_cs[s].ctx, (size_t)g_cs[s].cap * sizeof(uint32_t)); }
    g_cs[s].ctx[g_cs[s].n++] = ctx;
}
static int b64v(int c) { return c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1; }
static int g_root = -1;
static int cs_root(qwin *w)
{
    const char *f = getenv("QRX_WIN_ROOT_CERTS");
    FILE *fp;
    char line[256];
    static uint8_t der[16384];
    size_t n = 0; int in = 0; uint32_t acc = 0; int bits = 0, count = 0;
    if (g_root >= 0) return g_root;
    g_root = cs_new(w, 0);
    if (g_root < 0) return -1;
    if (!f || !*f) f = getenv("SSL_CERT_FILE");
    if (!f || !*f) f = "/etc/ssl/certs/ca-certificates.crt";
    if (!(fp = fopen(f, "r"))) return g_root;
    while (fgets(line, sizeof line, fp)) {
        if (strstr(line, "-----BEGIN CERTIFICATE-----")) { in = 1; n = 0; acc = 0; bits = 0; continue; }
        if (strstr(line, "-----END CERTIFICATE-----")) { if (in && n) { cs_add(w, g_root, cert_ctx(w, der, (uint32_t)n, g_cs[g_root].h)); count++; } in = 0; continue; }
        if (in) { char *p; for (p = line; *p; p++) { int v = b64v((unsigned char)*p); if (v < 0) continue; acc = acc << 6 | (uint32_t)v; bits += 6; if (bits >= 8) { bits -= 8; if (n < sizeof der) der[n++] = (uint8_t)(acc >> bits); } } }
    }
    fclose(fp);
    if (w->verbose) qw_log(w, "certificate store ROOT: %d certificates from %s", count, f);
    return g_root;
}
/* all contexts of a store, collections through their members: the i-th one, or 0 */
static uint32_t cs_nth(int s, int i, int depth)
{
    int k;
    if (s < 0 || depth > 4) return 0;
    if (i < g_cs[s].n) return g_cs[s].ctx[i];
    i -= g_cs[s].n;
    for (k = 0; k < g_cs[s].nkid; k++) {
        int m = g_cs[s].kids[k], cnt = 0;
        uint32_t r = cs_nth(m, i, depth + 1);
        if (r) return r;
        while (cs_nth(m, cnt, depth + 1)) cnt++;
        i -= cnt;
    }
    return 0;
}
static int cs_pos(int s, uint32_t ctx) { int i; uint32_t c; for (i = 0; (c = cs_nth(s, i, 0)); i++) if (c == ctx) return i; return -1; }
static void wnarrow_cs(uint64_t p, char *o, int max) { wchar16 t[128]; int i; rdwstr(p, t, 128); for (i = 0; i < max - 1 && t[i]; i++) o[i] = (char)t[i]; o[i] = 0; }
static uint64_t cr_CertOpenStore(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t prov = A(0);
    int s;
    if (prov == 11 || prov == 2 || (prov > 0xFFFF && (rd32(prov) == 0x6c6c6f43u || rd32(prov) == 0x6f6d654du))) {   /* COLLECTION, MEMORY, "Coll.."/"Memo.." */
        s = cs_new(w, prov == 11 || (prov > 0xFFFF && rd32(prov) == 0x6c6c6f43u));
        return s < 0 ? 0 : g_cs[s].h;
    }
    if (prov == 9 || prov == 10 || prov == 12 || prov == 13 || prov == 14) {   /* SYSTEM_A/W, SYSTEM_REGISTRY_A/W, PHYSICAL_W */
        char n[64] = "";
        if (A(4)) { if (prov == 9 || prov == 12) rdstr(A(4), n, sizeof n); else wnarrow_cs(A(4), n, sizeof n); }
        if (!strcasecmp(n, "ROOT")) { s = cs_root(w); return s < 0 ? 0 : g_cs[s].h; }
        s = cs_new(w, 0);
        return s < 0 ? 0 : g_cs[s].h;
    }
    if (w->verbose) qw_log(w, "CertOpenStore: provider %llx is not supported", (unsigned long long)prov);
    w->last_error = 0x80092009u;                                       /* CRYPT_E_NO_MATCH */
    return 0;
}
static uint64_t cr_CertOpenSystemStoreW(qwin *w, x64cpu *c, uint64_t *a) { uint64_t b[5] = { 10, 0, 0, 0x10000, A(1) }; return cr_CertOpenStore(w, c, b); }
static uint64_t cr_CertOpenSystemStoreA(qwin *w, x64cpu *c, uint64_t *a) { uint64_t b[5] = { 9, 0, 0, 0x10000, A(1) }; return cr_CertOpenStore(w, c, b); }
static uint64_t cr_CertCloseStore(qwin *w, x64cpu *c, uint64_t *a) { return 1; }
static uint64_t cr_CertAddStoreToCollection(qwin *w, x64cpu *c, uint64_t *a)
{
    int s = cs_of(A(0)), m = cs_of(A(1)), k;
    if (s < 0 || m < 0 || g_cs[s].nkid >= 16) { w->last_error = 87; return 0; }
    for (k = 0; k < g_cs[s].nkid; k++) if (g_cs[s].kids[k] == m) return 1;   /* "ROOT" of the machine and of the user are one store here: once */
    if (m == s) return 1;
    g_cs[s].kids[g_cs[s].nkid++] = m;
    return 1;
}
static uint64_t cr_CertEnumCertificatesInStore(qwin *w, x64cpu *c, uint64_t *a)
{
    int s = cs_of(A(0)), i = A(1) ? cs_pos(s, (uint32_t)A(1)) + 1 : 0;
    uint32_t r = s < 0 || (A(1) && i == 0) ? 0 : cs_nth(s, i, 0);       /* a previous one not in the store: the end */
    if (!r) w->last_error = 0x80092004u;                               /* CRYPT_E_NOT_FOUND */
    return r;
}
/* CertFindCertificateInStore(store, encoding, flags, type, para, previous) */
static uint64_t cr_CertFindCertificateInStore(qwin *w, x64cpu *c, uint64_t *a)
{
    int s = cs_of(A(0)), i = A(5) ? cs_pos(s, (uint32_t)A(5)) + 1 : 0;
    uint32_t type = (uint32_t)A(3), ctx;
    uint8_t want[64]; uint32_t wn = 0;                                   /* the blob's length; want: its first 64 bytes */
    if (s < 0 || (A(5) && i == 0)) { w->last_error = 0x80092004u; return 0; }
    if (A(4) && type != 0 && type != 0xD0000u) { wn = rd32(A(4)); x64_read_mem(c, rd64(A(4) + 8), want, wn < sizeof want ? wn : (uint32_t)sizeof want); }
    for (; (ctx = cs_nth(s, i, 0)); i++) {
        uint32_t n = rd32(ctx + 16), info = (uint32_t)rd64(ctx + 24);
        uint8_t h[32], *der;
        int hit = 0;
        switch (type) {
        case 0: hit = 1; break;                                         /* CERT_FIND_ANY */
        case 0x10000u: case 0x150000u: case 0x210000u:                  /* SHA1_HASH, SHA256_HASH (a hash of 20 or 32 bytes) */
            if (!(der = malloc(n))) break;
            x64_read_mem(c, rd64(ctx + 8), der, n);
            if (wn == 20) { ac_sha1(der, n, h); hit = !memcmp(h, want, 20); }
            else { ac_sha256(der, n, h); hit = wn == 32 && !memcmp(h, want, 32); }
            free(der);
            break;
        case 0x20007u: case 0x20004u: {                                 /* SUBJECT_NAME, ISSUER_NAME */
            uint32_t off = type == 0x20007u ? 80 : 48, ln = rd32(info + off);
            uint8_t nm[64];
            if (ln != wn) break;
            x64_read_mem(c, rd64(info + off + 8), nm, ln < sizeof nm ? ln : (uint32_t)sizeof nm);
            if (ln <= sizeof nm) hit = !memcmp(nm, want, ln);
            else {                                                       /* long names: compare in pieces */
                uint8_t *x = malloc(ln), *y = malloc(ln);
                if (x && y) { x64_read_mem(c, rd64(info + off + 8), x, ln); x64_read_mem(c, rd64(A(4) + 8), y, ln); hit = !memcmp(x, y, ln); }
                free(x); free(y);
            }
            break; }
        case 0xD0000u: {                                                /* EXISTING: the same encoding */
            uint32_t on = rd32(A(4) + 16);
            if (on == n) { uint8_t *x = malloc(n), *y = malloc(n); if (x && y) { x64_read_mem(c, rd64(ctx + 8), x, n); x64_read_mem(c, rd64(A(4) + 8), y, n); hit = !memcmp(x, y, n); } free(x); free(y); }
            break; }
        default:
            if (w->verbose) { static int warned; if (!warned++) qw_log(w, "CertFindCertificateInStore: search type %x is not supported", type); }
            w->last_error = 0x80092004u;
            return 0;
        }
        if (hit) return ctx;
    }
    w->last_error = 0x80092004u;
    return 0;
}
static uint64_t cr_CertDuplicateCertificateContext(qwin *w, x64cpu *c, uint64_t *a) { return A(0); }
/* CertAddEncodedCertificateToStore(store, encoding, der, n, disposition, *out) */
static uint64_t cr_CertAddEncodedCertificateToStore(qwin *w, x64cpu *c, uint64_t *a)
{
    int s = cs_of(A(0));
    uint32_t n = (uint32_t)A(3), ctx;
    uint8_t *der;
    if (!(der = malloc(n ? n : 1))) return 0;
    x64_read_mem(c, A(2), der, n);
    ctx = cert_ctx(w, der, n, s < 0 ? 0 : g_cs[s].h);
    free(der);
    if (s >= 0) cs_add(w, s, ctx);
    if (A(5)) wr64(A(5), ctx);
    return 1;
}
/* CertAddCertificateContextToStore(store, ctx, disposition, *out) */
static uint64_t cr_CertAddCertificateContextToStore(qwin *w, x64cpu *c, uint64_t *a)
{
    uint64_t b[6] = { A(0), 1, rd64(A(1) + 8), rd32(A(1) + 16), A(2), A(3) };
    return cr_CertAddEncodedCertificateToStore(w, c, b);
}
static uint64_t cr_CertCreateCertificateContext(qwin *w, x64cpu *c, uint64_t *a)
{
    uint32_t n = (uint32_t)A(2), ctx;
    uint8_t *der = malloc(n ? n : 1);
    if (!der) return 0;
    x64_read_mem(c, A(1), der, n);
    ctx = cert_ctx(w, der, n, 0);
    free(der);
    return ctx;
}
/* CertGetEnhancedKeyUsage(ctx, flags, usage, *size): no usage restriction is set on a certificate, which
   Windows reports as TRUE, an empty CERT_ENHKEY_USAGE { u32 count; char **ids } and CRYPT_E_NOT_FOUND: all uses */
static uint64_t cr_CertGetEnhancedKeyUsage(qwin *w, x64cpu *c, uint64_t *a)
{
    if (!A(3)) { w->last_error = 87; return 0; }
    if (A(2)) {
        if (rd32(A(3)) < 16) { wr32(A(3), 16); w->last_error = 234; return 0; }
        wr64(A(2), 0); wr64(A(2) + 8, 0);
    }
    wr32(A(3), 16);
    w->last_error = 0x80092004u;
    return 1;
}
static uint64_t cr_CertControlStore(qwin *w, x64cpu *c, uint64_t *a) { return 1; }
