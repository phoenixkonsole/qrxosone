/* QRX OS One - qrx-win32: COM between processes (local servers).
 *
 * A program asks CoCreateInstance for a class registered as LocalServer32 (an EXE). That EXE
 * starts as its own process with -Embedding, registers its class factories with
 * CoRegisterClassObject and serves calls from its message loop, as in COM's single-threaded
 * apartments. Calls go over a Unix socket in both directions; while a call waits for its
 * answer, calls from the other side (event sinks) are served.
 *
 * What a call carries comes from the server's type library (an SLTG library in its TYPELIB
 * resource, the format Wine's oleaut32 reads): per interface and vtable slot the parameter
 * types and directions. Supported: integers, BOOL, floats, BSTR, VARIANT (scalars, BSTR,
 * interfaces), GUIDs, pointers to those (in, out, in/out), interface pointers in and out,
 * including void ** with an IID parameter (QueryService). Proxies are released locally only;
 * the server process ends when its last client goes.
 *
 * Written for InstallShield 6 (Setup.exe and its IKernel.exe engine). */
#include "qrxwin.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <strings.h>

#if defined(__linux__) || defined(__APPLE__)
#include <errno.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#define COM_IPC 1
#endif

#define C (&w->cpu)
#define RD32(x) x86_rd32(C, (x))
#define WR32(x, v) x86_wr32(C, (x), (v))

int qw_reg_read_str(const char *key, const char *name, char *out, size_t n);
int qw_proc_start_cmdline(qwin *w, const char *cmd);
uint32_t qw_thunk_dyn(qwin *w, const qhle *e, const char *name);
extern uint32_t qw_cur_thunk;

