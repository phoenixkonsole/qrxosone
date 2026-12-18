/* QRX OS One - qrx-win32: structured storage (compound files) in memory.
 *
 * StgCreateDocfile and StgOpenStorage give an IStorage whose streams and sub-storages live in
 * host memory for the life of the process: enough for programs that keep a log or settings in
 * one while they run (InstallShield 6 writes its uninstall log so). Nothing reaches the disk.
 * StgOpenStorage finds what this process created, or reads a compound file from the disk
 * (version 3 and 4, 512- and 4096-byte sectors): Windows Installer packages are such files.
 * Element names are kept in UTF-16, MSI encodes its table names above U+3800. */
#include "qrxwin.h"
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdio.h>

#define FN(name) static uint32_t name(qwin *w, uint32_t *a)
#define C (&w->cpu)
#define RD32(x) x86_rd32(C, (x))
#define WR32(x, v) x86_wr32(C, (x), (v))
#define UNUSED (void)w; (void)a

typedef struct snode {
    uint16_t name[33];
    uint8_t clsid[16];
    int is_stream;
    uint8_t *data;
    uint32_t size, cap;
    struct snode *child, *next, *parent;
} snode;
typedef struct { snode *n; uint32_t pos; } sobj;      /* an open stream (pos) or storage */
#define SOBJ_MAX 1024
static sobj g_so[SOBJ_MAX];
static int g_nso;
static snode *g_roots[64];
static char g_root_names[64][260];
static int g_nroots;

static void rd_wname16(qwin *w, uint32_t p, uint16_t *out, size_t n)
{
    size_t i;
    for (i = 0; i + 1 < n && p; i++) { uint16_t c = x86_rd16(C, p + (uint32_t)i * 2u); if (!c) break; out[i] = c; }
    out[i] = 0;
}
static int wname_eq(const uint16_t *x, const uint16_t *y)
{
    for (;; x++, y++) {
        uint16_t p = *x, q = *y;
        if (p >= 'a' && p <= 'z') p -= 32;
        if (q >= 'a' && q <= 'z') q -= 32;
        if (p != q) return 0;
        if (!p) return 1;
    }
}
static void rd_wname(qwin *w, uint32_t p, char *out, size_t n)
{
    size_t i;
    for (i = 0; i + 1 < n && p; i++) { uint16_t c = x86_rd16(C, p + (uint32_t)i * 2u); if (!c) break; out[i] = (char)(c < 128 ? c : '?'); }
    out[i] = 0;
}
static uint32_t vt_storage, vt_stream;
static uint32_t so_new(qwin *w, snode *n, int stream)
{
    uint32_t o;
    if (g_nso >= SOBJ_MAX) return 0;
    o = qw_alloc(w, 8);
    WR32(o, stream ? vt_stream : vt_storage);
    WR32(o + 4, (uint32_t)g_nso);
    g_so[g_nso].n = n; g_so[g_nso].pos = 0;
    g_nso++;
    return o;
}
static sobj *so_of(qwin *w, uint32_t o) { uint32_t i = o ? RD32(o + 4) : SOBJ_MAX; return i < (uint32_t)g_nso ? &g_so[i] : NULL; }
static snode *node_find(snode *dir, const uint16_t *name)
{
    snode *c;
    for (c = dir->child; c; c = c->next) if (wname_eq(c->name, name)) return c;
    return NULL;
}
static snode *node_add(snode *dir, const uint16_t *name, int stream)
{
    snode *c = calloc(1, sizeof(snode));
    memcpy(c->name, name, sizeof(c->name));
    c->name[32] = 0;
    c->is_stream = stream;
    c->parent = dir;
    c->next = dir->child;
    dir->child = c;
    return c;
}

