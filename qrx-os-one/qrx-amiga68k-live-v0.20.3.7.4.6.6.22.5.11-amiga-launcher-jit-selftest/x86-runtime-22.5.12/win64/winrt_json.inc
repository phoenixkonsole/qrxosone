/* QRX OS One - qrx-win64: Windows.Data.Json (WinRT) for 64-bit programs, included by qrx_win64.c.
 *
 * JsonObject, JsonArray and JsonValue are host-side JSON nodes (UTF-16 strings, as WinRT has them).
 * A program sees them through small guest objects { vtable, node, refs } with 8-byte vtables of
 * bridge stubs, one per interface ("tear-offs"): IJsonValue, IJsonObject(WithDefaultValues),
 * IMap/IIterable/IIterator/IKeyValuePair, IJsonArray, IVector/IVectorView/IIterable/IIterator,
 * IStringable, and the activation factories with their statics. QueryInterface goes by IID;
 * the IIDs of the parameterised interfaces are the ones WinRT derives (SHA-1, version 5). */

/* ---- host JSON */
enum { JN_NULL, JN_BOOL, JN_NUM, JN_STR, JN_ARR, JN_OBJ };
typedef struct jnode {
    int type, b;
    double num;
    uint16_t *s; int slen;                    /* string (UTF-16) */
    struct jnode **item; uint16_t **key; int *klen; int n, cap;   /* array items / object members */
} jnode;
static jnode *jn_new(int type) { jnode *j = (jnode *)calloc(1, sizeof *j); if (j) j->type = type; return j; }
static uint16_t *u16dup(const uint16_t *s, int n) { uint16_t *d = (uint16_t *)malloc(sizeof(uint16_t) * (size_t)(n + 1)); if (d) { memcpy(d, s, sizeof(uint16_t) * (size_t)n); d[n] = 0; } return d; }
static int jn_find(const jnode *o, const uint16_t *k, int kn) { int i; for (i = 0; i < o->n; i++) if (o->klen[i] == kn && !memcmp(o->key[i], k, sizeof(uint16_t) * (size_t)kn)) return i; return -1; }
static void jn_grow(jnode *j) { if (j->n < j->cap) return; j->cap = j->cap ? j->cap * 2 : 8; j->item = (jnode **)realloc(j->item, sizeof(jnode *) * (size_t)j->cap); if (j->type == JN_OBJ) { j->key = (uint16_t **)realloc(j->key, sizeof(uint16_t *) * (size_t)j->cap); j->klen = (int *)realloc(j->klen, sizeof(int) * (size_t)j->cap); } }
static void jn_set(jnode *o, const uint16_t *k, int kn, jnode *v)
{
    int i = jn_find(o, k, kn);
    if (i >= 0) { o->item[i] = v; return; }
    jn_grow(o);
    o->key[o->n] = u16dup(k, kn); o->klen[o->n] = kn; o->item[o->n++] = v;
}
static void jn_remove(jnode *j, int i)
{
    if (i < 0 || i >= j->n) return;
    memmove(j->item + i, j->item + i + 1, sizeof(jnode *) * (size_t)(j->n - i - 1));
    if (j->type == JN_OBJ) { free(j->key[i]); memmove(j->key + i, j->key + i + 1, sizeof(uint16_t *) * (size_t)(j->n - i - 1)); memmove(j->klen + i, j->klen + i + 1, sizeof(int) * (size_t)(j->n - i - 1)); }
    j->n--;
}
static jnode *jn_copy(const jnode *j)                 /* JsonValue.Parse etc. hand out their own trees */
{
    jnode *c = jn_new(j->type); int i;
    if (!c) return NULL;
    c->b = j->b; c->num = j->num;
    if (j->s) { c->s = u16dup(j->s, j->slen); c->slen = j->slen; }
    for (i = 0; i < j->n; i++) { jn_grow(c); if (j->type == JN_OBJ) { c->key[i] = u16dup(j->key[i], j->klen[i]); c->klen[i] = j->klen[i]; } c->item[i] = jn_copy(j->item[i]); c->n++; }
    return c;
}
/* parse UTF-16 JSON; NULL on error */
typedef struct { const uint16_t *p; int n, i; } jparse;
static void jp_ws(jparse *q) { while (q->i < q->n && (q->p[q->i] == ' ' || q->p[q->i] == '\t' || q->p[q->i] == '\n' || q->p[q->i] == '\r')) q->i++; }
static int jp_str(jparse *q, uint16_t **out, int *len)
{
    uint16_t *b; int n = 0, cap = 16;
    if (q->i >= q->n || q->p[q->i] != '"') return 0;
    q->i++;
    b = (uint16_t *)malloc(sizeof(uint16_t) * (size_t)cap);
    while (q->i < q->n && q->p[q->i] != '"') {
        uint16_t ch = q->p[q->i++];
        if (ch == '\\' && q->i < q->n) {
            uint16_t e = q->p[q->i++];
            switch (e) {
            case 'n': ch = '\n'; break; case 't': ch = '\t'; break; case 'r': ch = '\r'; break; case 'b': ch = '\b'; break; case 'f': ch = '\f'; break;
            case 'u': { int k; ch = 0; for (k = 0; k < 4 && q->i < q->n; k++) { uint16_t h = q->p[q->i++]; ch = (uint16_t)(ch * 16 + (h <= '9' ? h - '0' : (h | 32) - 'a' + 10)); } break; }
            default: ch = e;
            }
        }
        if (n + 1 >= cap) { cap *= 2; b = (uint16_t *)realloc(b, sizeof(uint16_t) * (size_t)cap); }
        b[n++] = ch;
    }
    if (q->i >= q->n) { free(b); return 0; }
    q->i++;
    b[n] = 0; *out = b; *len = n;
    return 1;
}
static jnode *jp_value(jparse *q, int depth)
{
    jnode *j;
    jp_ws(q);
    if (q->i >= q->n || depth > 200) return NULL;
    switch (q->p[q->i]) {
    case '{':
        j = jn_new(JN_OBJ); q->i++; jp_ws(q);
        if (q->i < q->n && q->p[q->i] == '}') { q->i++; return j; }
        for (;;) {
            uint16_t *k; int kn; jnode *v;
            jp_ws(q);
            if (!jp_str(q, &k, &kn)) return NULL;
            jp_ws(q);
            if (q->i >= q->n || q->p[q->i] != ':') return NULL;
            q->i++;
            if (!(v = jp_value(q, depth + 1))) return NULL;
            jn_set(j, k, kn, v); free(k);
            jp_ws(q);
            if (q->i < q->n && q->p[q->i] == ',') { q->i++; continue; }
            if (q->i < q->n && q->p[q->i] == '}') { q->i++; return j; }
            return NULL;
        }
    case '[':
        j = jn_new(JN_ARR); q->i++; jp_ws(q);
        if (q->i < q->n && q->p[q->i] == ']') { q->i++; return j; }
        for (;;) {
            jnode *v = jp_value(q, depth + 1);
            if (!v) return NULL;
            jn_grow(j); j->item[j->n++] = v;
            jp_ws(q);
            if (q->i < q->n && q->p[q->i] == ',') { q->i++; continue; }
            if (q->i < q->n && q->p[q->i] == ']') { q->i++; return j; }
            return NULL;
        }
    case '"': j = jn_new(JN_STR); if (!jp_str(q, &j->s, &j->slen)) return NULL; return j;
    case 't': if (q->n - q->i >= 4) { q->i += 4; j = jn_new(JN_BOOL); j->b = 1; return j; } return NULL;
    case 'f': if (q->n - q->i >= 5) { q->i += 5; j = jn_new(JN_BOOL); return j; } return NULL;
    case 'n': if (q->n - q->i >= 4) { q->i += 4; return jn_new(JN_NULL); } return NULL;
    default: {
        char num[64]; int k = 0;
        while (q->i < q->n && k < 63 && strchr("+-0123456789.eE", (int)(q->p[q->i] & 0x7F)) && q->p[q->i] < 128) num[k++] = (char)q->p[q->i++];
        num[k] = 0;
        if (!k) return NULL;
        j = jn_new(JN_NUM); j->num = strtod(num, NULL);
        return j;
    }
    }
}
static jnode *jn_parse(const uint16_t *s, int n) { jparse q = { s, n, 0 }; jnode *j = jp_value(&q, 0); if (!j) return NULL; jp_ws(&q); return q.i == q.n ? j : NULL; }
/* text */
typedef struct { uint16_t *b; int n, cap; } u16buf;
static void ub_put(u16buf *u, uint16_t c) { if (u->n + 1 >= u->cap) { u->cap = u->cap ? u->cap * 2 : 64; u->b = (uint16_t *)realloc(u->b, sizeof(uint16_t) * (size_t)u->cap); } u->b[u->n++] = c; }
static void ub_ascii(u16buf *u, const char *s) { while (*s) ub_put(u, (uint8_t)*s++); }
static void ub_qstr(u16buf *u, const uint16_t *s, int n)
{
    int i;
    ub_put(u, '"');
    for (i = 0; i < n; i++) {
        uint16_t c = s[i];
        if (c == '"' || c == '\\') { ub_put(u, '\\'); ub_put(u, c); }
        else if (c == '\n') ub_ascii(u, "\\n"); else if (c == '\r') ub_ascii(u, "\\r"); else if (c == '\t') ub_ascii(u, "\\t");
        else if (c < 0x20) { char t[8]; snprintf(t, sizeof t, "\\u%04X", c); ub_ascii(u, t); }
        else ub_put(u, c);
    }
    ub_put(u, '"');
}
static void jn_text(u16buf *u, const jnode *j)
{
    int i;
    switch (j->type) {
    case JN_NULL: ub_ascii(u, "null"); break;
    case JN_BOOL: ub_ascii(u, j->b ? "true" : "false"); break;
    case JN_NUM: { char t[40]; if (j->num == (double)(long long)j->num && j->num < 1e15 && j->num > -1e15) snprintf(t, sizeof t, "%lld", (long long)j->num); else snprintf(t, sizeof t, "%.17g", j->num); ub_ascii(u, t); break; }
    case JN_STR: ub_qstr(u, j->s, j->slen); break;
    case JN_ARR: ub_put(u, '['); for (i = 0; i < j->n; i++) { if (i) ub_put(u, ','); jn_text(u, j->item[i]); } ub_put(u, ']'); break;
    case JN_OBJ: ub_put(u, '{'); for (i = 0; i < j->n; i++) { if (i) ub_put(u, ','); ub_qstr(u, j->key[i], j->klen[i]); ub_put(u, ':'); jn_text(u, j->item[i]); } ub_put(u, '}'); break;
    }
}