static void guid_read(qwin *w, uint32_t a, uint8_t g[16]) { int i; for (i = 0; i < 16; i++) g[i] = x86_rd8(C, a + (uint32_t)i); }
static void guid_write(qwin *w, uint32_t a, const uint8_t g[16]) { int i; for (i = 0; i < 16; i++) x86_wr8(C, a + (uint32_t)i, g[i]); }
static void guid_text(const uint8_t *b, char *t)
{
    sprintf(t, "{%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
            b[3], b[2], b[1], b[0], b[5], b[4], b[7], b[6], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
}
static const uint8_t IID_IUnknown_[16] = { 0, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46 };
static const uint8_t IID_IDispatch_[16] = { 0x00, 0x04, 0x02, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46 };

/* ============================================================ type library (SLTG) */
enum { VT_EMPTY_ = 0, VT_I2_ = 2, VT_I4_ = 3, VT_R4_ = 4, VT_R8_ = 5, VT_CY_ = 6, VT_DATE_ = 7, VT_BSTR_ = 8, VT_DISPATCH_ = 9,
       VT_ERROR_ = 10, VT_BOOL_ = 11, VT_VARIANT_ = 12, VT_UNKNOWN_ = 13, VT_I1_ = 16, VT_UI1_ = 17, VT_UI2_ = 18, VT_UI4_ = 19,
       VT_I8_ = 20, VT_UI8_ = 21, VT_INT_ = 22, VT_UINT_ = 23, VT_VOID_ = 24, VT_HRESULT_ = 25, VT_PTR_ = 26, VT_SAFEARRAY_ = 27,
       VT_USERDEFINED_ = 29, VT_LPSTR_ = 30, VT_LPWSTR_ = 31 };
/* a parameter: its base type, pointer depth, direction, and for VT_USERDEFINED what it is */
enum { UD_ENUM = 1, UD_IFACE, UD_GUID, UD_OTHER };
typedef struct { uint8_t vt, ptr, in, out, ud, rv; int16_t ti; } ctype;
#define CM_PARAMS 16
typedef struct { int16_t slot; uint8_t np, riid, inv; int32_t dispid; char name[40]; ctype p[CM_PARAMS]; } cmeth;
typedef struct { uint8_t iid[16]; int kind, base, nm, slots; cmeth *m; char name[48]; } cti;
typedef struct { int n; cti *ti; uint8_t guid[16]; uint16_t maj, min; } ctlb;

static ctlb g_tlb;                                   /* the one library of the server in use */

static uint16_t w16(const uint8_t *d, size_t o) { return (uint16_t)(d[o] | d[o + 1] << 8); }
static uint32_t w32(const uint8_t *d, size_t o) { return (uint32_t)d[o] | (uint32_t)d[o + 1] << 8 | (uint32_t)d[o + 2] << 16 | (uint32_t)d[o + 3] << 24; }

typedef struct { int n; int32_t ti[64]; } crefs;   /* a typeinfo's references: ti index, or -1000 - stdole index */

/* SLTG_DoType: pointer levels, base type, user-defined reference */
static size_t sltg_type(const uint8_t *d, size_t o, const crefs *r, ctype *t)
{
    for (;;) {
        uint16_t v = w16(d, o);
        if ((v & 0xe00) == 0xe00) t->ptr++;
        switch (v & 0x3f) {
        case VT_PTR_: t->ptr++; o += 2; continue;
        case VT_SAFEARRAY_: t->vt = VT_SAFEARRAY_; return o + 4;
        case VT_USERDEFINED_: {
            uint16_t ref = w16(d, o + 2) / 4;
            int32_t x = ref < r->n ? r->ti[ref] : -1;
            t->vt = VT_USERDEFINED_;
            t->ti = (int16_t)x;
            if (x == -1000) t->ud = UD_GUID;                          /* stdole GUID */
            else if (x == -1003 || x == -1004) { t->ud = UD_IFACE; t->ti = (int16_t)x; }   /* IUnknown, IDispatch */
            else t->ud = 0;                                            /* resolved later from the kind */
            return o + 4;
        }
        default: t->vt = (uint8_t)(v & 0x3f); return o + 2;
        }
    }
}
static size_t sltg_elem(const uint8_t *d, size_t o, const crefs *r, ctype *t)
{
    uint16_t v = w16(d, o);
    memset(t, 0, sizeof(*t));
    t->ti = -1;
    if ((v & 0xc000) == 0xc000) t->in = 1;
    else if (v & 0x8000) { t->in = 1; t->out = 1; }
    else if (v & 0x4000) t->out = 1;
    else t->in = 1;
    if (v & 0x80) t->rv = 1;                                       /* [retval] */
    return sltg_type(d, o, r, t);
}
static int sltg_load(const uint8_t *d, size_t len, ctlb *lib)
{
    uint16_t nblk, first, cnt;
    size_t be, magic, pfirst, blk, p, lib_off, nt;
    int order, i, nb = 0;
    size_t blocks[512];
    char (*idx)[16];
    if (len < 0x40 || memcmp(d, "SLTG", 4)) return 0;
    nblk = w16(d, 4); first = w16(d, 10);
    be = 0x24;
    magic = be + 8u * (nblk - 1u);
    pfirst = magic + 13 + 11u * (nblk - 2u) + 9;
    blk = pfirst;
    for (order = first - 1; w16(d, be + 8u * (size_t)order + 6) != 0; order = w16(d, be + 8u * (size_t)order + 6) - 1) {
        if (nb < 512) blocks[nb++] = blk;
        blk += w32(d, be + 8u * (size_t)order);
    }
    lib_off = blk;
    p = lib_off + 6;
    if (w16(d, p) != 0xffff) p += w16(d, p);
    p += 2;
    for (i = 0; i < 2; i++) p += w16(d, p) == 0xffff ? 2u : w16(d, p) + 2u;
    p += 4 + 2 + 2 + 4 + 2;                             /* helpcontext, syskind, lcid, reserved, flags */
    lib->maj = w16(d, p); lib->min = w16(d, p + 2);
    memcpy(lib->guid, d + p + 4, 16);
    p += 2 + 2 + 16 + 0x40;
    cnt = w16(d, p); p += 2;
    lib->ti = calloc(cnt, sizeof(cti));
    idx = calloc(cnt, 16);
    lib->n = cnt;
    for (i = 0; i < cnt; i++) {
        size_t ln = 0;
        uint16_t w = w16(d, p), extra;
        if (w != 0xffff) ln += w;
        w = w16(d, p + 2 + ln);
        if (w != 0xffff) ln += w;
        extra = w16(d, p + 8 + ln);
        ln += extra;
        memcpy(lib->ti[i].iid, d + p + 18 + ln, 16);
        lib->ti[i].kind = (int)w16(d, p + 6 + (ln - extra));   /* name offset for now, see below */
        ln += 36;
        p += ln;
    }
    nt = lib_off + w32(d, p);
    if (w16(d, nt) == 0x0200) nt += 0x20;
    nt += 0x216 + 2;
    for (i = 0; i < cnt; i++) {                         /* the names, for the logs */
        snprintf(lib->ti[i].name, sizeof(lib->ti[i].name), "%s", (const char *)d + nt + lib->ti[i].kind);
        lib->ti[i].kind = -1;
    }
    (void)idx; free(idx);
    for (i = 0; i < nb && i < cnt; i++) {
        size_t h = blocks[i], mh, pb, tail, f;
        uint32_t href = w32(d, h + 2), elem = w32(d, h + 0xa);
        int kind = d[h + 0x1d], k;
        uint16_t cF, foff;
        crefs refs = { 0, { 0 } };
        cti *t = &lib->ti[i];
        if (w16(d, h) != 0x0501) continue;
        t->kind = kind;
        t->base = -1003;                                          /* IUnknown unless stated */
        if (href != 0xffffffffu) {
            size_t r = h + href, q;
            uint32_t num = w32(d, r + 0x44);
            q = r + 0x48 + num + 7;
            for (k = 0; k < (int)(num >> 3) && k < 64; k++) {
                uint16_t n = w16(d, q);
                char s[64];
                unsigned lo = 0, tn = 0;
                size_t m = n < 63 ? n : 63;
                memcpy(s, d + q + 2, m); s[m] = 0;
                q += 2u + n;
                if (sscanf(s, "*\\R%x*#%x", &lo, &tn) == 2) refs.ti[k] = lo == 0xffff ? (int32_t)tn : -1000 - (int32_t)tn;
                else refs.ti[k] = -1;
                refs.n = k + 1;
            }
        }
        mh = h + elem;
        pb = mh + 9;
        tail = pb + w32(d, mh + 5);
        cF = w16(d, tail);
        foff = w16(d, tail + 8);
        t->slots = w16(d, tail + 0x28) / 4;
        {   /* the name */
            uint16_t no = 0;
            (void)no;
        }
        if ((kind == 3 || kind == 4) && w16(d, pb) == 0x004a) {
            uint16_t rr = w16(d, pb + 0x0a);
            t->base = rr < refs.n ? refs.ti[rr] : -1003;
        }
        if ((kind != 3 && kind != 4) || foff == 0xffff) continue;
        t->m = calloc(cF ? cF : 1, sizeof(cmeth));
        f = pb + foff;
        for (k = 0; k < cF; k++) {
            /* SLTG_Function: magic, inv, next, name, dispid, helpcontext, helpstring, arg_off,
               nacc, retnextopt, rettype, vtblpos */
            uint8_t mg = d[f], nacc = d[f + 16], rno = d[f + 17], inv = d[f + 1];
            uint16_t nxt = w16(d, f + 2), aoff = w16(d, f + 14), vpos = w16(d, f + 20);
            cmeth *m = &t->m[t->nm++];
            size_t pa = pb + aoff;
            int q, np = nacc >> 3;
            (void)rno;
            m->slot = (int16_t)(((mg & 0x7f) == 0x4b) ? -1 : vpos / 4);
            m->np = (uint8_t)(np < CM_PARAMS ? np : CM_PARAMS);
            m->riid = 255;
            m->inv = (uint8_t)(inv >> 4);
            m->dispid = (int32_t)w32(d, f + 6);
            if (w16(d, f + 4) != 0xffff) snprintf(m->name, sizeof(m->name), "%s", (const char *)d + nt + w16(d, f + 4));
            for (q = 0; q < np; q++) {
                uint16_t an = w16(d, pa);
                int have = !(an & 1);
                ctype ct;
                pa += 2;
                if (have) { sltg_elem(d, pb + w16(d, pa), &refs, &ct); pa += 2; }
                else pa = sltg_elem(d, pa, &refs, &ct);
                if (q < CM_PARAMS) m->p[q] = ct;
                /* QueryService(guid, riid, void **): the IID parameter names the interface */
                if (q < CM_PARAMS && ct.vt == VT_USERDEFINED_ && ct.ud == UD_GUID && (an & ~1) != 0xfffe) {
                    const char *pn = (const char *)d + nt + (an & ~1);
                    if (!strcmp(pn, "riid") || !strcmp(pn, "iid")) m->riid = (uint8_t)q;
                }
            }
            if (nxt == 0xffff) break;
            f = pb + nxt;
        }
    }
    /* user-defined types: what they are */
    for (i = 0; i < lib->n; i++) {
        int k, q;
        for (k = 0; k < lib->ti[i].nm; k++)
            for (q = 0; q < lib->ti[i].m[k].np; q++) {
                ctype *t = &lib->ti[i].m[k].p[q];
                if (t->vt != VT_USERDEFINED_ || t->ud) continue;
                if (t->ti >= 0 && t->ti < lib->n) {
                    int kd = lib->ti[t->ti].kind;
                    t->ud = kd == 0 ? UD_ENUM : (kd == 3 || kd == 4) ? UD_IFACE : UD_OTHER;
                } else t->ud = UD_OTHER;
            }
    }
    return 1;
}
static int tlb_find(const uint8_t *iid)
{
    int i;
    for (i = 0; i < g_tlb.n; i++) if ((g_tlb.ti[i].kind == 3 || g_tlb.ti[i].kind == 4) && !memcmp(g_tlb.ti[i].iid, iid, 16)) return i;
    if (!memcmp(iid, IID_IUnknown_, 16)) return -1003;
    if (!memcmp(iid, IID_IDispatch_, 16)) return -1004;
    return -1;
}
static const cmeth *tlb_method(int ti, int slot)
{
    while (ti >= 0 && ti < g_tlb.n) {
        int k;
        for (k = 0; k < g_tlb.ti[ti].nm; k++) if (g_tlb.ti[ti].m[k].slot == slot) return &g_tlb.ti[ti].m[k];
        ti = g_tlb.ti[ti].base;
    }
    return NULL;
}
static int tlb_slots(int ti)
{
    if (ti == -1003) return 3;
    if (ti == -1004) return 7;
    if (ti < 0 || ti >= g_tlb.n) return 3;
    return g_tlb.ti[ti].slots > 3 ? g_tlb.ti[ti].slots : 7;
}
static const uint8_t *tlb_iid(int ti) { return ti >= 0 && ti < g_tlb.n ? g_tlb.ti[ti].iid : ti == -1004 ? IID_IDispatch_ : IID_IUnknown_; }

/* the TYPELIB resource of an EXE on the host */
static int load_tlb_file(const char *host, ctlb *out)
{
    FILE *f = fopen(host, "rb");
    uint8_t *b;
    long n;
    uint32_t pe, nsec, opt, rsrc_rva, i;
    int ok = 0;
    if (!f) return 0;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    b = malloc((size_t)n);
    if (!b || fread(b, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(b); return 0; }
    fclose(f);
    if (n < 0x40 || b[0] != 'M' || b[1] != 'Z' || w32(b, 0x3c) + 0x100u > (uint32_t)n) { free(b); return 0; }
    pe = w32(b, 0x3c);
    nsec = w16(b, pe + 6); opt = w16(b, pe + 20);
    rsrc_rva = w32(b, pe + 24 + 96 + 2 * 8);
    {
        uint32_t sect = pe + 24 + opt, rsrc_off = 0;
#define RVA2OFF(r) ({ uint32_t _r = (r), _o = 0, _s; for (_s = 0; _s < nsec; _s++) { uint32_t va = w32(b, sect + _s * 40 + 12), vs = w32(b, sect + _s * 40 + 8), rp = w32(b, sect + _s * 40 + 20), rs = w32(b, sect + _s * 40 + 16); if (_r >= va && _r < va + (vs > rs ? vs : rs)) { _o = _r - va + rp; break; } } _o; })
        rsrc_off = RVA2OFF(rsrc_rva);
        if (rsrc_off) {
            uint16_t nn = w16(b, rsrc_off + 12), ni = w16(b, rsrc_off + 14);
            for (i = 0; i < (uint32_t)nn + ni; i++) {
                uint32_t e = rsrc_off + 16 + i * 8, name = w32(b, e), off = w32(b, e + 4);
                if (name & 0x80000000u) {
                    uint32_t s = rsrc_off + (name & 0x7fffffffu), L = w16(b, s), k;
                    char nm[16];
                    for (k = 0; k < L && k < 15; k++) nm[k] = (char)b[s + 2 + k * 2];
                    nm[k] = 0;
                    if (strcmp(nm, "TYPELIB")) continue;
                    {   /* first name/id, first language */
                        uint32_t d2 = rsrc_off + (off & 0x7fffffffu), e2 = d2 + 16, off2 = w32(b, e2 + 4);
                        uint32_t d3 = rsrc_off + (off2 & 0x7fffffffu), e3 = d3 + 16, off3 = w32(b, e3 + 4);
                        uint32_t de = rsrc_off + off3, rva = w32(b, de), size = w32(b, de + 4), fo = RVA2OFF(rva);
                        if (fo && fo + size <= (uint32_t)n) ok = sltg_load(b + fo, size, out);
                    }
                    break;
                }
            }
        }
#undef RVA2OFF
    }
    free(b);
    return ok;
}
static int load_exe_tlb(const char *host) { return g_tlb.n ? 1 : load_tlb_file(host, &g_tlb); }

static uint32_t bstr_alloc(qwin *w, uint32_t bytes)
{
    uint32_t m = qw_alloc(w, bytes + 6u);
    WR32(m, bytes);
    x86_wr16(C, m + 4u + bytes, 0);
    return m + 4u;
}
/* how a parameter sits on the stack and in memory */
static int ct_dwords(const ctype *t)
{
    if (t->ptr) return 1;
    if (t->vt == VT_VARIANT_) return 4;
    if (t->vt == VT_R8_ || t->vt == VT_CY_ || t->vt == VT_DATE_ || t->vt == VT_I8_ || t->vt == VT_UI8_) return 2;
    return 1;
}
/* ============================================================ ITypeLib / ITypeInfo
 * from the same library: what LoadRegTypeLib gives a server for its IDispatch (IS6's IKernel:
 * GetTypeInfoOfGuid, then GetIDsOfNames and Invoke, which calls the dual interface's slot). */
static const uint8_t IID_ITypeInfo_[16] = { 0x01, 0x04, 0x02, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46 };
static const uint8_t IID_ITypeLib_[16] = { 0x02, 0x04, 0x02, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46 };
#define TL_MAX 8
static ctlb *g_libs[TL_MAX];                          /* the libraries in use; g_tlb, the server's, among them */
static int g_nlibs;
static uint32_t g_tl_vt, g_tl_obj[TL_MAX], *g_ti_obj[TL_MAX];
static uint32_t ti_object(qwin *w, int lib, int ti);
#define TL_LIB(self) (RD32((self) + 4) < (uint32_t)g_nlibs ? g_libs[RD32((self) + 4)] : g_libs[0])
#define TI_LIBN(self) (RD32((self) + 8) < (uint32_t)g_nlibs ? (int)RD32((self) + 8) : 0)
#define TI_LIB(self) g_libs[TI_LIBN(self)]
static int lslots(const ctlb *L, int ti)
{
    if (ti < 0 || ti >= L->n) return 7;
    return L->ti[ti].slots > 3 ? L->ti[ti].slots : 7;
}

static int ti_of(qwin *w, uint32_t self) { uint32_t i = RD32(self + 4); return i < (uint32_t)TI_LIB(self)->n ? (int)i : -1; }
static uint32_t tx_notimpl(qwin *w, uint32_t *a)
{
    (void)a;
    qw_log(w, "COM: %s: not implemented", qw_cur_thunk < (uint32_t)w->nthunk ? w->thunk_name[qw_cur_thunk] : "ITypeInfo");
    return 0x80004001u;
}
static uint32_t tx_one(qwin *w, uint32_t *a) { (void)w; (void)a; return 1; }
static uint32_t tx_qi(qwin *w, uint32_t *a)
{
    uint8_t iid[16];
    guid_read(w, a[1], iid);
    if (!a[2]) return 0x80004003u;
    if (!memcmp(iid, IID_IUnknown_, 16) || !memcmp(iid, RD32(a[0]) == g_tl_vt ? IID_ITypeLib_ : IID_ITypeInfo_, 16)) { WR32(a[2], a[0]); return 0; }
    WR32(a[2], 0);
    return 0x80004002u;
}
/* ITypeLib */
static uint32_t tl_count(qwin *w, uint32_t *a) { return (uint32_t)TL_LIB(a[0])->n; }
static uint32_t tl_info(qwin *w, uint32_t *a)
{
    ctlb *L = TL_LIB(a[0]);
    if (!a[2]) return 0x80004003u;
    if (a[1] >= (uint32_t)L->n) { WR32(a[2], 0); return 0x8002802Bu; }   /* TYPE_E_ELEMENTNOTFOUND */
    WR32(a[2], ti_object(w, (int)RD32(a[0] + 4), (int)a[1]));
    return 0;
}
static uint32_t tl_kind(qwin *w, uint32_t *a)
{
    ctlb *L = TL_LIB(a[0]);
    if (a[1] >= (uint32_t)L->n) return 0x8002802Bu;
    if (a[2]) WR32(a[2], (uint32_t)(L->ti[a[1]].kind < 0 ? 0 : L->ti[a[1]].kind));
    return 0;
}
static uint32_t tl_ofguid(qwin *w, uint32_t *a)
{
    ctlb *L = TL_LIB(a[0]);
    uint8_t g[16];
    int i;
    char t[40];
    guid_read(w, a[1], g);
    if (!a[2]) return 0x80004003u;
    for (i = 0; i < L->n; i++) if (!memcmp(L->ti[i].iid, g, 16)) { WR32(a[2], ti_object(w, (int)RD32(a[0] + 4), i)); return 0; }
    guid_text(g, t);
    qw_log(w, "COM: GetTypeInfoOfGuid(%s): not in the library", t);
    WR32(a[2], 0);
    return 0x8002802Bu;
}
static uint32_t tl_attr(qwin *w, uint32_t *a)
{
    ctlb *L = TL_LIB(a[0]);
    uint32_t m = qw_alloc(w, 32), i;
    for (i = 0; i < 32; i += 4) WR32(m + i, 0);
    guid_write(w, m, L->guid);
    WR32(m + 20, 1);                                              /* SYS_WIN32 */
    x86_wr16(C, m + 24, L->maj); x86_wr16(C, m + 26, L->min);
    WR32(a[1], m);
    return 0;
}
static uint32_t tx_free1(qwin *w, uint32_t *a) { if (a[1]) qw_free(w, a[1]); return 0; }
/* ITypeInfo */
static uint32_t ti_attr(qwin *w, uint32_t *a)
{
    ctlb *L = TI_LIB(a[0]);
    int ti = ti_of(w, a[0]);
    uint32_t m = qw_alloc(w, 76), i;
    if (ti < 0) return 0x80004005u;
    for (i = 0; i < 76; i += 4) WR32(m + i, 0);
    guid_write(w, m, L->ti[ti].iid);
    WR32(m + 24, 0xFFFFFFFFu); WR32(m + 28, 0xFFFFFFFFu);        /* no constructor, no destructor */
    WR32(m + 40, (uint32_t)(L->ti[ti].kind < 0 ? 0 : L->ti[ti].kind));
    x86_wr16(C, m + 44, (uint16_t)L->ti[ti].nm);
    x86_wr16(C, m + 48, L->ti[ti].base != -1 ? 1 : 0);
    x86_wr16(C, m + 50, (uint16_t)(lslots(L, ti) * 4));
    x86_wr16(C, m + 52, 4);
    x86_wr16(C, m + 54, L->ti[ti].kind == 3 ? 0x1040 : 0x1000);   /* TYPEFLAG_FDUAL|FOLEAUTOMATION, FDISPATCHABLE */
    x86_wr16(C, m + 56, L->maj); x86_wr16(C, m + 58, L->min);
    WR32(a[1], m);
    return 0;
}
static uint32_t ti_lib(qwin *w, uint32_t *a)
{
    if (a[1]) WR32(a[1], g_tl_obj[TI_LIBN(a[0])]);
    if (a[2]) WR32(a[2], (uint32_t)ti_of(w, a[0]));
    return 0;
}
static uint32_t ti_reftype(qwin *w, uint32_t *a)                 /* GetRefTypeOfImplType: the base */
{
    ctlb *L = TI_LIB(a[0]);
    int ti = ti_of(w, a[0]);
    if (ti < 0 || a[1] || L->ti[ti].base < 0) return 0x8002802Bu;
    WR32(a[2], (uint32_t)L->ti[ti].base);
    return 0;
}
static uint32_t ti_refinfo(qwin *w, uint32_t *a)
{
    ctlb *L = TI_LIB(a[0]);
    if (a[1] >= (uint32_t)L->n) { qw_log(w, "COM: GetRefTypeInfo(%d): outside the library", (int)a[1]); return 0x8002802Bu; }
    WR32(a[2], ti_object(w, TI_LIBN(a[0]), (int)a[1]));
    return 0;
}
static const cmeth *ti_find_name(const ctlb *L, int ti, const char *n)
{
    while (ti >= 0 && ti < L->n) {
        int k;
        for (k = 0; k < L->ti[ti].nm; k++) if (!strcasecmp(L->ti[ti].m[k].name, n)) return &L->ti[ti].m[k];
        ti = L->ti[ti].base;
    }
    return NULL;
}
static uint32_t ti_ids(qwin *w, uint32_t *a)                     /* (names, count, MEMBERID *) */
{
    ctlb *L = TI_LIB(a[0]);
    char n[64];
    uint32_t i, k, hr = 0;
    for (i = 0; i < a[2]; i++) {
        uint32_t s = RD32(a[1] + i * 4u);
        const cmeth *m;
        for (k = 0; k < 63; k++) { uint16_t ch = x86_rd16(C, s + k * 2u); n[k] = (char)ch; if (!ch) break; }
        n[63] = 0;
        m = i ? NULL : ti_find_name(L, ti_of(w, a[0]), n);
        WR32(a[3] + i * 4u, m ? (uint32_t)m->dispid : 0xFFFFFFFFu);
        if (!m) hr = 0x80020006u;                                  /* DISP_E_UNKNOWNNAME */
        if (!m && !i) qw_log(w, "COM: GetIDsOfNames(%s): unknown", n);
    }
    return hr;
}
static uint32_t ti_doc(qwin *w, uint32_t *a)                     /* (memid, name, doc, helpctx, helpfile) */
{
    ctlb *L = TI_LIB(a[0]);
    int ti = ti_of(w, a[0]);
    const char *nm = ti >= 0 ? L->ti[ti].name : "";
    if ((int32_t)a[1] != -1 && ti >= 0) {
        int t2 = ti, k;
        nm = NULL;
        while (!nm && t2 >= 0 && t2 < L->n) {
            for (k = 0; k < L->ti[t2].nm; k++) if (L->ti[t2].m[k].dispid == (int32_t)a[1]) { nm = L->ti[t2].m[k].name; break; }
            t2 = L->ti[t2].base;
        }
        if (!nm) return 0x8002802Bu;
    }
    if (a[2]) {
        uint32_t n = (uint32_t)strlen(nm), b = bstr_alloc(w, n * 2u), k;
        for (k = 0; k < n; k++) x86_wr16(C, b + k * 2u, (uint8_t)nm[k]);
        WR32(a[2], b);
    }
    if (a[3]) WR32(a[3], 0);
    if (a[4]) WR32(a[4], 0);
    if (a[5]) WR32(a[5], 0);
    return 0;
}
static uint16_t ct_vt(const ctype *t)
{
    if (t->vt == VT_USERDEFINED_) return t->ud == UD_ENUM ? VT_I4_ : t->ud == UD_IFACE ? (t->ti == -1003 ? VT_UNKNOWN_ : VT_DISPATCH_) : VT_I4_;
    if (t->vt == VT_INT_) return VT_I4_;
    if (t->vt == VT_UINT_) return VT_UI4_;
    return t->vt;
}
static uint32_t ti_funcdesc(qwin *w, uint32_t *a)                /* (index, FUNCDESC **) */
{
    ctlb *L = TI_LIB(a[0]);
    int ti = ti_of(w, a[0]), q;
    const cmeth *m;
    uint32_t f, ps;
    if (ti < 0 || a[1] >= (uint32_t)L->ti[ti].nm) return 0x8002802Bu;
    m = &L->ti[ti].m[a[1]];
    f = qw_alloc(w, 52 + 16u * m->np + 8u * m->np);
    for (ps = 0; ps < 52 + 24u * m->np; ps += 4) WR32(f + ps, 0);
    ps = f + 52;
    WR32(f, (uint32_t)m->dispid);
    WR32(f + 8, m->np ? ps : 0);
    WR32(f + 12, 4);                                               /* FUNC_DISPATCH */
    WR32(f + 16, m->inv ? m->inv : 1);
    WR32(f + 20, 4);                                               /* CC_STDCALL */
    x86_wr16(C, f + 24, m->np);
    x86_wr16(C, f + 28, (uint16_t)(m->slot * 4));
    x86_wr16(C, f + 36, VT_HRESULT_);
    for (q = 0; q < m->np; q++) {
        const ctype *t = &m->p[q];
        uint32_t e = ps + 16u * (uint32_t)q, td = ps + 16u * m->np + 8u * (uint32_t)q;
        if (t->ptr) { WR32(e, td); x86_wr16(C, e + 4, VT_PTR_); x86_wr16(C, td + 4, ct_vt(t)); }
        else x86_wr16(C, e + 4, ct_vt(t));
        x86_wr16(C, e + 12, (uint16_t)((t->in ? 1 : 0) | (t->out ? 2 : 0) | (t->rv ? 8 : 0)));
    }
    WR32(a[2], f);
    return 0;
}
/* a VARIANT's value as an integer / a double, through VT_BYREF */
static uint32_t var_addr(qwin *w, uint32_t v, uint16_t *vt)
{
    uint16_t t = x86_rd16(C, v);
    if (t & 0x4000) { *vt = t & 0xBFFFu; return RD32(v + 8); }
    *vt = t;
    return v + 8;
}
static double var_num(qwin *w, uint32_t p, uint16_t vt, int *ok)
{
    union { uint64_t u; double d; } x;
    union { uint32_t u; float f; } y;
    *ok = 1;
    switch (vt & 0xfff) {
    case VT_I2_: return (int16_t)x86_rd16(C, p);
    case VT_BOOL_: return (int16_t)x86_rd16(C, p);
    case VT_UI2_: return x86_rd16(C, p);
    case VT_I1_: return (int8_t)x86_rd8(C, p);
    case VT_UI1_: return x86_rd8(C, p);
    case VT_I4_: case VT_INT_: case VT_ERROR_: return (int32_t)RD32(p);
    case VT_UI4_: case VT_UINT_: return RD32(p);
    case VT_R4_: y.u = RD32(p); return y.f;
    case VT_R8_: case VT_DATE_: x.u = RD32(p) | (uint64_t)RD32(p + 4) << 32; return x.d;
    case VT_EMPTY_: return 0;
    default: *ok = 0; return 0;
    }
}
static uint32_t ti_invoke(qwin *w, uint32_t *a)   /* (pvInstance, memid, wFlags, DISPPARAMS *, VARIANT *res, EXCEPINFO *, UINT *argerr) */
{
    ctlb *L = TI_LIB(a[0]);
    int ti = ti_of(w, a[0]), t2, k, q, na = 1, pos = 0, ok;
    const cmeth *m = NULL;
    uint32_t dp = a[4], rgv = dp ? RD32(dp) : 0, cargs = dp ? RD32(dp + 8) : 0, args[CM_PARAMS * 4 + 1], hr, rvmem = 0, flags = a[3] & 0xffff;
    const ctype *rvt = NULL;
    for (t2 = ti; !m && t2 >= 0 && t2 < L->n; t2 = L->ti[t2].base)
        for (k = 0; k < L->ti[t2].nm; k++) {
            const cmeth *c = &L->ti[t2].m[k];
            if (c->dispid == (int32_t)a[2] && ((c->inv ? c->inv : 1) & flags)) { m = c; break; }
        }
    if (!m || !a[1]) { qw_log(w, "COM: Invoke(%s, dispid %d, flags %u): no such member", ti >= 0 ? L->ti[ti].name : "?", (int)a[2], flags); return 0x80020003u; }
    args[0] = a[1];
    for (q = 0; q < m->np; q++) {
        const ctype *t = &m->p[q];
        uint32_t v, p;
        uint16_t vt;
        if (t->rv) {
            rvmem = qw_alloc(w, 16);
            for (k = 0; k < 16; k += 4) WR32(rvmem + (uint32_t)k, 0);
            rvt = t;
            args[na++] = rvmem;
            continue;
        }
        if ((uint32_t)pos >= cargs) {                                /* optional and left out */
            if (!t->ptr && t->vt == VT_VARIANT_) { args[na++] = VT_ERROR_; args[na++] = 0; args[na++] = 0x80020004u; args[na++] = 0; }
            else { for (k = 0; k < ct_dwords(t); k++) args[na++] = 0; }
            pos++;
            continue;
        }
        v = rgv + 16u * (cargs - 1u - (uint32_t)pos);
        pos++;
        if (!t->ptr && t->vt == VT_VARIANT_) {
            uint32_t src = v;
            if (x86_rd16(C, v) == (0x4000 | VT_VARIANT_)) src = RD32(v + 8);
            for (k = 0; k < 4; k++) args[na++] = RD32(src + (uint32_t)k * 4u);
            continue;
        }
        p = var_addr(w, v, &vt);
        if (t->ptr) {                                                /* by reference: the caller's place */
            args[na++] = (x86_rd16(C, v) & 0x4000) ? RD32(v + 8) : v + 8;
            continue;
        }
        if (t->vt == VT_BSTR_ || t->vt == VT_DISPATCH_ || t->vt == VT_UNKNOWN_ || (t->vt == VT_USERDEFINED_ && t->ud == UD_IFACE) ||
            t->vt == VT_LPSTR_ || t->vt == VT_LPWSTR_ || t->vt == VT_SAFEARRAY_) {
            if ((vt & 0xfff) == VT_EMPTY_ || (vt & 0xfff) == VT_ERROR_) args[na++] = 0;
            else args[na++] = RD32(p);
            if (t->vt == VT_BSTR_ && (vt & 0xfff) != VT_BSTR_ && (vt & 0xfff) != VT_EMPTY_)
                qw_log(w, "COM: Invoke %s: argument %d is type %u, not a string", m->name, q, vt);
            continue;
        }
        {
            double d = var_num(w, p, vt, &ok);
            if (!ok) {
                qw_log(w, "COM: Invoke %s: argument %d of type %u", m->name, q, vt);
                if (a[7]) WR32(a[7], (uint32_t)q);
                if (rvmem) qw_free(w, rvmem);
                return 0x80020005u;                                  /* DISP_E_TYPEMISMATCH */
            }
            if (t->vt == VT_R8_ || t->vt == VT_DATE_) { union { double d; uint64_t u; } x; x.d = d; args[na++] = (uint32_t)x.u; args[na++] = (uint32_t)(x.u >> 32); }
            else if (t->vt == VT_R4_) { union { float f; uint32_t u; } y; y.f = (float)d; args[na++] = y.u; }
            else if (t->vt == VT_I8_ || t->vt == VT_UI8_ || t->vt == VT_CY_) { int64_t x = (int64_t)d; if (t->vt == VT_CY_) x *= 10000; args[na++] = (uint32_t)x; args[na++] = (uint32_t)((uint64_t)x >> 32); }
            else args[na++] = (uint32_t)(int32_t)d;
        }
    }
    if (w->verbose) qw_log(w, "COM: Invoke %s::%s (dispid %d, slot %d)", ti >= 0 ? L->ti[ti].name : "?", m->name, m->dispid, m->slot);
    hr = x86_call(C, RD32(RD32(a[1]) + (uint32_t)m->slot * 4u), na, args, &ok);
    if (rvmem) {
        if (!(hr & 0x80000000u) && a[5]) {
            uint16_t vt = rvt->ptr == 1 ? ct_vt(rvt) : (rvt->ptr == 2 && (rvt->vt == VT_USERDEFINED_ || rvt->vt == VT_DISPATCH_ || rvt->vt == VT_UNKNOWN_)) ? ct_vt(rvt) : VT_I4_;
            for (k = 0; k < 16; k += 4) WR32(a[5] + (uint32_t)k, 0);
            if (vt == VT_VARIANT_) for (k = 0; k < 16; k += 4) WR32(a[5] + (uint32_t)k, RD32(rvmem + (uint32_t)k));
            else {
                x86_wr16(C, a[5], vt);
                WR32(a[5] + 8, RD32(rvmem));
                if (vt == VT_R8_ || vt == VT_DATE_ || vt == VT_CY_ || vt == VT_I8_ || vt == VT_UI8_) WR32(a[5] + 12, RD32(rvmem + 4));
                if (vt == VT_I2_ || vt == VT_BOOL_ || vt == VT_UI2_) WR32(a[5] + 8, x86_rd16(C, rvmem));
                if (vt == VT_I1_ || vt == VT_UI1_) WR32(a[5] + 8, x86_rd8(C, rvmem));
            }
        }
        qw_free(w, rvmem);
    }
    if (hr & 0x80000000u) {
        if (a[6]) { for (k = 0; k < 32; k += 4) WR32(a[6] + (uint32_t)k, 0); WR32(a[6] + 28, hr); }
        return a[6] ? 0x80020009u : hr;                              /* DISP_E_EXCEPTION */
    }
    return 0;
}

static uint32_t tx_vtable(qwin *w, const char *iface, const struct { const char *n; int na; uint32_t (*fn)(qwin *, uint32_t *); } *m, int n)
{
    uint32_t vt = qw_alloc(w, (uint32_t)n * 4u);
    int i;
    for (i = 0; i < n; i++) {
        qhle *e = calloc(1, sizeof(qhle));
        char name[64];
        snprintf(name, sizeof(name), "%s::%s", iface, m[i].n);
        e->dll = "oleaut32"; e->name = strdup(name); e->nargs = m[i].na; e->fn = m[i].fn;
        WR32(vt + (uint32_t)i * 4u, qw_thunk_dyn(w, e, name));
    }
    return vt;
}
typedef struct { const char *n; int na; uint32_t (*fn)(qwin *, uint32_t *); } txm;
static uint32_t ti_object(qwin *w, int lib, int ti)
{
    ctlb *L = g_libs[lib];
    static const txm m[] = {
        { "QueryInterface", 3, tx_qi }, { "AddRef", 1, tx_one }, { "Release", 1, tx_one }, { "GetTypeAttr", 2, ti_attr },
        { "GetTypeComp", 2, tx_notimpl }, { "GetFuncDesc", 3, ti_funcdesc }, { "GetVarDesc", 3, tx_notimpl }, { "GetNames", 5, tx_notimpl },
        { "GetRefTypeOfImplType", 3, ti_reftype }, { "GetImplTypeFlags", 3, tx_notimpl }, { "GetIDsOfNames", 4, ti_ids },
        { "Invoke", 8, ti_invoke }, { "GetDocumentation", 6, ti_doc }, { "GetDllEntry", 6, tx_notimpl }, { "GetRefTypeInfo", 3, ti_refinfo },
        { "AddressOfMember", 4, tx_notimpl }, { "CreateInstance", 4, tx_notimpl }, { "GetMops", 3, tx_notimpl },
        { "GetContainingTypeLib", 3, ti_lib }, { "ReleaseTypeAttr", 2, tx_free1 }, { "ReleaseFuncDesc", 2, tx_free1 }, { "ReleaseVarDesc", 2, tx_free1 },
    };
    static uint32_t vt;
    if (ti < 0 || ti >= L->n) return 0;
    if (!vt) vt = tx_vtable(w, "ITypeInfo", (const void *)m, (int)(sizeof(m) / sizeof(m[0])));
    if (!g_ti_obj[lib]) g_ti_obj[lib] = calloc((size_t)L->n, sizeof(uint32_t));
    if (!g_ti_obj[lib][ti]) {
        uint32_t o = qw_alloc(w, 12);
        WR32(o, vt); WR32(o + 4, (uint32_t)ti); WR32(o + 8, (uint32_t)lib);
        g_ti_obj[lib][ti] = o;
    }
    return g_ti_obj[lib][ti];
}
/* the TYPELIB resource of a PE file on the host, as a library of its own */
static int load_tlb_file(const char *host, ctlb *out);
void qw_map_path_host(qwin *w, const char *win, char *host, size_t max);
static int lib_add(ctlb *L) { if (g_nlibs >= TL_MAX) return -1; g_libs[g_nlibs] = L; return g_nlibs++; }
static int lib_find(const uint8_t *g)
{
    int k;
    for (k = 0; k < g_nlibs; k++) if (!memcmp(g_libs[k]->guid, g, 16)) return k;
    return -1;
}
static int lib_from_file(const char *host)
{
    ctlb *L = calloc(1, sizeof(ctlb));
    int k;
    if (!L || !load_tlb_file(host, L)) { free(L); return -1; }
    k = lib_find(L->guid);
    if (k >= 0) { free(L); return k; }                  /* known: the parse is dropped (its few blocks stay) */
    return lib_add(L);
}
/* LoadRegTypeLib(guid) or LoadTypeLib(file): a real ITypeLib from the SLTG library of the
   program, of a loaded DLL or of the file. 1 = *pptlib is set. */
int qw_com_typelib(qwin *w, uint32_t guid_p, const char *win_file, uint32_t pptlib)
{
    static const txm m[] = {
        { "QueryInterface", 3, tx_qi }, { "AddRef", 1, tx_one }, { "Release", 1, tx_one }, { "GetTypeInfoCount", 1, tl_count },
        { "GetTypeInfo", 3, tl_info }, { "GetTypeInfoType", 3, tl_kind }, { "GetTypeInfoOfGuid", 3, tl_ofguid }, { "GetLibAttr", 2, tl_attr },
        { "GetTypeComp", 2, tx_notimpl }, { "GetDocumentation", 6, tx_notimpl }, { "IsName", 4, tx_notimpl }, { "FindName", 6, tx_notimpl },
        { "ReleaseTLibAttr", 2, tx_free1 },
    };
    int k = -1, i;
    char host[1400];
    if (!g_tlb.n) load_exe_tlb(w->exe_path);
    if (g_tlb.n && !g_nlibs) lib_add(&g_tlb);
    if (guid_p) {
        uint8_t g[16];
        guid_read(w, guid_p, g);
        k = lib_find(g);
        for (i = 0; k < 0 && i < w->nmod; i++) {                 /* the loaded DLLs */
            int j;
            if (!w->mod[i].win[0] || w->mod[i].unloaded) continue;
            qw_map_path_host(w, w->mod[i].win, host, sizeof(host));
            j = lib_from_file(host);
            if (j >= 0 && !memcmp(g_libs[j]->guid, g, 16)) k = j;
        }
    } else if (win_file) {
        qw_map_path_host(w, win_file, host, sizeof(host));
        k = lib_from_file(host);
    }
    if (k < 0) return 0;
    if (!g_tl_vt) g_tl_vt = tx_vtable(w, "ITypeLib", (const void *)m, (int)(sizeof(m) / sizeof(m[0])));
    if (!g_tl_obj[k]) {
        g_tl_obj[k] = qw_alloc(w, 8);
        WR32(g_tl_obj[k], g_tl_vt);
        WR32(g_tl_obj[k] + 4, (uint32_t)k);
    }
    WR32(pptlib, g_tl_obj[k]);
    return 1;
}

#ifdef COM_IPC
/* ============================================================ messages */
typedef struct { uint8_t *d; size_t n, cap, rd; } cbuf;
static void cb_put(cbuf *b, const void *p, size_t n)
{
    if (b->n + n > b->cap) { b->cap = (b->n + n) * 2 + 256; b->d = realloc(b->d, b->cap); }
    memcpy(b->d + b->n, p, n); b->n += n;
}
static void cb_u32(cbuf *b, uint32_t v) { cb_put(b, &v, 4); }
static void cb_u8(cbuf *b, uint8_t v) { cb_put(b, &v, 1); }
static int cb_get(cbuf *b, void *p, size_t n) { if (b->rd + n > b->n) { memset(p, 0, n); return 0; } memcpy(p, b->d + b->rd, n); b->rd += n; return 1; }
static uint32_t cb_g32(cbuf *b) { uint32_t v = 0; cb_get(b, &v, 4); return v; }
static uint8_t cb_g8(cbuf *b) { uint8_t v = 0; cb_get(b, &v, 1); return v; }

enum { M_CREATE = 1, M_CALL, M_REPLY, M_QI };

/* ============================================================ objects */
#define EXP_MAX 4096
#define PRX_MAX 4096
static struct { uint32_t ptr; uint8_t iid[16]; } g_exp[EXP_MAX];
static int g_nexp;
typedef struct { uint32_t obj, remote; int ti, refs, fd; } cprx;
static cprx g_prx[PRX_MAX];
static int g_nprx;
typedef struct { int ti; uint32_t vt; } cvtab;
static cvtab g_vt[256];
static int g_nvt;
/* thunk index -> (ti, slot) of the proxy method it is */
#define TH_MAX 8192
static struct { int ti, slot; } g_th[TH_MAX];
static uint32_t g_th_first = 0xFFFFFFFFu;

static int g_fd = -1;                                 /* the connection (one client per server, one server per client) */
static int g_listen = -1;
static struct { uint8_t clsid[16]; uint32_t factory; } g_cls[16];
static int g_ncls;

static uint32_t exp_add(uint32_t ptr, const uint8_t *iid)
{
    int i;
    for (i = 0; i < g_nexp; i++) if (g_exp[i].ptr == ptr && !memcmp(g_exp[i].iid, iid, 16)) return (uint32_t)i + 1;
    if (g_nexp >= EXP_MAX) return 0;
    g_exp[g_nexp].ptr = ptr; memcpy(g_exp[g_nexp].iid, iid, 16);
    return (uint32_t)++g_nexp;
}
static int prx_of(qwin *w, uint32_t obj)
{
    uint32_t i = obj ? RD32(obj + 4) : 0;
    if (i < (uint32_t)g_nprx && g_prx[i].obj == obj) return (int)i;
    return -1;
}

static uint32_t proxy_new(qwin *w, uint32_t remote, int ti);

/* an interface pointer: 0 null; 1 mine (id, iid): the receiver gets a proxy; 2 yours (id) */
static void put_obj(qwin *w, cbuf *b, uint32_t ptr, const uint8_t *iid)
{
    int p = ptr ? prx_of(w, ptr) : -1;
    if (!ptr) { cb_u8(b, 0); return; }
    if (p >= 0) { cb_u8(b, 2); cb_u32(b, g_prx[p].remote); return; }
    {   /* our object: AddRef, the other side may keep it */
        uint32_t args[1] = { ptr };
        int ok;
        x86_call(C, RD32(RD32(ptr) + 4), 1, args, &ok);
    }
    cb_u8(b, 1); cb_u32(b, exp_add(ptr, iid)); cb_put(b, iid, 16);
}
static uint32_t get_obj(qwin *w, cbuf *b)
{
    uint8_t tag = cb_g8(b), iid[16];
    uint32_t id;
    if (!tag) return 0;
    id = cb_g32(b);
    if (tag == 2) {
        if (id && id <= (uint32_t)g_nexp) {
            uint32_t ptr = g_exp[id - 1].ptr, args[1] = { ptr };
            int ok;
            x86_call(C, RD32(RD32(ptr) + 4), 1, args, &ok);        /* AddRef for the receiver */
            return ptr;
        }
        return 0;
    }
    cb_get(b, iid, 16);
    {
        int ti = tlb_find(iid);
        if (ti == -1) {
            char t[40]; guid_text(iid, t);
            qw_log(w, "COM: interface %s is not in the type library; an IUnknown proxy", t);
            ti = -1003;
        }
        return proxy_new(w, id, ti);
    }
}

/* VARIANT: vt, then by type */
static void put_variant(qwin *w, cbuf *b, uint32_t v);
static void get_variant(qwin *w, cbuf *b, uint32_t v);
static void put_bstr(qwin *w, cbuf *b, uint32_t s);
static uint32_t get_bstr(qwin *w, cbuf *b);
/* SAFEARRAY: dimensions, bounds as stored, element type and size, then the elements */
static uint32_t sa_vtype(qwin *w, uint32_t sa)
{
    uint16_t f = x86_rd16(C, sa + 2);
    return (f & 0x80) ? RD32(sa - 4) & 0xFFFu : (f & 0x100) ? VT_BSTR_ : (f & 0x800) ? VT_VARIANT_ : (f & 0x200) ? VT_UNKNOWN_ : (f & 0x400) ? VT_DISPATCH_ : 0;
}
static void put_sa(qwin *w, cbuf *b, uint32_t sa)
{
    uint32_t dims, vt, es, n = 1, d, data, i;
    cb_u8(b, sa != 0);
    if (!sa) return;
    dims = x86_rd16(C, sa); vt = sa_vtype(w, sa); es = RD32(sa + 4); data = RD32(sa + 12);
    if (dims > 8) dims = 8;
    cb_u32(b, dims); cb_u32(b, vt); cb_u32(b, es);
    for (d = 0; d < dims; d++) { uint32_t c = RD32(sa + 16 + d * 8); cb_u32(b, c); cb_u32(b, RD32(sa + 20 + d * 8)); n *= c; }
    if (!data) n = 0;
    cb_u32(b, n);
    for (i = 0; i < n; i++) {
        uint32_t e = data + i * es, k;
        if (vt == VT_BSTR_) put_bstr(w, b, RD32(e));
        else if (vt == VT_VARIANT_) put_variant(w, b, e);
        else if (vt == VT_UNKNOWN_ || vt == VT_DISPATCH_) put_obj(w, b, RD32(e), vt == VT_DISPATCH_ ? IID_IDispatch_ : IID_IUnknown_);
        else for (k = 0; k < es; k++) cb_u8(b, x86_rd8(C, e + k));
    }
}
static uint32_t get_sa(qwin *w, cbuf *b)
{
    uint32_t dims, vt, es, n, d, data, i, m, sa, tot = 1;
    uint16_t feat = 0x80;
    if (!cb_g8(b)) return 0;
    dims = cb_g32(b); vt = cb_g32(b); es = cb_g32(b);
    if (dims > 8) dims = 8;
    m = qw_alloc(w, 4 + 16 + dims * 8); sa = m + 4;
    for (d = 0; d < dims; d++) { uint32_t c = cb_g32(b); WR32(sa + 16 + d * 8, c); WR32(sa + 20 + d * 8, cb_g32(b)); tot *= c; }
    n = cb_g32(b);
    if (vt == VT_BSTR_) feat |= 0x100; else if (vt == VT_VARIANT_) feat |= 0x800; else if (vt == VT_UNKNOWN_) feat |= 0x200; else if (vt == VT_DISPATCH_) feat |= 0x400;
    WR32(m, vt);
    x86_wr16(C, sa, (uint16_t)dims); x86_wr16(C, sa + 2, feat);
    WR32(sa + 4, es); WR32(sa + 8, 0);
    data = qw_alloc(w, tot * es ? tot * es : 4);
    for (i = 0; i < tot * es; i += 4) WR32(data + i, 0);
    WR32(sa + 12, data);
    for (i = 0; i < n && i < tot; i++) {
        uint32_t e = data + i * es, k;
        if (vt == VT_BSTR_) WR32(e, get_bstr(w, b));
        else if (vt == VT_VARIANT_) get_variant(w, b, e);
        else if (vt == VT_UNKNOWN_ || vt == VT_DISPATCH_) WR32(e, get_obj(w, b));
        else for (k = 0; k < es; k++) x86_wr8(C, e + k, cb_g8(b));
    }
    return sa;
}
static void put_variant(qwin *w, cbuf *b, uint32_t v)
{
    uint16_t vt = (uint16_t)(v ? x86_rd16(C, v) : 0);
    if (vt & 0x4000) {                                        /* VT_BYREF: the value it points at */
        uint32_t t = qw_alloc(w, 16), p = RD32(v + 8);
        uint16_t base = vt & 0xBFFFu;
        if (base == VT_VARIANT_) { put_variant(w, b, p); qw_free(w, t); return; }
        WR32(t, base); WR32(t + 4, 0); WR32(t + 8, p ? RD32(p) : 0);
        WR32(t + 12, p && (base == VT_R8_ || base == VT_CY_ || base == VT_DATE_ || base == VT_I8_ || base == VT_UI8_) ? RD32(p + 4) : 0);
        if (p && (base == VT_I2_ || base == VT_BOOL_ || base == VT_UI2_)) WR32(t + 8, x86_rd16(C, p));
        if (p && (base == VT_I1_ || base == VT_UI1_)) WR32(t + 8, x86_rd8(C, p));
        put_variant(w, b, t);
        qw_free(w, t);
        return;
    }
    cb_put(b, &vt, 2);
    if (vt & 0x2000) { put_sa(w, b, RD32(v + 8)); return; }   /* VT_ARRAY */
    switch (vt) {
    case 0: case 1: break;
    case VT_I2_: case VT_BOOL_: case VT_UI2_: case VT_I1_: case VT_UI1_:
    case VT_I4_: case VT_UI4_: case VT_INT_: case VT_UINT_: case VT_ERROR_: case VT_R4_: cb_u32(b, RD32(v + 8)); break;
    case VT_R8_: case VT_CY_: case VT_DATE_: case VT_I8_: case VT_UI8_: cb_u32(b, RD32(v + 8)); cb_u32(b, RD32(v + 12)); break;
    case VT_BSTR_: {
        uint32_t s = RD32(v + 8), L = s ? RD32(s - 4) : 0xFFFFFFFFu, i;
        cb_u32(b, L);
        if (s) for (i = 0; i < L; i++) cb_u8(b, x86_rd8(C, s + i));
        break; }
    case VT_UNKNOWN_: put_obj(w, b, RD32(v + 8), IID_IUnknown_); break;
    case VT_DISPATCH_: put_obj(w, b, RD32(v + 8), IID_IDispatch_); break;
    default:
        qw_log(w, "COM: VARIANT type %04x is not carried (sent as empty)", vt);
        b->n -= 2; vt = 0; cb_put(b, &vt, 2);
        break;
    }
}
static uint32_t get_bstr(qwin *w, cbuf *b)
{
    uint32_t L = cb_g32(b), s, i;
    if (L == 0xFFFFFFFFu) return 0;
    s = bstr_alloc(w, L);
    for (i = 0; i < L; i++) x86_wr8(C, s + i, cb_g8(b));
    return s;
}
static void put_bstr(qwin *w, cbuf *b, uint32_t s)
{
    uint32_t L = s ? RD32(s - 4) : 0xFFFFFFFFu, i;
    cb_u32(b, L);
    if (s) for (i = 0; i < L; i++) cb_u8(b, x86_rd8(C, s + i));
}
static void get_variant(qwin *w, cbuf *b, uint32_t v)
{
    uint16_t vt = 0;
    cb_get(b, &vt, 2);
    WR32(v, vt); WR32(v + 4, 0); WR32(v + 8, 0); WR32(v + 12, 0);
    if (vt & 0x2000) { WR32(v + 8, get_sa(w, b)); return; }
    switch (vt) {
    case 0: case 1: break;
    case VT_I2_: case VT_BOOL_: case VT_UI2_: case VT_I1_: case VT_UI1_:
    case VT_I4_: case VT_UI4_: case VT_INT_: case VT_UINT_: case VT_ERROR_: case VT_R4_: WR32(v + 8, cb_g32(b)); break;
    case VT_R8_: case VT_CY_: case VT_DATE_: case VT_I8_: case VT_UI8_: WR32(v + 8, cb_g32(b)); WR32(v + 12, cb_g32(b)); break;
    case VT_BSTR_: WR32(v + 8, get_bstr(w, b)); break;
    case VT_UNKNOWN_: case VT_DISPATCH_: WR32(v + 8, get_obj(w, b)); break;
    default: break;
    }
}

static int ct_is_obj(const ctype *t, int depth)       /* an interface pointer at this pointer depth */
{
    if ((t->vt == VT_UNKNOWN_ || t->vt == VT_DISPATCH_) && t->ptr == depth) return 1;
    if (t->vt == VT_USERDEFINED_ && t->ud == UD_IFACE && t->ptr == depth + 1) return 1;
    return 0;
}
static const uint8_t *ct_iid(const ctype *t)
{
    if (t->vt == VT_DISPATCH_) return IID_IDispatch_;
    if (t->vt == VT_USERDEFINED_ && t->ud == UD_IFACE) return tlb_iid(t->ti);
    return IID_IUnknown_;
}
/* the size of what a pointer parameter points at (1 level) */
static uint32_t ct_target_size(const ctype *t)
{
    if (t->vt == VT_VARIANT_) return 16;
    if (t->vt == VT_I2_ || t->vt == VT_BOOL_ || t->vt == VT_UI2_) return 2;
    if (t->vt == VT_I1_ || t->vt == VT_UI1_) return 1;
    if (t->vt == VT_R8_ || t->vt == VT_CY_ || t->vt == VT_DATE_ || t->vt == VT_I8_ || t->vt == VT_UI8_) return 8;
    if (t->vt == VT_USERDEFINED_ && t->ud == UD_GUID) return 16;
    return 4;
}

/* ============================================================ transport */
static int io_all(int fd, void *p, size_t n, int wr)
{
    uint8_t *q = p;
    while (n) {
        ssize_t k = wr ? write(fd, q, n) : read(fd, q, n);
        if (k < 0 && errno == EINTR) continue;
        if (k <= 0) return 0;
        q += k; n -= (size_t)k;
    }
    return 1;
}
static int msg_send(int fd, uint32_t kind, const cbuf *b)
{
    uint32_t h[2] = { (uint32_t)b->n, kind };
    return io_all(fd, h, 8, 1) && (!b->n || io_all(fd, b->d, b->n, 1));
}
static int msg_recv(int fd, uint32_t *kind, cbuf *b)
{
    uint32_t h[2];
    if (!io_all(fd, h, 8, 0)) return 0;
    b->n = 0; b->rd = 0;
    if (h[0] > (64u << 20)) return 0;
    if (b->cap < h[0]) { b->cap = h[0] + 64; b->d = realloc(b->d, b->cap); }
    if (h[0] && !io_all(fd, b->d, h[0], 0)) return 0;
    b->n = h[0];
    *kind = h[1];
    return 1;
}
static void serve_one(qwin *w, int fd, uint32_t kind, cbuf *in);

/* send a request and wait for its reply, serving the other side's requests meanwhile */
static int call_remote(qwin *w, int fd, uint32_t kind, const cbuf *req, cbuf *rep)
{
    if (fd < 0 || !msg_send(fd, kind, req)) return 0;
    for (;;) {
        uint32_t k;
        if (!msg_recv(fd, &k, rep)) { qw_log(w, "COM: the other process went away"); return 0; }
        if (k == M_REPLY) return 1;
        {
            cbuf in = *rep;
            rep->d = NULL; rep->cap = 0; rep->n = 0;
            serve_one(w, fd, k, &in);
            free(in.d);
        }
    }
}

/* ============================================================ proxy side */
static uint32_t proxy_vtable(qwin *w, int ti);
static uint32_t proxy_new(qwin *w, uint32_t remote, int ti)
{
    uint32_t o;
    if (g_nprx >= PRX_MAX) return 0;
    o = qw_alloc(w, 16);
    WR32(o, proxy_vtable(w, ti));
    WR32(o + 4, (uint32_t)g_nprx);
    g_prx[g_nprx].obj = o; g_prx[g_nprx].remote = remote; g_prx[g_nprx].ti = ti; g_prx[g_nprx].refs = 1; g_prx[g_nprx].fd = g_fd;
    g_nprx++;
    return o;
}
/* a call through a proxy: its thunk index says which interface and slot */
static uint32_t prx_call(qwin *w, uint32_t *a)
{
    uint32_t th = qw_cur_thunk - g_th_first;
    int ti = th < TH_MAX ? g_th[th].ti : -1003, slot = th < TH_MAX ? g_th[th].slot : 0, p = prx_of(w, a[0]);
    const cmeth *m;
    cbuf req = { 0 }, rep = { 0 };
    uint32_t hr = 0x80004005u, outs[CM_PARAMS];
    int q, ai = 1;
    if (p < 0) return 0x80004003u;                               /* E_POINTER */
    if (slot == 0) {                                             /* QueryInterface */
        uint8_t iid[16];
        int t2;
        guid_read(w, a[1], iid);
        if (!a[2]) return 0x80004003u;
        if (!memcmp(iid, IID_IUnknown_, 16) || !memcmp(iid, tlb_iid(g_prx[p].ti), 16)) { g_prx[p].refs++; WR32(a[2], a[0]); return 0; }
        cb_u32(&req, g_prx[p].remote); cb_put(&req, iid, 16);
        if (!call_remote(w, g_prx[p].fd, M_QI, &req, &rep)) { free(req.d); free(rep.d); WR32(a[2], 0); return 0x80004002u; }
        hr = cb_g32(&rep);
        t2 = tlb_find(iid);
        if (w->verbose) { char t[40]; guid_text(iid, t); qw_log(w, "COM: QueryInterface(object %u, %s) = %08x", g_prx[p].remote, t, hr); }
        if (!hr) {
            uint8_t tag = cb_g8(&rep);
            uint32_t id = cb_g32(&rep);
            WR32(a[2], tag ? proxy_new(w, id, t2 == -1 ? -1003 : t2) : 0);
            if (!RD32(a[2])) hr = 0x80004002u;
        } else WR32(a[2], 0);
        free(req.d); free(rep.d);
        return hr;
    }
    if (slot == 1) return (uint32_t)++g_prx[p].refs;             /* AddRef */
    if (slot == 2) return (uint32_t)(g_prx[p].refs > 0 ? --g_prx[p].refs : 0);   /* Release: locally */
    m = tlb_method(ti, slot);
    if (!m) {
        if (slot == 3) { if (a[1]) WR32(a[1], 0); return 0; }      /* IDispatch::GetTypeInfoCount */
        qw_log(w, "COM: slot %d of interface %d is not in the type library", slot, ti);
        return 0x80004001u;
    }
    if (w->verbose) qw_log(w, "COM: call %s slot %d (object %u)", ti >= 0 && ti < g_tlb.n ? g_tlb.ti[ti].name : "?", slot, g_prx[p].remote);
    cb_u32(&req, g_prx[p].remote); cb_put(&req, tlb_iid(ti), 16); cb_u32(&req, (uint32_t)slot);
    for (q = 0; q < m->np; q++) {
        const ctype *t = &m->p[q];
        uint32_t v = a[ai];
        outs[q] = v;
        if (ct_is_obj(t, 0)) put_obj(w, &req, v, ct_iid(t));            /* an interface pointer */
        else if (!t->ptr) {
            if (t->vt == VT_BSTR_) put_bstr(w, &req, v);
            else if (t->vt == VT_SAFEARRAY_) put_sa(w, &req, v);
            else if (t->vt == VT_VARIANT_) {
                uint32_t tmp = qw_alloc(w, 16), k;
                for (k = 0; k < 4; k++) WR32(tmp + k * 4, a[ai + k]);
                put_variant(w, &req, tmp);
                qw_free(w, tmp);
            } else if (ct_is_obj(t, 0)) put_obj(w, &req, v, ct_iid(t));
            else { int k; for (k = 0; k < ct_dwords(t); k++) cb_u32(&req, a[ai + k]); }
        } else {
            cb_u8(&req, v != 0);
            if (v && t->in) {
                if (ct_is_obj(t, 1)) put_obj(w, &req, RD32(v), ct_iid(t));
                else if (t->vt == VT_BSTR_ && t->ptr == 1) put_bstr(w, &req, RD32(v));
                else if (t->vt == VT_VARIANT_ && t->ptr == 1) put_variant(w, &req, v);
                else if (t->vt == VT_SAFEARRAY_ && t->ptr == 1) put_sa(w, &req, RD32(v));
                else if (t->ptr == 1 && !ct_is_obj(t, 0)) { uint32_t k, n = ct_target_size(t); for (k = 0; k < n; k++) cb_u8(&req, x86_rd8(C, v + k)); }
                else qw_log(w, "COM: in parameter %d of slot %d: type %d/%d not carried", q, slot, t->vt, t->ptr);
            }
        }
        ai += ct_dwords(t);
    }
    if (!call_remote(w, g_prx[p].fd, M_CALL, &req, &rep)) { free(req.d); free(rep.d); return 0x80010108u; }   /* RPC_E_DISCONNECTED */
    hr = cb_g32(&rep);
    for (q = 0; q < m->np; q++) {
        const ctype *t = &m->p[q];
        uint32_t v = outs[q];
        if (!t->ptr || !t->out || ct_is_obj(t, 0)) continue;
        if (!cb_g8(&rep)) continue;
        if (!v) { qw_log(w, "COM: out parameter %d of slot %d without a place for it", q, slot); break; }
        if (ct_is_obj(t, 1) || (t->vt == VT_VOID_ && t->ptr == 2)) WR32(v, get_obj(w, &rep));
        else if (t->vt == VT_BSTR_ && t->ptr == 1) WR32(v, get_bstr(w, &rep));
        else if (t->vt == VT_VARIANT_ && t->ptr == 1) get_variant(w, &rep, v);
        else if (t->vt == VT_SAFEARRAY_ && t->ptr == 1) WR32(v, get_sa(w, &rep));
        else { uint32_t k, n = ct_target_size(t); for (k = 0; k < n; k++) x86_wr8(C, v + k, cb_g8(&rep)); }
    }
    free(req.d); free(rep.d);
    return hr;
}
static uint32_t proxy_vtable(qwin *w, int ti)
{
    int i, n = tlb_slots(ti), s;
    uint32_t vt;
    for (i = 0; i < g_nvt; i++) if (g_vt[i].ti == ti) return g_vt[i].vt;
    vt = qw_alloc(w, (uint32_t)n * 4u);
    for (s = 0; s < n; s++) {
        qhle *e = calloc(1, sizeof(qhle));
        const cmeth *m = s >= 3 ? tlb_method(ti, s) : NULL;
        char name[48];
        uint32_t th;
        int nargs = 1, q;
        if (s == 0) nargs = 3;
        else if (s == 3) nargs = 2;
        else if (s == 4) nargs = 4;
        else if (s == 5) nargs = 6;
        else if (s == 6) nargs = 9;
        if (m) { nargs = 1; for (q = 0; q < m->np; q++) nargs += ct_dwords(&m->p[q]); }
        snprintf(name, sizeof(name), "COMproxy::%d::%d", ti, s);
        e->dll = "ole32"; e->name = strdup(name); e->nargs = nargs; e->fn = prx_call;
        th = qw_thunk_dyn(w, e, name);
        if (g_th_first == 0xFFFFFFFFu) g_th_first = th - QW_THUNK_BASE;
        if (th - QW_THUNK_BASE - g_th_first < TH_MAX) { g_th[th - QW_THUNK_BASE - g_th_first].ti = ti; g_th[th - QW_THUNK_BASE - g_th_first].slot = s; }
        WR32(vt + (uint32_t)s * 4u, th);
    }
    if (g_nvt < 256) { g_vt[g_nvt].ti = ti; g_vt[g_nvt].vt = vt; g_nvt++; }
    return vt;
}

/* ============================================================ stub side */
static void serve_one(qwin *w, int fd, uint32_t kind, cbuf *in)
{
    cbuf rep = { 0 };
    if (kind == M_CREATE) {
        uint8_t clsid[16], iid[16];
        uint32_t fac = 0, out = qw_alloc(w, 4), piid = qw_alloc(w, 16), hr, args[4];
        int i, ok;
        cb_get(in, clsid, 16); cb_get(in, iid, 16);
        for (i = 0; i < g_ncls; i++) if (!memcmp(g_cls[i].clsid, clsid, 16)) fac = g_cls[i].factory;
        WR32(out, 0);
        guid_write(w, piid, iid);
        if (fac) {
            args[0] = fac; args[1] = 0; args[2] = piid; args[3] = out;   /* IClassFactory::CreateInstance */
            hr = x86_call(C, RD32(RD32(fac) + 12), 4, args, &ok);
        } else hr = 0x80040154u;
        cb_u32(&rep, hr);
        if (!hr) { cb_u8(&rep, 1); cb_u32(&rep, exp_add(RD32(out), iid)); } else cb_u8(&rep, 0);
        qw_log(w, "COM: created an object for the client: %08x", hr);
        qw_free(w, out); qw_free(w, piid);
    } else if (kind == M_QI) {
        uint32_t id = cb_g32(in), out = qw_alloc(w, 4), piid = qw_alloc(w, 16), hr = 0x80004002u, args[3];
        uint8_t iid[16];
        int ok;
        cb_get(in, iid, 16);
        WR32(out, 0);
        guid_write(w, piid, iid);
        if (id && id <= (uint32_t)g_nexp) {
            uint32_t ptr = g_exp[id - 1].ptr;
            args[0] = ptr; args[1] = piid; args[2] = out;
            hr = x86_call(C, RD32(RD32(ptr)), 3, args, &ok);
        }
        if (!hr && !RD32(out)) hr = 0x80004002u;                     /* S_OK without an object: not usable */
        if (!hr && !exp_add(RD32(out), iid)) hr = 0x8007000Eu;
        cb_u32(&rep, hr);
        if (!hr && RD32(out)) { cb_u8(&rep, 1); cb_u32(&rep, exp_add(RD32(out), iid)); } else { cb_u8(&rep, 0); cb_u32(&rep, 0); }
        if (w->verbose) { char t[40]; guid_text(iid, t); qw_log(w, "COM: served QueryInterface(object %u, %s) = %08x", id, t, hr); }
        qw_free(w, out); qw_free(w, piid);
    } else if (kind == M_CALL) {
        uint32_t id = cb_g32(in), slot, ptr, args[CM_PARAMS * 4 + 1], hr, tmp[CM_PARAMS];
        uint8_t iid[16];
        int ti, q, na = 1, ok;
        const cmeth *m;
        cb_get(in, iid, 16);
        slot = cb_g32(in);
        ti = tlb_find(iid);
        m = tlb_method(ti, (int)slot);
        ptr = id && id <= (uint32_t)g_nexp ? g_exp[id - 1].ptr : 0;
        if (!ptr || !m) {
            qw_log(w, "COM: call to object %u slot %u: %s", id, slot, ptr ? "no such method" : "no such object");
            cb_u32(&rep, 0x80004001u);
            msg_send(fd, M_REPLY, &rep);
            free(rep.d);
            return;
        }
        args[0] = ptr;
        memset(tmp, 0, sizeof(tmp));
        for (q = 0; q < m->np; q++) {
            const ctype *t = &m->p[q];
            if (ct_is_obj(t, 0)) args[na++] = get_obj(w, in);
            else if (!t->ptr) {
                if (t->vt == VT_BSTR_) args[na++] = tmp[q] = get_bstr(w, in);
                else if (t->vt == VT_SAFEARRAY_) args[na++] = get_sa(w, in);
                else if (t->vt == VT_VARIANT_) {
                    uint32_t v = qw_alloc(w, 16), k;
                    get_variant(w, in, v);
                    for (k = 0; k < 4; k++) args[na++] = RD32(v + k * 4);
                    qw_free(w, v);
                } else if (ct_is_obj(t, 0)) args[na++] = get_obj(w, in);
                else { int k; for (k = 0; k < ct_dwords(t); k++) args[na++] = cb_g32(in); }
            } else {
                int present = cb_g8(in);
                uint32_t sz = (ct_is_obj(t, 1) || (t->vt == VT_VOID_ && t->ptr == 2)) ? 4 : (t->vt == VT_BSTR_ || t->vt == VT_SAFEARRAY_) ? 4 : ct_target_size(t);
                uint32_t mem = present ? qw_alloc(w, sz < 4 ? 4 : sz) : 0, k;
                if (mem) for (k = 0; k < sz; k += 4) WR32(mem + k, 0);
                if (present && t->in) {
                    if (ct_is_obj(t, 1)) WR32(mem, get_obj(w, in));
                    else if (t->vt == VT_BSTR_ && t->ptr == 1) WR32(mem, get_bstr(w, in));
                    else if (t->vt == VT_VARIANT_ && t->ptr == 1) get_variant(w, in, mem);
                    else if (t->vt == VT_SAFEARRAY_ && t->ptr == 1) WR32(mem, get_sa(w, in));
                    else for (k = 0; k < ct_target_size(t); k++) x86_wr8(C, mem + k, cb_g8(in));
                }
                tmp[q] = mem;
                args[na++] = mem;
            }
        }
        if (w->verbose) qw_log(w, "COM: serving %s slot %u", ti >= 0 ? g_tlb.ti[ti].name : "?", slot);
        hr = x86_call(C, RD32(RD32(ptr) + slot * 4u), na, args, &ok);
        if (w->verbose) qw_log(w, "COM: served %s slot %u: %08x", ti >= 0 ? g_tlb.ti[ti].name : "?", slot, hr);
        cb_u32(&rep, hr);
        for (q = 0; q < m->np; q++) {
            const ctype *t = &m->p[q];
            uint32_t mem = tmp[q];
            if (!t->ptr || !t->out || ct_is_obj(t, 0)) continue;
            cb_u8(&rep, mem != 0);
            if (!mem) continue;
            if (ct_is_obj(t, 1)) put_obj(w, &rep, RD32(mem), ct_iid(t));
            else if (t->vt == VT_VOID_ && t->ptr == 2) {
                uint8_t riid[16];
                const uint8_t *useiid = IID_IUnknown_;
                if (m->riid != 255 && tmp[m->riid]) { int k; for (k = 0; k < 16; k++) riid[k] = x86_rd8(C, tmp[m->riid] + (uint32_t)k); useiid = riid; }
                put_obj(w, &rep, RD32(mem), useiid);
            }
            else if (t->vt == VT_BSTR_ && t->ptr == 1) put_bstr(w, &rep, RD32(mem));
            else if (t->vt == VT_VARIANT_ && t->ptr == 1) put_variant(w, &rep, mem);
            else if (t->vt == VT_SAFEARRAY_ && t->ptr == 1) put_sa(w, &rep, RD32(mem));
            else { uint32_t k, n = ct_target_size(t); for (k = 0; k < n; k++) cb_u8(&rep, x86_rd8(C, mem + k)); }
        }
        (void)ok;
    } else {
        cb_u32(&rep, 0x80004001u);
    }
    msg_send(fd, M_REPLY, &rep);
    free(rep.d);
}

/* ============================================================ setup of the connection */
static void sock_path(qwin *w, const uint8_t *clsid, char *out, size_t n)
{
    char root[1024], cwd[512];
    uint32_t h = 2166136261u;
    size_t i;
    qw_fs_state(w, root, sizeof(root), cwd, sizeof(cwd));
    for (i = 0; root[i]; i++) h = (h ^ (uint8_t)root[i]) * 16777619u;
    for (i = 0; i < 16; i++) h = (h ^ clsid[i]) * 16777619u;
    snprintf(out, n, "/tmp/qrxcom-%08x.sock", h);
}
/* idle work: accept the client, serve what it sends */
static void com_poll(qwin *w)
{
    struct pollfd pf[2];
    int n = 0;
    if (g_listen < 0 && g_fd < 0) return;
    if (g_listen >= 0) { pf[n].fd = g_listen; pf[n].events = POLLIN; pf[n].revents = 0; n++; }
    if (g_fd >= 0) { pf[n].fd = g_fd; pf[n].events = POLLIN; pf[n].revents = 0; n++; }
    while (poll(pf, (nfds_t)n, 0) > 0) {
        int i, any = 0;
        for (i = 0; i < n; i++) {
            if (!pf[i].revents) continue;
            if (pf[i].fd == g_listen) {
                int c = accept(g_listen, NULL, NULL);
                if (c >= 0) { if (g_fd >= 0) close(g_fd); g_fd = c; qw_log(w, "COM: a client connected"); }
                return;
            } else {
                cbuf in = { 0 };
                uint32_t k;
                if (!msg_recv(g_fd, &k, &in)) {
                    qw_log(w, "COM: the client is gone; the server ends");
                    close(g_fd); g_fd = -1;
                    if (g_listen >= 0) w->exiting = 1;
                    free(in.d);
                    return;
                }
                serve_one(w, g_fd, k, &in);
                free(in.d);
                any = 1;
            }
        }
        if (!any) return;
    }
}
void (*qw_com_idle)(qwin *w);

/* CoRegisterClassObject in a server started with -Embedding */
void qw_com_register(qwin *w, uint32_t clsid_p, uint32_t factory)
{
    char path[108];
    struct sockaddr_un sa;
    uint8_t clsid[16];
    guid_read(w, clsid_p, clsid);
    if (g_ncls < 16) { memcpy(g_cls[g_ncls].clsid, clsid, 16); g_cls[g_ncls].factory = factory; g_ncls++; }
    {   /* keep the factory */
        uint32_t args[1] = { factory };
        int ok;
        x86_call(C, RD32(RD32(factory) + 4), 1, args, &ok);
    }
    {
        char host[1200];
        snprintf(host, sizeof(host), "%s", w->exe_path);
        load_exe_tlb(host);
    }
    if (g_listen >= 0) return;
    sock_path(w, clsid, path, sizeof(path));
    unlink(path);
    g_listen = socket(AF_UNIX, SOCK_STREAM, 0);
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", path);
    if (g_listen < 0 || bind(g_listen, (struct sockaddr *)&sa, sizeof(sa)) || listen(g_listen, 4)) {
        qw_log(w, "COM: cannot serve at %s", path);
        if (g_listen >= 0) close(g_listen);
        g_listen = -1;
        return;
    }
    qw_com_idle = com_poll;
    {
        char t[40]; guid_text(clsid, t);
        qw_log(w, "COM: serving class %s at %s (%d interfaces known)", t, path, g_tlb.n);
    }
}

/* CoCreateInstance of a LocalServer32 class: 0 when the class has none (the caller goes on) */
int qw_com_create_local(qwin *w, uint32_t clsid_p, uint32_t iid_p, uint32_t ppv, uint32_t *hr)
{
    uint8_t clsid[16], iid[16];
    char key[160], val[1024], exe[1024], host[1200], path[108], t[40];
    struct sockaddr_un sa;
    cbuf req = { 0 }, rep = { 0 };
    int tries;
    guid_read(w, clsid_p, clsid); guid_read(w, iid_p, iid);
    guid_text(clsid, t);
    snprintf(key, sizeof(key), "hkcr\\clsid\\%s\\localserver32", t);
    if (!qw_reg_read_str(key, "", val, sizeof(val))) return 0;
    {   /* the EXE: quoted, or up to ".exe" */
        const char *s = val;
        size_t i = 0;
        if (*s == '"') { s++; while (*s && *s != '"' && i + 1 < sizeof(exe)) exe[i++] = *s++; }
        else { const char *e = strstr(s, ".exe"); if (!e) e = strstr(s, ".EXE"); size_t L = e ? (size_t)(e - s) + 4 : strlen(s); if (L >= sizeof(exe)) L = sizeof(exe) - 1; memcpy(exe, s, L); i = L; }
        exe[i] = 0;
    }
    qw_fs_map(w, exe, host, sizeof(host));
    if (!load_exe_tlb(host)) qw_log(w, "COM: no type library in %s; calls carry raw values only", exe);
    sock_path(w, clsid, path, sizeof(path));
    memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof(sa.sun_path), "%s", path);
    if (g_fd < 0) {
        for (tries = 0; tries < 600; tries++) {
            int s = socket(AF_UNIX, SOCK_STREAM, 0);
            if (s >= 0 && !connect(s, (struct sockaddr *)&sa, sizeof(sa))) { g_fd = s; break; }
            if (s >= 0) close(s);
            if (tries == 0) {
                char cmd[1100];
                snprintf(cmd, sizeof(cmd), "\"%s\" -Embedding", exe);
                qw_log(w, "COM: starting the server %s for %s", exe, t);
                if (qw_proc_start_cmdline(w, cmd) < 0) { *hr = 0x80080005u; return 1; }   /* CO_E_SERVER_EXEC_FAILURE */
            }
            {
                struct timespec ts = { 0, 100 * 1000000L };
                nanosleep(&ts, NULL);
            }
        }
        if (g_fd < 0) { qw_log(w, "COM: the server for %s did not come up", t); *hr = 0x80080005u; return 1; }
        qw_com_idle = com_poll;
    }
    cb_put(&req, clsid, 16); cb_put(&req, iid, 16);
    if (!call_remote(w, g_fd, M_CREATE, &req, &rep)) { *hr = 0x80080005u; free(req.d); free(rep.d); return 1; }
    *hr = cb_g32(&rep);
    if (!*hr && cb_g8(&rep)) {
        uint32_t id = cb_g32(&rep);
        int ti = tlb_find(iid);
        WR32(ppv, proxy_new(w, id, ti == -1 ? -1003 : ti));
    } else WR32(ppv, 0);
    qw_log(w, "COM: CoCreateInstance(%s) in its own process: %08x", t, *hr);
    free(req.d); free(rep.d);
    return 1;
}
#else
void (*qw_com_idle)(qwin *w);
void qw_com_register(qwin *w, uint32_t clsid_p, uint32_t factory) { (void)w; (void)clsid_p; (void)factory; }
int qw_com_create_local(qwin *w, uint32_t clsid_p, uint32_t iid_p, uint32_t ppv, uint32_t *hr) { (void)w; (void)clsid_p; (void)iid_p; (void)ppv; (void)hr; return 0; }
#endif

/* a quick look at a type library (QRX_COM_DUMP=exe) */
void qw_com_dump(const char *host)
{
    int i, k, q;
    if (!load_exe_tlb(host)) { fprintf(stderr, "no type library\n"); return; }
    for (i = 0; i < g_tlb.n; i++) {
        char t[40];
        if (g_tlb.ti[i].kind != 3 && g_tlb.ti[i].kind != 4) continue;
        guid_text(g_tlb.ti[i].iid, t);
        fprintf(stderr, "ti %d %s base %d slots %d\n", i, t, g_tlb.ti[i].base, g_tlb.ti[i].slots);
        for (k = 0; k < g_tlb.ti[i].nm; k++) {
            const cmeth *m = &g_tlb.ti[i].m[k];
            fprintf(stderr, "   slot %d:", m->slot);
            for (q = 0; q < m->np; q++) fprintf(stderr, " %s%s%d/%d/u%d", m->p[q].in ? "i" : "", m->p[q].out ? "o" : "", m->p[q].vt, m->p[q].ptr, m->p[q].ud);
            if (m->riid != 255) fprintf(stderr, " riid=%d", m->riid);
            fprintf(stderr, "\n");
        }
    }
}