FN(st_QI) { if (a[2]) WR32(a[2], a[0]); UNUSED; return 0; }
FN(st_AddRef) { UNUSED; return 1; }
FN(st_Release) { UNUSED; return 0; }
FN(st_ok) { UNUSED; return 0; }
FN(st_notimpl) { UNUSED; return 0x80004001u; }
/* IStorage::CreateStream(this, name, mode, 0, 0, out) / CreateStorage the same */
static uint32_t create_elem(qwin *w, uint32_t *a, int stream)
{
    sobj *s = so_of(w, a[0]);
    uint16_t name[33];
    snode *n;
    if (!s) return 0x80030006u;                                  /* STG_E_INVALIDHANDLE */
    rd_wname16(w, a[1], name, 33);
    n = node_find(s->n, name);
    if (n && n->is_stream == stream) { if (stream) n->size = 0; }
    else if (!n) n = node_add(s->n, name, stream);
    else return 0x80030050u;                                     /* STG_E_FILEALREADYEXISTS */
    WR32(a[5], so_new(w, n, stream));
    return 0;
}
FN(st_CreateStream) { return create_elem(w, a, 1); }
FN(st_CreateStorage) { return create_elem(w, a, 0); }
static uint32_t open_elem(qwin *w, uint32_t *a, int stream, uint32_t out)
{
    sobj *s = so_of(w, a[0]);
    uint16_t name[33];
    snode *n;
    if (!s) return 0x80030006u;
    rd_wname16(w, a[1], name, 33);
    n = node_find(s->n, name);
    if (!n || n->is_stream != stream) { WR32(out, 0); return 0x80030002u; }   /* STG_E_FILENOTFOUND */
    WR32(out, so_new(w, n, stream));
    return 0;
}
FN(st_OpenStream) { return open_elem(w, a, 1, a[5]); }           /* (this, name, 0, mode, 0, out) */
FN(st_OpenStorage) { return open_elem(w, a, 0, a[6]); }          /* (this, name, priority, mode, exclude, 0, out) */
FN(st_DestroyElement) {
    sobj *s = so_of(w, a[0]);
    uint16_t name[33];
    snode **pp;
    if (!s) return 0x80030006u;
    rd_wname16(w, a[1], name, 33);
    for (pp = &s->n->child; *pp; pp = &(*pp)->next) if (wname_eq((*pp)->name, name)) { *pp = (*pp)->next; return 0; }
    return 0x80030002u;
}
/* STATSTG: name (CoTaskMemAlloc'd unless STATFLAG_NONAME), type, size, times, mode, locks, clsid */
static void write_statstg(qwin *w, uint32_t p, const snode *n, int with_name)
{
    uint32_t i, L, m = 0;
    for (i = 0; i < 72; i += 4) WR32(p + i, 0);
    if (with_name) {
        for (L = 0; n->name[L]; L++) {}
        if ((m = qw_alloc(w, L * 2u + 2u)) != 0) for (i = 0; i <= L; i++) x86_wr16(C, m + i * 2u, n->name[i]);
    }
    WR32(p, m);
    WR32(p + 4, n->is_stream ? 2 : 1);                           /* STGTY_STREAM / STGTY_STORAGE */
    WR32(p + 8, n->size);
    WR32(p + 40, 0x10);                                          /* STGM_SHARE_EXCLUSIVE */
    for (i = 0; i < 16; i++) x86_wr8(C, p + 48 + i, n->clsid[i]);
}
FN(st_Stat) { sobj *s = so_of(w, a[0]); if (!s) return 0x80030006u; write_statstg(w, a[1], s->n, !(a[2] & 1)); return 0; }
FN(st_SetClass) { sobj *s = so_of(w, a[0]); uint32_t i; if (!s) return 0x80030006u; for (i = 0; i < 16; i++) s->n->clsid[i] = x86_rd8(C, a[1] + i); return 0; }