/* ---- HSTRINGs <-> UTF-16 */
static uint16_t *hs_get(uint64_t h, int *n)
{
    uint64_t p; uint32_t len, i; uint16_t *b;
    if (!h) { *n = 0; b = (uint16_t *)calloc(1, 2); return b; }
    p = rd64(h + 16); len = rd32(h + 4);
    b = (uint16_t *)malloc(sizeof(uint16_t) * (size_t)(len + 1));
    for (i = 0; i < len; i++) b[i] = (uint16_t)(rd32(p + i * 2u) & 0xFFFF);
    b[len] = 0; *n = (int)len;
    return b;
}
static uint64_t hs_new(qwin *w, x64cpu *c, const uint16_t *s, int n)
{
    uint32_t buf, cell, i;
    uint64_t b[3];
    if (!n) return 0;
    buf = tmp32(w, (uint32_t)n * 2u + 2u); cell = tmp32(w, 8);
    for (i = 0; i < (uint32_t)n; i++) x64_write_mem(c, buf + i * 2u, (const uint8_t[2]){ (uint8_t)s[i], (uint8_t)(s[i] >> 8) }, 2);
    b[0] = buf; b[1] = (uint64_t)n; b[2] = cell;
    r_WindowsCreateString(w, c, b);
    {   uint64_t h = rd64(cell); tfree(w, buf); tfree(w, cell); return h; }
}