/* IEnumSTATSTG over a storage's elements: the object keeps the storage node and the position */
static uint32_t vt_enum;
FN(st_EnumElements) {                                            /* (this, 0, 0, 0, out) */
    sobj *s = so_of(w, a[0]);
    uint32_t o;
    if (!s) return 0x80030006u;
    o = so_new(w, s->n, 0);
    if (!o) return 0x80030008u;
    WR32(o, vt_enum);
    WR32(a[4], o);
    return 0;
}
static snode *enum_at(snode *dir, uint32_t k) { snode *c = dir->child; while (c && k--) c = c->next; return c; }
FN(en_Next) {                                                    /* (this, count, out STATSTG[], fetched) */
    sobj *s = so_of(w, a[0]);
    uint32_t got = 0;
    snode *c;
    if (!s) return 0x80030006u;
    while (got < a[1] && (c = enum_at(s->n, s->pos)) != NULL) { write_statstg(w, a[2] + got * 72u, c, 1); got++; s->pos++; }
    if (a[3]) WR32(a[3], got);
    return got == a[1] ? 0 : 1;
}
FN(en_Skip) { sobj *s = so_of(w, a[0]); if (!s) return 0x80030006u; s->pos += a[1]; return enum_at(s->n, s->pos) ? 0 : 1; }
FN(en_Reset) { sobj *s = so_of(w, a[0]); if (!s) return 0x80030006u; s->pos = 0; return 0; }
FN(en_Clone) { sobj *s = so_of(w, a[0]); uint32_t o; if (!s) return 0x80030006u; o = so_new(w, s->n, 0); if (!o) return 0x80030008u; WR32(o, vt_enum); g_so[RD32(o + 4)].pos = s->pos; WR32(a[1], o); return 0; }

/* IStream */
FN(sm_Read) {                                                    /* (this, pv, cb, pcbRead) */
    sobj *s = so_of(w, a[0]);
    uint32_t n, i;
    if (!s) return 0x80030006u;
    n = s->pos < s->n->size ? s->n->size - s->pos : 0;
    if (n > a[2]) n = a[2];
    for (i = 0; i < n; i++) x86_wr8(C, a[1] + i, s->n->data[s->pos + i]);
    s->pos += n;
    if (a[3]) WR32(a[3], n);
    return n < a[2] ? 1u : 0u;                                   /* S_FALSE at the end */
}
static int grow(snode *n, uint32_t size)
{
    if (size > n->cap) {
        uint32_t c = size * 2 + 256;
        uint8_t *d = realloc(n->data, c);
        if (!d) return 0;
        memset(d + n->cap, 0, c - n->cap);
        n->data = d; n->cap = c;
    }
    if (size > n->size) n->size = size;
    return 1;
}
FN(sm_Write) {                                                   /* (this, pv, cb, pcbWritten) */
    sobj *s = so_of(w, a[0]);
    uint32_t i;
    if (!s) return 0x80030006u;
    if (!grow(s->n, s->pos + a[2])) return 0x80030008u;          /* STG_E_INSUFFICIENTMEMORY */
    for (i = 0; i < a[2]; i++) s->n->data[s->pos + i] = x86_rd8(C, a[1] + i);
    s->pos += a[2];
    if (a[3]) WR32(a[3], a[2]);
    return 0;
}
FN(sm_Seek) {                                                    /* (this, move lo, move hi, origin, newpos) */
    sobj *s = so_of(w, a[0]);
    int64_t mv = (int64_t)((uint64_t)a[2] << 32 | a[1]), base;
    if (!s) return 0x80030006u;
    base = a[3] == 0 ? 0 : a[3] == 1 ? (int64_t)s->pos : (int64_t)s->n->size;
    if (base + mv < 0) return 0x80030019u;                       /* STG_E_INVALIDFUNCTION */
    s->pos = (uint32_t)(base + mv);
    if (a[4]) { WR32(a[4], s->pos); WR32(a[4] + 4, 0); }
    return 0;
}
FN(sm_SetSize) {                                                 /* (this, size lo, size hi) */
    sobj *s = so_of(w, a[0]);
    if (!s) return 0x80030006u;
    if (a[1] > s->n->size) { if (!grow(s->n, a[1])) return 0x80030008u; }
    else s->n->size = a[1];
    return 0;
}
FN(sm_Clone) { sobj *s = so_of(w, a[0]); uint32_t o; if (!s) return 0x80030006u; o = so_new(w, s->n, 1); if (o) g_so[RD32(o + 4)].pos = s->pos; WR32(a[1], o); return 0; }

static void vtables(qwin *w)
{
    static const char *const sg[] = { "IStorage::QueryInterface", "IStorage::AddRef", "IStorage::Release", "IStorage::CreateStream",
        "IStorage::OpenStream", "IStorage::CreateStorage", "IStorage::OpenStorage", "IStorage::CopyTo", "IStorage::MoveElementTo",
        "IStorage::Commit", "IStorage::Revert", "IStorage::EnumElements", "IStorage::DestroyElement", "IStorage::RenameElement",
        "IStorage::SetElementTimes", "IStorage::SetClass", "IStorage::SetStateBits", "IStorage::Stat" };
    static const char *const sm[] = { "IStream::QueryInterface", "IStream::AddRef", "IStream::Release", "IStream::Read",
        "IStream::Write", "IStream::Seek", "IStream::SetSize", "IStream::CopyTo", "IStream::Commit", "IStream::Revert",
        "IStream::LockRegion", "IStream::UnlockRegion", "IStream::Stat", "IStream::Clone" };
    static const char *const se[] = { "IEnumSTATSTG::QueryInterface", "IEnumSTATSTG::AddRef", "IEnumSTATSTG::Release",
        "IEnumSTATSTG::Next", "IEnumSTATSTG::Skip", "IEnumSTATSTG::Reset", "IEnumSTATSTG::Clone" };
    uint32_t i;
    if (vt_storage) return;
    vt_enum = qw_alloc(w, sizeof(se) / sizeof(se[0]) * 4u);
    for (i = 0; i < sizeof(se) / sizeof(se[0]); i++) WR32(vt_enum + i * 4u, qw_thunk(w, "ole32", se[i]));
    vt_storage = qw_alloc(w, sizeof(sg) / sizeof(sg[0]) * 4u);
    for (i = 0; i < sizeof(sg) / sizeof(sg[0]); i++) WR32(vt_storage + i * 4u, qw_thunk(w, "ole32", sg[i]));
    vt_stream = qw_alloc(w, sizeof(sm) / sizeof(sm[0]) * 4u);
    for (i = 0; i < sizeof(sm) / sizeof(sm[0]); i++) WR32(vt_stream + i * 4u, qw_thunk(w, "ole32", sm[i]));
}
static snode *root_of(const char *file, int create)
{
    int i;
    for (i = 0; i < g_nroots; i++) if (!strcasecmp(g_root_names[i], file)) return g_roots[i];
    if (!create || g_nroots >= 64) return NULL;
    g_roots[g_nroots] = calloc(1, sizeof(snode));
    snprintf(g_root_names[g_nroots], sizeof(g_root_names[0]), "%s", file);
    return g_roots[g_nroots++];
}
FN(st_StgCreateDocfile) {                                        /* (name, mode, 0, out) */
    char name[260];
    snode *r;
    vtables(w);
    rd_wname(w, a[0], name, sizeof(name));
    r = root_of(a[0] ? name : "", 1);
    r->child = NULL;                                             /* STGM_CREATE: a new one */
    WR32(a[3], so_new(w, r, 0));
    if (w->verbose) qw_log(w, "StgCreateDocfile(%s): kept in memory", name);
    return 0;
}
/* ---- compound files on the disk */
typedef struct { uint8_t *f; size_t n; uint32_t ssz, mssz, cutoff, *fat, nfat, *mfat, nmfat; uint8_t *ministream; uint32_t nmini; } cfb;
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static const uint8_t *cfb_sec(cfb *c, uint32_t s) { size_t o = ((size_t)s + 1) * c->ssz; return o + c->ssz <= c->n ? c->f + o : NULL; }
/* a chain of big sectors into one buffer; *len bytes (or the whole chain when len is 0) */
static uint8_t *cfb_chain(cfb *c, uint32_t s, uint32_t len, uint32_t *got)
{
    uint32_t cap = len ? len : 0, have = 0, guard = 0;
    uint8_t *b = NULL;
    while (s < 0xFFFFFFFAu && s < c->nfat && guard++ < 0x400000u) {
        const uint8_t *p = cfb_sec(c, s);
        uint32_t k = c->ssz;
        if (!p) break;
        if (len && have + k > len) k = len - have;
        if (have + k > cap || !b) { uint8_t *nb; cap = (have + k) * 2u + c->ssz; if (len && cap < len) cap = len; nb = realloc(b, cap); if (!nb) { free(b); return NULL; } b = nb; }
        memcpy(b + have, p, k);
        have += k;
        if (len && have >= len) break;
        s = c->fat[s];
    }
    if (got) *got = have;
    return b ? b : calloc(1, 1);
}
static uint8_t *cfb_mini(cfb *c, uint32_t s, uint32_t len)
{
    uint8_t *b = malloc(len ? len : 1);
    uint32_t have = 0, guard = 0;
    if (!b) return NULL;
    while (have < len && s < c->nmfat && guard++ < 0x400000u) {
        uint32_t k = c->mssz, o = s * c->mssz;
        if (have + k > len) k = len - have;
        if (o + k > c->nmini) break;
        memcpy(b + have, c->ministream + o, k);
        have += k;
        s = c->mfat[s];
    }
    if (have < len) memset(b + have, 0, len - have);
    return b;
}
static void cfb_tree(cfb *c, const uint8_t *dir, uint32_t ndir, uint32_t id, snode *parent, int depth)
{
    const uint8_t *e;
    snode *n;
    uint32_t i, L, type, start, size;
    if (id >= ndir || depth > 64) return;
    e = dir + id * 128u;
    cfb_tree(c, dir, ndir, le32(e + 68), parent, depth + 1);     /* left sibling */
    type = e[66];
    L = (uint32_t)(e[64] | e[65] << 8) / 2u;
    n = calloc(1, sizeof(snode));
    for (i = 0; i + 1 < L && i < 32; i++) n->name[i] = (uint16_t)(e[i * 2] | e[i * 2 + 1] << 8);
    memcpy(n->clsid, e + 80, 16);
    n->is_stream = type == 2;
    n->parent = parent;
    n->next = parent->child;
    parent->child = n;
    if (type == 2) {
        start = le32(e + 116); size = le32(e + 120);
        n->data = size < c->cutoff ? cfb_mini(c, start, size) : cfb_chain(c, start, size, NULL);
        n->size = n->cap = n->data ? size : 0;
    } else if (type == 1) cfb_tree(c, dir, ndir, le32(e + 76), n, depth + 1);
    cfb_tree(c, dir, ndir, le32(e + 72), parent, depth + 1);     /* right sibling */
}
/* the elements are kept in the order of the file's tree (sorted), the list is built reversed */
static void reverse_children(snode *d)
{
    snode *p = NULL, *c = d->child, *nx;
    while (c) { nx = c->next; c->next = p; p = c; if (!c->is_stream) reverse_children(c); c = nx; }
    d->child = p;
}
static snode *cfb_load(qwin *w, const char *winname)
{
    static const uint8_t sig[8] = { 0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1 };
    char host[1200];
    FILE *f;
    long fl;
    cfb c;
    uint32_t i, k, nfs, *difat = NULL, ndifat = 0, ds, ndir, dirlen;
    uint8_t *dir;
    snode *r = NULL;
    memset(&c, 0, sizeof(c));
    qw_fs_map(w, winname, host, sizeof(host));
    if (!(f = fopen(host, "rb"))) return NULL;
    fseek(f, 0, SEEK_END); fl = ftell(f); fseek(f, 0, SEEK_SET);
    if (fl < 512 || !(c.f = malloc((size_t)fl))) { fclose(f); return NULL; }
    c.n = fread(c.f, 1, (size_t)fl, f);
    fclose(f);
    if (c.n < 512 || memcmp(c.f, sig, 8)) goto out;
    c.ssz = 1u << (c.f[30] | c.f[31] << 8);
    c.mssz = 1u << (c.f[32] | c.f[33] << 8);
    if (c.ssz != 512 && c.ssz != 4096) goto out;
    c.cutoff = le32(c.f + 56);
    nfs = le32(c.f + 44);
    /* the DIFAT: 109 entries in the header, then a chain of DIFAT sectors */
    difat = malloc(((size_t)nfs + 109) * 4u);
    if (!difat) goto out;
    for (i = 0; i < 109 && ndifat < nfs; i++) difat[ndifat++] = le32(c.f + 76 + i * 4);
    {
        uint32_t ds2 = le32(c.f + 68), guard = 0;
        while (ndifat < nfs && ds2 < 0xFFFFFFFAu && guard++ < 100000u) {
            const uint8_t *p = cfb_sec(&c, ds2);
            if (!p) break;
            for (k = 0; k + 1 < c.ssz / 4u && ndifat < nfs; k++) difat[ndifat++] = le32(p + k * 4);
            ds2 = le32(p + c.ssz - 4);
        }
    }
    c.nfat = ndifat * (c.ssz / 4u);
    if (!(c.fat = malloc((size_t)c.nfat * 4u + 4u))) goto out;
    for (i = 0; i < ndifat; i++) {
        const uint8_t *p = cfb_sec(&c, difat[i]);
        for (k = 0; k < c.ssz / 4u; k++) c.fat[i * (c.ssz / 4u) + k] = p ? le32(p + k * 4) : 0xFFFFFFFEu;
    }
    ds = le32(c.f + 48);
    dir = cfb_chain(&c, ds, 0, &dirlen);
    if (!dir || dirlen < 128) { free(dir); goto out; }
    ndir = dirlen / 128u;
    {   /* the mini FAT and the mini stream (the root entry's data) */
        uint32_t ml, msl;
        uint8_t *mf = le32(c.f + 64) ? cfb_chain(&c, le32(c.f + 60), 0, &ml) : NULL;
        c.nmfat = mf ? ml / 4u : 0;
        c.mfat = malloc((size_t)c.nmfat * 4u + 4u);
        for (i = 0; i < c.nmfat; i++) c.mfat[i] = le32(mf + i * 4);
        free(mf);
        msl = le32(dir + 120);
        c.ministream = le32(dir + 116) < 0xFFFFFFFAu ? cfb_chain(&c, le32(dir + 116), msl, &c.nmini) : NULL;
    }
    r = calloc(1, sizeof(snode));
    memcpy(r->clsid, dir + 80, 16);
    cfb_tree(&c, dir, ndir, le32(dir + 76), r, 0);
    reverse_children(r);
    free(dir);
    if (w->verbose) qw_log(w, "StgOpenStorage(%s): compound file, %u directory entries", winname, ndir);
out:
    free(difat); free(c.fat); free(c.mfat); free(c.ministream); free(c.f);
    return r;
}
FN(st_StgOpenStorage) {                                          /* (name, priority, mode, exclude, 0, out) */
    char name[260];
    snode *r;
    vtables(w);
    rd_wname(w, a[0], name, sizeof(name));
    r = root_of(name, 0);
    if (!r && (r = cfb_load(w, name)) != NULL && g_nroots < 64) {
        g_roots[g_nroots] = r;
        snprintf(g_root_names[g_nroots], sizeof(g_root_names[0]), "%s", name);
        g_nroots++;
    }
    if (!r) { WR32(a[5], 0); return 0x80030002u; }
    WR32(a[5], so_new(w, r, 0));
    return 0;
}
FN(st_StgIsStorageFile) {
    static const uint8_t sig[8] = { 0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1 };
    char name[260], host[1200];
    uint8_t h[8];
    FILE *f;
    int ok = 0;
    rd_wname(w, a[0], name, sizeof(name));
    if (root_of(name, 0)) return 0;
    qw_fs_map(w, name, host, sizeof(host));
    if ((f = fopen(host, "rb")) != NULL) { ok = fread(h, 1, 8, f) == 8 && !memcmp(h, sig, 8); fclose(f); }
    return ok ? 0 : 1;
}