/* ---- tear-offs */
enum { JI_VAL, JI_OBJ, JI_OBJD, JI_MAP, JI_MAPVIEW, JI_ITER_KVP, JI_ITOR_KVP, JI_KVP, JI_ARR, JI_VEC, JI_VECVIEW, JI_ITER_V, JI_ITOR_V,
       JI_STR, JI_FACT_OBJ, JI_FACT_ARR, JI_FACT_VAL, JI_OSTAT, JI_ASTAT, JI_VSTAT, JI_VSTAT2, JI_N };
#define JN_MAXNODES 65536
static jnode *g_jn[JN_MAXNODES]; static int g_njn = 1;
static uint64_t g_jvt[JI_N];
static int jn_id(jnode *j) { int i; for (i = 1; i < g_njn; i++) if (g_jn[i] == j) return i; if (g_njn >= JN_MAXNODES) return 0; g_jn[g_njn] = j; return g_njn++; }
static void json_vtables(qwin *w);
/* a tear-off: { vtable, node id, refs, iterator position } */
static uint64_t jt_new(qwin *w, int kind, jnode *j, uint64_t extra)
{
    uint32_t o;
    json_vtables(w);
    o = tmp32(w, 32);
    wr64(o, g_jvt[kind]); wr64(o + 8, (uint64_t)(uint32_t)jn_id(j) | ((uint64_t)kind << 32)); wr64(o + 16, 1); wr64(o + 24, extra);
    return o;
}
static jnode *jt_node(uint64_t t) { uint32_t id = t ? (uint32_t)rd64(t + 8) : 0; return id && id < (uint32_t)g_njn ? g_jn[id] : NULL; }
static int jt_kind(uint64_t t) { return (int)(rd64(t + 8) >> 32); }
static jnode *value_of(uint64_t t) { return t ? jt_node(t) : NULL; }   /* any of our tear-offs passed in as a value */

/* GUIDs as Windows lays them out */
static void guid_bytes(const char *s, uint8_t g[16])
{
    unsigned a, b, c2, d[8];
    sscanf(s, "%8x-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x", &a, &b, &c2, &d[0], &d[1], &d[2], &d[3], &d[4], &d[5], &d[6], &d[7]);
    g[0] = (uint8_t)a; g[1] = (uint8_t)(a >> 8); g[2] = (uint8_t)(a >> 16); g[3] = (uint8_t)(a >> 24);
    g[4] = (uint8_t)b; g[5] = (uint8_t)(b >> 8); g[6] = (uint8_t)c2; g[7] = (uint8_t)(c2 >> 8);
    { int i; for (i = 0; i < 8; i++) g[8 + i] = (uint8_t)d[i]; }
}
static const struct { const char *iid; int kind; } g_jiid[] = {
    { "a3219ecb-f0b3-4dcd-beee-19d48cd3ed1e", JI_VAL }, { "064e24dd-29c2-4f83-9ac1-9ee11578beb3", JI_OBJ },
    { "d960d2a2-b7f0-4f00-8e44-d82cf415ea13", JI_OBJD }, { "c9d9a725-786b-5113-b4b7-9b61764c220b", JI_MAP },
    { "eecd690c-1ff3-529f-923f-9b1c31fd3d0f", JI_MAPVIEW }, { "dfabb6e1-0411-5a8f-aa87-354e7110f099", JI_ITER_KVP },
    { "f948eac5-33eb-50f5-b5af-e7cecf0e4501", JI_ITOR_KVP }, { "4deecc89-b0b8-5ee8-a51d-1c25ad9a5b01", JI_KVP },
    { "08c1ddb6-0cbd-4a9a-b5d3-2f852dc37e81", JI_ARR }, { "d44662bc-dce3-59a8-9272-4b210f33908b", JI_VEC },
    { "cffabb0f-6bc4-5ff6-9b9e-7a9df6c687c8", JI_VECVIEW }, { "cb0492b6-4113-55cf-b2c5-99eb428ba493", JI_ITER_V },
    { "189eb512-5a20-5ec6-9866-60af96f0d23b", JI_ITOR_V }, { "96369f54-8eb6-48f0-abce-c1b211e627c3", JI_STR },
    { "2289f159-54de-45d8-abcc-22603fa066a0", JI_OSTAT }, { "db1434a9-e164-499f-93e2-8a8f49bb90ba", JI_ASTAT },
    { "5f6b544a-2f53-48e1-91a3-f78b50a6345c", JI_VSTAT }, { "1d9ecbe4-3fe8-4335-8392-93d8e36865f0", JI_VSTAT2 },
    { "00000035-0000-0000-c000-000000000046", -2 },                                       /* IActivationFactory: the factory itself */
    { "00000000-0000-0000-c000-000000000046", -1 }, { "af86e2e0-b12d-4c6a-9c5a-d7aa65101e90", -1 },   /* IUnknown, IInspectable: itself */
    { "94ea2b94-e9cc-49e0-c0ff-ee64ca8f5b90", -1 },                                       /* IAgileObject */
};
static int kind_ok(int kind, const jnode *j)                     /* which interfaces a node has */
{
    switch (kind) {
    case JI_VAL: case JI_STR: return j != NULL;
    case JI_OBJ: case JI_OBJD: case JI_MAP: case JI_MAPVIEW: case JI_ITER_KVP: return j && j->type == JN_OBJ;
    case JI_ARR: case JI_VEC: case JI_VECVIEW: case JI_ITER_V: return j && j->type == JN_ARR;
    default: return 0;
    }
}
static uint64_t j_QueryInterface(qwin *w, x64cpu *c, uint64_t *a)
{
    uint8_t g[16], k[16];
    int i, me = jt_kind(A(0));
    jnode *j = jt_node(A(0));
    x64_read_mem(c, A(1), g, 16);
    for (i = 0; i < (int)(sizeof g_jiid / sizeof g_jiid[0]); i++) {
        guid_bytes(g_jiid[i].iid, k);
        if (memcmp(g, k, 16)) continue;
        if (g_jiid[i].kind == -1 || (g_jiid[i].kind == -2 && me >= JI_FACT_OBJ && me <= JI_FACT_VAL) || g_jiid[i].kind == me) { wr64(A(0) + 16, rd64(A(0) + 16) + 1); wr64(A(2), A(0)); return 0; }
        if (g_jiid[i].kind >= 0) {
            int kd = g_jiid[i].kind;
            if (me == JI_FACT_OBJ && kd == JI_OSTAT) { wr64(A(2), jt_new(w, JI_OSTAT, NULL, 0)); return 0; }
            if (me == JI_FACT_ARR && kd == JI_ASTAT) { wr64(A(2), jt_new(w, JI_ASTAT, NULL, 0)); return 0; }
            if (me == JI_FACT_VAL && (kd == JI_VSTAT || kd == JI_VSTAT2)) { wr64(A(2), jt_new(w, kd, NULL, 0)); return 0; }
            if (me < JI_STR && me != JI_KVP && me != JI_ITOR_KVP && me != JI_ITOR_V && kind_ok(kd, j)) { wr64(A(2), jt_new(w, kd, j, 0)); return 0; }
        }
        break;
    }
    {   char t[48]; snprintf(t, sizeof t, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", g[3], g[2], g[1], g[0], g[5], g[4], g[7], g[6], g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
        if (w->verbose) qw_log(w, "Windows.Data.Json: no interface %s on a %d", t, me); }
    wr64(A(2), 0);
    return 0x80004002ull;                                         /* E_NOINTERFACE */
}
static uint64_t j_AddRef(qwin *w, x64cpu *c, uint64_t *a) { uint64_t n = rd64(A(0) + 16) + 1; wr64(A(0) + 16, n); return n; }
static uint64_t j_Release(qwin *w, x64cpu *c, uint64_t *a) { uint64_t n = rd64(A(0) + 16); if (n) n--; wr64(A(0) + 16, n); return n; }
static uint64_t j_GetRuntimeClassName(qwin *w, x64cpu *c, uint64_t *a)
{
    jnode *j = jt_node(A(0));
    const char *n = !j ? "Windows.Data.Json.JsonValue" : j->type == JN_OBJ ? "Windows.Data.Json.JsonObject" : j->type == JN_ARR ? "Windows.Data.Json.JsonArray" : "Windows.Data.Json.JsonValue";
    uint16_t u[40]; int i;
    for (i = 0; n[i]; i++) u[i] = (uint8_t)n[i];
    wr64(A(1), hs_new(w, c, u, i));
    return 0;
}
#define E_ILLEGAL 0x8000000Eull
#define E_NOTFOUND 0x83750009ull                                   /* WEB_E_JSON_VALUE_NOT_FOUND */
#define E_BADJSON 0x83750007ull                                    /* WEB_E_INVALID_JSON_STRING */
static void put_bool(x64cpu *c, uint64_t p, int v) { uint8_t b = (uint8_t)(v != 0); x64_write_mem(c, p, &b, 1); }
static double xmm_double(x64cpu *c, int i) { double d; memcpy(&d, c->xmm[i], 8); return d; }
static void put_double(x64cpu *c, uint64_t p, double d) { uint64_t v; memcpy(&v, &d, 8); wr64(p, v); }
/* IJsonValue */
static uint64_t jv_get_ValueType(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); wr32(A(1), j ? (uint32_t)j->type : 0); return 0; }
static uint64_t jv_Stringify(qwin *w, x64cpu *c, uint64_t *a) { u16buf u = { 0 }; jnode *j = jt_node(A(0)); if (j) jn_text(&u, j); wr64(A(1), hs_new(w, c, u.b, u.n)); free(u.b); return 0; }
static uint64_t jv_GetString(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); if (!j || j->type != JN_STR) return E_ILLEGAL; wr64(A(1), hs_new(w, c, j->s, j->slen)); return 0; }
static uint64_t jv_GetNumber(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); if (!j || j->type != JN_NUM) return E_ILLEGAL; put_double(c, A(1), j->num); return 0; }
static uint64_t jv_GetBoolean(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); if (!j || j->type != JN_BOOL) return E_ILLEGAL; put_bool(c, A(1), j->b); return 0; }
static uint64_t jv_GetArray(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); if (!j || j->type != JN_ARR) return E_ILLEGAL; wr64(A(1), jt_new(w, JI_ARR, j, 0)); return 0; }
static uint64_t jv_GetObject(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); if (!j || j->type != JN_OBJ) return E_ILLEGAL; wr64(A(1), jt_new(w, JI_OBJ, j, 0)); return 0; }
/* IJsonObject */
static jnode *named(uint64_t obj, uint64_t name)
{
    jnode *o = jt_node(obj); uint16_t *k; int kn, i;
    if (!o || o->type != JN_OBJ) return NULL;
    k = hs_get(name, &kn); i = jn_find(o, k, kn); free(k);
    return i >= 0 ? o->item[i] : NULL;
}
static uint64_t jo_GetNamedValue(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = named(A(0), A(1)); if (!v) { wr64(A(2), 0); return E_NOTFOUND; } wr64(A(2), jt_new(w, JI_VAL, v, 0)); return 0; }
static uint64_t jo_SetNamedValue(qwin *w, x64cpu *c, uint64_t *a)
{
    jnode *o = jt_node(A(0)), *v = value_of(A(2)); uint16_t *k; int kn;
    if (!o || o->type != JN_OBJ) return E_ILLEGAL;
    k = hs_get(A(1), &kn); jn_set(o, k, kn, v ? v : jn_new(JN_NULL)); free(k);
    return 0;
}
static uint64_t jo_GetNamedObject(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = named(A(0), A(1)); if (!v) return E_NOTFOUND; if (v->type != JN_OBJ) return E_ILLEGAL; wr64(A(2), jt_new(w, JI_OBJ, v, 0)); return 0; }
static uint64_t jo_GetNamedArray(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = named(A(0), A(1)); if (!v) return E_NOTFOUND; if (v->type != JN_ARR) return E_ILLEGAL; wr64(A(2), jt_new(w, JI_ARR, v, 0)); return 0; }
static uint64_t jo_GetNamedString(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = named(A(0), A(1)); if (!v) return E_NOTFOUND; if (v->type != JN_STR) return E_ILLEGAL; wr64(A(2), hs_new(w, c, v->s, v->slen)); return 0; }
static uint64_t jo_GetNamedNumber(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = named(A(0), A(1)); if (!v) return E_NOTFOUND; if (v->type != JN_NUM) return E_ILLEGAL; put_double(c, A(2), v->num); return 0; }
static uint64_t jo_GetNamedBoolean(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = named(A(0), A(1)); if (!v) return E_NOTFOUND; if (v->type != JN_BOOL) return E_ILLEGAL; put_bool(c, A(2), v->b); return 0; }
/* IJsonObjectWithDefaultValues: the default when missing */
static uint64_t jd_GetNamedValue(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = named(A(0), A(1)); if (!v) { if (A(2)) j_AddRef(w, c, &a[2]); wr64(A(3), A(2)); return 0; } wr64(A(3), jt_new(w, JI_VAL, v, 0)); return 0; }
static uint64_t jd_GetNamedObject(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = named(A(0), A(1)); if (!v) { wr64(A(3), A(2)); return 0; } if (v->type != JN_OBJ) return E_ILLEGAL; wr64(A(3), jt_new(w, JI_OBJ, v, 0)); return 0; }
static uint64_t jd_GetNamedString(qwin *w, x64cpu *c, uint64_t *a)
{
    jnode *v = named(A(0), A(1));
    if (!v) { uint64_t b[2] = { A(2), A(3) }; if (A(2)) return r_WindowsDuplicateString(w, c, b); wr64(A(3), 0); return 0; }
    if (v->type != JN_STR) return E_ILLEGAL;
    wr64(A(3), hs_new(w, c, v->s, v->slen));
    return 0;
}
static uint64_t jd_GetNamedArray(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = named(A(0), A(1)); if (!v) { wr64(A(3), A(2)); return 0; } if (v->type != JN_ARR) return E_ILLEGAL; wr64(A(3), jt_new(w, JI_ARR, v, 0)); return 0; }
static uint64_t jd_GetNamedNumber(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = named(A(0), A(1)); if (!v) { put_double(c, A(3), xmm_double(c, 2)); return 0; } if (v->type != JN_NUM) return E_ILLEGAL; put_double(c, A(3), v->num); return 0; }
static uint64_t jd_GetNamedBoolean(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = named(A(0), A(1)); if (!v) { put_bool(c, A(3), (int)(A(2) & 0xFF)); return 0; } if (v->type != JN_BOOL) return E_ILLEGAL; put_bool(c, A(3), v->b); return 0; }
/* IMap<String, IJsonValue> / IMapView / IIterable / IIterator / IKeyValuePair */
static uint64_t jm_Lookup(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = named(A(0), A(1)); if (!v) { wr64(A(2), 0); return 0x8000000Bull; } wr64(A(2), jt_new(w, JI_VAL, v, 0)); return 0; }   /* E_BOUNDS */
static uint64_t jm_get_Size(qwin *w, x64cpu *c, uint64_t *a) { jnode *o = jt_node(A(0)); wr32(A(1), o ? (uint32_t)o->n : 0); return 0; }
static uint64_t jm_HasKey(qwin *w, x64cpu *c, uint64_t *a) { put_bool(c, A(2), named(A(0), A(1)) != NULL); return 0; }
static uint64_t jm_GetView(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), jt_new(w, JI_MAPVIEW, jt_node(A(0)), 0)); return 0; }
static uint64_t jm_Insert(qwin *w, x64cpu *c, uint64_t *a) { int had = named(A(0), A(1)) != NULL; uint64_t r = jo_SetNamedValue(w, c, a); if (A(3)) put_bool(c, A(3), had); return r; }
static uint64_t jm_Remove(qwin *w, x64cpu *c, uint64_t *a) { jnode *o = jt_node(A(0)); uint16_t *k; int kn; if (!o) return E_ILLEGAL; k = hs_get(A(1), &kn); jn_remove(o, jn_find(o, k, kn)); free(k); return 0; }
static uint64_t jm_Clear(qwin *w, x64cpu *c, uint64_t *a) { jnode *o = jt_node(A(0)); if (o) while (o->n) jn_remove(o, o->n - 1); return 0; }
static uint64_t jm_Split(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), 0); wr64(A(2), 0); return 0; }
static uint64_t ji_First_kvp(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), jt_new(w, JI_ITOR_KVP, jt_node(A(0)), 0)); return 0; }
static uint64_t ji_First_v(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), jt_new(w, JI_ITOR_V, jt_node(A(0)), 0)); return 0; }
static uint64_t jit_get_HasCurrent(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); put_bool(c, A(1), j && rd64(A(0) + 24) < (uint64_t)j->n); return 0; }
static uint64_t jit_MoveNext(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); uint64_t p = rd64(A(0) + 24) + 1; wr64(A(0) + 24, p); put_bool(c, A(1), j && p < (uint64_t)j->n); return 0; }
static uint64_t jit_get_Current_kvp(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); uint64_t p = rd64(A(0) + 24); if (!j || p >= (uint64_t)j->n) return 0x8000000Bull; wr64(A(1), jt_new(w, JI_KVP, j, p)); return 0; }
static uint64_t jit_get_Current_v(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); uint64_t p = rd64(A(0) + 24); if (!j || p >= (uint64_t)j->n) return 0x8000000Bull; wr64(A(1), jt_new(w, JI_VAL, j->item[p], 0)); return 0; }
static uint64_t jit_GetMany_v(qwin *w, x64cpu *c, uint64_t *a)
{
    jnode *j = jt_node(A(0)); uint64_t p = rd64(A(0) + 24); uint32_t k = 0;
    while (j && p < (uint64_t)j->n && k < (uint32_t)A(1)) { wr64(A(2) + k * 8u, jt_new(w, JI_VAL, j->item[p], 0)); k++; p++; }
    wr64(A(0) + 24, p); wr32(A(3), k);
    return 0;
}
static uint64_t jit_GetMany_kvp(qwin *w, x64cpu *c, uint64_t *a)
{
    jnode *j = jt_node(A(0)); uint64_t p = rd64(A(0) + 24); uint32_t k = 0;
    while (j && p < (uint64_t)j->n && k < (uint32_t)A(1)) { wr64(A(2) + k * 8u, jt_new(w, JI_KVP, j, p)); k++; p++; }
    wr64(A(0) + 24, p); wr32(A(3), k);
    return 0;
}
static uint64_t jkv_get_Key(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); uint64_t p = rd64(A(0) + 24); wr64(A(1), j ? hs_new(w, c, j->key[p], j->klen[p]) : 0); return 0; }
static uint64_t jkv_get_Value(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); uint64_t p = rd64(A(0) + 24); wr64(A(1), j ? jt_new(w, JI_VAL, j->item[p], 0) : 0); return 0; }
/* IJsonArray / IVector<IJsonValue> / IVectorView */
static jnode *at(uint64_t t, uint64_t i) { jnode *j = jt_node(t); return j && j->type == JN_ARR && i < (uint64_t)j->n ? j->item[i] : NULL; }
static uint64_t ja_GetObjectAt(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = at(A(0), (uint32_t)A(1)); if (!v) return 0x8000000Bull; if (v->type != JN_OBJ) return E_ILLEGAL; wr64(A(2), jt_new(w, JI_OBJ, v, 0)); return 0; }
static uint64_t ja_GetArrayAt(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = at(A(0), (uint32_t)A(1)); if (!v) return 0x8000000Bull; if (v->type != JN_ARR) return E_ILLEGAL; wr64(A(2), jt_new(w, JI_ARR, v, 0)); return 0; }
static uint64_t ja_GetStringAt(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = at(A(0), (uint32_t)A(1)); if (!v) return 0x8000000Bull; if (v->type != JN_STR) return E_ILLEGAL; wr64(A(2), hs_new(w, c, v->s, v->slen)); return 0; }
static uint64_t ja_GetNumberAt(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = at(A(0), (uint32_t)A(1)); if (!v) return 0x8000000Bull; if (v->type != JN_NUM) return E_ILLEGAL; put_double(c, A(2), v->num); return 0; }
static uint64_t ja_GetBooleanAt(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = at(A(0), (uint32_t)A(1)); if (!v) return 0x8000000Bull; if (v->type != JN_BOOL) return E_ILLEGAL; put_bool(c, A(2), v->b); return 0; }
static uint64_t jvec_GetAt(qwin *w, x64cpu *c, uint64_t *a) { jnode *v = at(A(0), (uint32_t)A(1)); if (!v) { wr64(A(2), 0); return 0x8000000Bull; } wr64(A(2), jt_new(w, JI_VAL, v, 0)); return 0; }
static uint64_t jvec_get_Size(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); wr32(A(1), j ? (uint32_t)j->n : 0); return 0; }
static uint64_t jvec_GetView(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), jt_new(w, JI_VECVIEW, jt_node(A(0)), 0)); return 0; }
static uint64_t jvec_IndexOf(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)), *v = value_of(A(1)); int i; for (i = 0; j && i < j->n; i++) if (j->item[i] == v) { wr32(A(2), (uint32_t)i); put_bool(c, A(3), 1); return 0; } wr32(A(2), 0); put_bool(c, A(3), 0); return 0; }
static uint64_t jvec_SetAt(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); if (!j || (uint32_t)A(1) >= (uint32_t)j->n) return 0x8000000Bull; j->item[(uint32_t)A(1)] = value_of(A(2)) ? value_of(A(2)) : jn_new(JN_NULL); return 0; }
static uint64_t jvec_InsertAt(qwin *w, x64cpu *c, uint64_t *a)
{
    jnode *j = jt_node(A(0)); uint32_t i = (uint32_t)A(1);
    if (!j || i > (uint32_t)j->n) return 0x8000000Bull;
    jn_grow(j); memmove(j->item + i + 1, j->item + i, sizeof(jnode *) * (size_t)(j->n - (int)i)); j->item[i] = value_of(A(2)) ? value_of(A(2)) : jn_new(JN_NULL); j->n++;
    return 0;
}
static uint64_t jvec_RemoveAt(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); if (!j || (uint32_t)A(1) >= (uint32_t)j->n) return 0x8000000Bull; jn_remove(j, (int)(uint32_t)A(1)); return 0; }
static uint64_t jvec_Append(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); if (!j) return E_ILLEGAL; jn_grow(j); j->item[j->n++] = value_of(A(1)) ? value_of(A(1)) : jn_new(JN_NULL); return 0; }
static uint64_t jvec_RemoveAtEnd(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); if (!j || !j->n) return 0x8000000Bull; j->n--; return 0; }
static uint64_t jvec_Clear(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); if (j) j->n = 0; return 0; }
static uint64_t jvec_GetMany(qwin *w, x64cpu *c, uint64_t *a)
{
    jnode *j = jt_node(A(0)); uint32_t s = (uint32_t)A(1), k = 0;
    while (j && s + k < (uint32_t)j->n && k < (uint32_t)A(2)) { wr64(A(3) + k * 8u, jt_new(w, JI_VAL, j->item[s + k], 0)); k++; }
    wr32(A(4), k);
    return 0;
}
static uint64_t jvec_ReplaceAll(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jt_node(A(0)); uint32_t i; if (!j) return E_ILLEGAL; j->n = 0; for (i = 0; i < (uint32_t)A(1); i++) { jn_grow(j); j->item[j->n++] = value_of(rd64(A(2) + i * 8u)); } return 0; }
/* IStringable */
static uint64_t js_ToString(qwin *w, x64cpu *c, uint64_t *a) { return jv_Stringify(w, c, a); }
/* factories and statics */
static uint64_t jf_ActivateInstance(qwin *w, x64cpu *c, uint64_t *a)
{
    int me = jt_kind(A(0));
    if (me == JI_FACT_OBJ) { wr64(A(1), jt_new(w, JI_OBJ, jn_new(JN_OBJ), 0)); return 0; }
    if (me == JI_FACT_ARR) { wr64(A(1), jt_new(w, JI_ARR, jn_new(JN_ARR), 0)); return 0; }
    wr64(A(1), 0);
    return 0x80004001ull;                                          /* JsonValue: only through the statics */
}
static jnode *parse_hs(uint64_t h) { int n; uint16_t *s = hs_get(h, &n); jnode *j = jn_parse(s, n); free(s); return j; }
static uint64_t jso_Parse(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = parse_hs(A(1)); if (!j || j->type != JN_OBJ) { wr64(A(2), 0); return E_BADJSON; } wr64(A(2), jt_new(w, JI_OBJ, j, 0)); return 0; }
static uint64_t jso_TryParse(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = parse_hs(A(1)); int ok = j && j->type == JN_OBJ; wr64(A(2), ok ? jt_new(w, JI_OBJ, j, 0) : 0); put_bool(c, A(3), ok); return 0; }
static uint64_t jsa_Parse(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = parse_hs(A(1)); if (!j || j->type != JN_ARR) { wr64(A(2), 0); return E_BADJSON; } wr64(A(2), jt_new(w, JI_ARR, j, 0)); return 0; }
static uint64_t jsa_TryParse(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = parse_hs(A(1)); int ok = j && j->type == JN_ARR; wr64(A(2), ok ? jt_new(w, JI_ARR, j, 0) : 0); put_bool(c, A(3), ok); return 0; }
static uint64_t jsv_Parse(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = parse_hs(A(1)); if (!j) { wr64(A(2), 0); return E_BADJSON; } wr64(A(2), jt_new(w, JI_VAL, j, 0)); return 0; }
static uint64_t jsv_TryParse(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = parse_hs(A(1)); wr64(A(2), j ? jt_new(w, JI_VAL, j, 0) : 0); put_bool(c, A(3), j != NULL); return 0; }
static uint64_t jsv_CreateBooleanValue(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jn_new(JN_BOOL); j->b = (int)(A(1) & 0xFF) != 0; wr64(A(2), jt_new(w, JI_VAL, j, 0)); return 0; }
static uint64_t jsv_CreateNumberValue(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jn_new(JN_NUM); j->num = xmm_double(c, 1); wr64(A(2), jt_new(w, JI_VAL, j, 0)); return 0; }
static uint64_t jsv_CreateStringValue(qwin *w, x64cpu *c, uint64_t *a) { jnode *j = jn_new(JN_STR); j->s = hs_get(A(1), &j->slen); wr64(A(2), jt_new(w, JI_VAL, j, 0)); return 0; }
static uint64_t jsv_CreateNullValue(qwin *w, x64cpu *c, uint64_t *a) { wr64(A(1), jt_new(w, JI_VAL, jn_new(JN_NULL), 0)); return 0; }