/* CreateStreamOnHGlobal(hglobal, delete, out): a stream in host memory; its bytes come back as
   a new global block from GetHGlobalFromStream */
FN(st_CreateStreamOnHGlobal) {
    snode *n = calloc(1, sizeof(snode));
    vtables(w);
    n->is_stream = 1;
    /* over the block's bytes: OleLoadPicture and the VB6 runtime hand over pictures this way */
    if (a[0]) {
        const qhle *gs = qw_find_hle("kernel32", "GlobalSize"), *gl = qw_find_hle("kernel32", "GlobalLock"), *gu = qw_find_hle("kernel32", "GlobalUnlock");
        uint32_t b[1] = { a[0] }, sz = gs ? gs->fn(w, b) : 0, p, i;
        b[0] = a[0]; p = sz && gl ? gl->fn(w, b) : 0;
        if (p && sz && (n->data = malloc(sz)) != NULL) {
            for (i = 0; i < sz; i++) n->data[i] = x86_rd8(C, p + i);
            n->size = n->cap = sz;
        }
        if (p && gu) { b[0] = a[0]; gu->fn(w, b); }
    }
    WR32(a[2], so_new(w, n, 1));
    return 0;
}
FN(st_GetHGlobalFromStream) {                                    /* (stream, out hglobal) */
    sobj *s = so_of(w, a[0]);
    uint32_t m, i;
    if (!s) return 0x80070057u;
    m = qw_alloc(w, s->n->size ? s->n->size : 1);
    for (i = 0; i < s->n->size; i++) x86_wr8(C, m + i, s->n->data[i]);
    WR32(a[1], m);
    return 0;
}
const qhle qw_storage_hle[] = {
    { "ole32", "CreateStreamOnHGlobal", 3, st_CreateStreamOnHGlobal }, { "ole32", "GetHGlobalFromStream", 2, st_GetHGlobalFromStream },
    { "ole32", "StgCreateDocfile", 4, st_StgCreateDocfile }, { "ole32", "StgOpenStorage", 6, st_StgOpenStorage },
    { "ole32", "StgIsStorageFile", 1, st_StgIsStorageFile },
    { "ole32", "IStorage::QueryInterface", 3, st_QI }, { "ole32", "IStorage::AddRef", 1, st_AddRef }, { "ole32", "IStorage::Release", 1, st_Release },
    { "ole32", "IStorage::CreateStream", 6, st_CreateStream }, { "ole32", "IStorage::OpenStream", 6, st_OpenStream },
    { "ole32", "IStorage::CreateStorage", 6, st_CreateStorage }, { "ole32", "IStorage::OpenStorage", 7, st_OpenStorage },
    { "ole32", "IStorage::CopyTo", 5, st_notimpl }, { "ole32", "IStorage::MoveElementTo", 5, st_notimpl },
    { "ole32", "IStorage::Commit", 2, st_ok }, { "ole32", "IStorage::Revert", 1, st_ok }, { "ole32", "IStorage::EnumElements", 5, st_EnumElements },
    { "ole32", "IStorage::DestroyElement", 2, st_DestroyElement }, { "ole32", "IStorage::RenameElement", 3, st_notimpl },
    { "ole32", "IStorage::SetElementTimes", 5, st_ok }, { "ole32", "IStorage::SetClass", 2, st_SetClass }, { "ole32", "IStorage::SetStateBits", 3, st_ok },
    { "ole32", "IStorage::Stat", 3, st_Stat },
    { "ole32", "IStream::QueryInterface", 3, st_QI }, { "ole32", "IStream::AddRef", 1, st_AddRef }, { "ole32", "IStream::Release", 1, st_Release },
    { "ole32", "IStream::Read", 4, sm_Read }, { "ole32", "IStream::Write", 4, sm_Write }, { "ole32", "IStream::Seek", 5, sm_Seek },
    { "ole32", "IStream::SetSize", 3, sm_SetSize }, { "ole32", "IStream::CopyTo", 6, st_notimpl }, { "ole32", "IStream::Commit", 2, st_ok },
    { "ole32", "IStream::Revert", 1, st_ok }, { "ole32", "IStream::LockRegion", 6, st_ok }, { "ole32", "IStream::UnlockRegion", 6, st_ok },
    { "ole32", "IStream::Stat", 3, st_Stat }, { "ole32", "IStream::Clone", 2, sm_Clone },
    { "ole32", "IEnumSTATSTG::QueryInterface", 3, st_QI }, { "ole32", "IEnumSTATSTG::AddRef", 1, st_AddRef }, { "ole32", "IEnumSTATSTG::Release", 1, st_Release },
    { "ole32", "IEnumSTATSTG::Next", 4, en_Next }, { "ole32", "IEnumSTATSTG::Skip", 2, en_Skip }, { "ole32", "IEnumSTATSTG::Reset", 1, en_Reset },
    { "ole32", "IEnumSTATSTG::Clone", 2, en_Clone },
    { NULL, NULL, 0, NULL }
};