/* the vtables: IInspectable's six, then the interface's own methods in declaration order */
static uint64_t stub_fn(qwin *w, const char *name, w64fn fn);
static void json_vtables(qwin *w)
{
    static const w64fn insp[6] = { j_QueryInterface, j_AddRef, j_Release, hc_GetIids, j_GetRuntimeClassName, hc_GetTrustLevel };
    static const struct { int kind; int n; w64fn f[12]; } t[] = {
        { JI_VAL, 7, { jv_get_ValueType, jv_Stringify, jv_GetString, jv_GetNumber, jv_GetBoolean, jv_GetArray, jv_GetObject } },
        { JI_OBJ, 7, { jo_GetNamedValue, jo_SetNamedValue, jo_GetNamedObject, jo_GetNamedArray, jo_GetNamedString, jo_GetNamedNumber, jo_GetNamedBoolean } },
        { JI_OBJD, 6, { jd_GetNamedValue, jd_GetNamedObject, jd_GetNamedString, jd_GetNamedArray, jd_GetNamedNumber, jd_GetNamedBoolean } },
        { JI_MAP, 7, { jm_Lookup, jm_get_Size, jm_HasKey, jm_GetView, jm_Insert, jm_Remove, jm_Clear } },
        { JI_MAPVIEW, 4, { jm_Lookup, jm_get_Size, jm_HasKey, jm_Split } },
        { JI_ITER_KVP, 1, { ji_First_kvp } },
        { JI_ITOR_KVP, 4, { jit_get_Current_kvp, jit_get_HasCurrent, jit_MoveNext, jit_GetMany_kvp } },
        { JI_KVP, 2, { jkv_get_Key, jkv_get_Value } },
        { JI_ARR, 5, { ja_GetObjectAt, ja_GetArrayAt, ja_GetStringAt, ja_GetNumberAt, ja_GetBooleanAt } },
        { JI_VEC, 12, { jvec_GetAt, jvec_get_Size, jvec_GetView, jvec_IndexOf, jvec_SetAt, jvec_InsertAt, jvec_RemoveAt, jvec_Append, jvec_RemoveAtEnd, jvec_Clear, jvec_GetMany, jvec_ReplaceAll } },
        { JI_VECVIEW, 4, { jvec_GetAt, jvec_get_Size, jvec_IndexOf, jvec_GetMany } },
        { JI_ITER_V, 1, { ji_First_v } },
        { JI_ITOR_V, 4, { jit_get_Current_v, jit_get_HasCurrent, jit_MoveNext, jit_GetMany_v } },
        { JI_STR, 1, { js_ToString } },
        { JI_FACT_OBJ, 1, { jf_ActivateInstance } }, { JI_FACT_ARR, 1, { jf_ActivateInstance } }, { JI_FACT_VAL, 1, { jf_ActivateInstance } },
        { JI_OSTAT, 2, { jso_Parse, jso_TryParse } }, { JI_ASTAT, 2, { jsa_Parse, jsa_TryParse } },
        { JI_VSTAT, 5, { jsv_Parse, jsv_TryParse, jsv_CreateBooleanValue, jsv_CreateNumberValue, jsv_CreateStringValue } },
        { JI_VSTAT2, 1, { jsv_CreateNullValue } },
    };
    unsigned i;
    int k;
    if (g_jvt[JI_VAL]) return;
    for (i = 0; i < sizeof t / sizeof t[0]; i++) {
        uint32_t v = tmp32(w, (uint32_t)(6 + t[i].n) * 8u);
        char nm[48];
        for (k = 0; k < 6; k++) { snprintf(nm, sizeof nm, "json%d.%d", t[i].kind, k); wr64(v + (uint32_t)k * 8u, stub_fn(w, nm, insp[k])); }
        for (k = 0; k < t[i].n; k++) { snprintf(nm, sizeof nm, "json%d.%d", t[i].kind, 6 + k); wr64(v + (uint32_t)(6 + k) * 8u, stub_fn(w, nm, t[i].f[k])); }
        g_jvt[t[i].kind] = v;
    }
}
/* RoGetActivationFactory for the three classes */
static uint64_t json_factory(qwin *w, const char *cls)
{
    if (!strcmp(cls, "Windows.Data.Json.JsonObject")) return jt_new(w, JI_FACT_OBJ, NULL, 0);
    if (!strcmp(cls, "Windows.Data.Json.JsonArray")) return jt_new(w, JI_FACT_ARR, NULL, 0);
    if (!strcmp(cls, "Windows.Data.Json.JsonValue")) return jt_new(w, JI_FACT_VAL, NULL, 0);
    return 0;
}
