/* QRX OS One - qrx-win32: structured storage (compound files) in memory.
 *
 * StgCreateDocfile and StgOpenStorage give an IStorage whose streams and sub-storages live in
 * host memory for the life of the process: enough for programs that keep a log or settings in
 * one while they run (InstallShield 6 writes its uninstall log so). Nothing reaches the disk;
 * StgOpenStorage finds only what this process created. */
#include "qrxwin.h"
#include <stdlib.h>
#include <string.h>

#define FN(name) static uint32_t name(qwin *w, uint32_t *a)
#define C (&w->cpu)
#define RD32(x) x86_rd32(C, (x))
#define WR32(x, v) x86_wr32(C, (x), (v))
#define UNUSED (void)w; (void)a

typedef struct snode {
    char name[64];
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
static snode *node_find(snode *dir, const char *name)
{
    snode *c;
    for (c = dir->child; c; c = c->next) if (!strcasecmp(c->name, name)) return c;
    return NULL;
}
static snode *node_add(snode *dir, const char *name, int stream)
{
    snode *c = calloc(1, sizeof(snode));
    snprintf(c->name, sizeof(c->name), "%s", name);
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
    char name[64];
    snode *n;
    if (!s) return 0x80030006u;                                  /* STG_E_INVALIDHANDLE */
    rd_wname(w, a[1], name, sizeof(name));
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
    char name[64];
    snode *n;
    if (!s) return 0x80030006u;
    rd_wname(w, a[1], name, sizeof(name));
    n = node_find(s->n, name);
    if (!n || n->is_stream != stream) { WR32(out, 0); return 0x80030002u; }   /* STG_E_FILENOTFOUND */
    WR32(out, so_new(w, n, stream));
    return 0;
}
FN(st_OpenStream) { return open_elem(w, a, 1, a[5]); }           /* (this, name, 0, mode, 0, out) */
FN(st_OpenStorage) { return open_elem(w, a, 0, a[6]); }          /* (this, name, priority, mode, exclude, 0, out) */
FN(st_DestroyElement) {
    sobj *s = so_of(w, a[0]);
    char name[64];
    snode **pp;
    if (!s) return 0x80030006u;
    rd_wname(w, a[1], name, sizeof(name));
    for (pp = &s->n->child; *pp; pp = &(*pp)->next) if (!strcasecmp((*pp)->name, name)) { *pp = (*pp)->next; return 0; }
    return 0x80030002u;
}
static void write_statstg(qwin *w, uint32_t p, const snode *n)
{
    uint32_t i;
    for (i = 0; i < 72; i += 4) WR32(p + i, 0);
    WR32(p + 4, n->is_stream ? 2 : 1);                           /* STGTY_STREAM / STGTY_STORAGE */
    WR32(p + 8, n->size);
}
FN(st_Stat) { sobj *s = so_of(w, a[0]); if (!s) return 0x80030006u; write_statstg(w, a[1], s->n); return 0; }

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
    uint32_t i;
    if (vt_storage) return;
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
FN(st_StgOpenStorage) {                                          /* (name, priority, mode, exclude, 0, out) */
    char name[260];
    snode *r;
    vtables(w);
    rd_wname(w, a[0], name, sizeof(name));
    r = root_of(name, 0);
    if (!r) { WR32(a[5], 0); return 0x80030002u; }
    WR32(a[5], so_new(w, r, 0));
    return 0;
}
FN(st_StgIsStorageFile) { char name[260]; (void)a; rd_wname(w, a[0], name, sizeof(name)); return root_of(name, 0) ? 0 : 1; }

/* CreateStreamOnHGlobal(hglobal, delete, out): a stream in host memory; its bytes come back as
   a new global block from GetHGlobalFromStream */
FN(st_CreateStreamOnHGlobal) {
    snode *n = calloc(1, sizeof(snode));
    vtables(w);
    n->is_stream = 1;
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
    { "ole32", "IStorage::Commit", 2, st_ok }, { "ole32", "IStorage::Revert", 1, st_ok }, { "ole32", "IStorage::EnumElements", 5, st_notimpl },
    { "ole32", "IStorage::DestroyElement", 2, st_DestroyElement }, { "ole32", "IStorage::RenameElement", 3, st_notimpl },
    { "ole32", "IStorage::SetElementTimes", 5, st_ok }, { "ole32", "IStorage::SetClass", 2, st_ok }, { "ole32", "IStorage::SetStateBits", 3, st_ok },
    { "ole32", "IStorage::Stat", 3, st_Stat },
    { "ole32", "IStream::QueryInterface", 3, st_QI }, { "ole32", "IStream::AddRef", 1, st_AddRef }, { "ole32", "IStream::Release", 1, st_Release },
    { "ole32", "IStream::Read", 4, sm_Read }, { "ole32", "IStream::Write", 4, sm_Write }, { "ole32", "IStream::Seek", 5, sm_Seek },
    { "ole32", "IStream::SetSize", 3, sm_SetSize }, { "ole32", "IStream::CopyTo", 6, st_notimpl }, { "ole32", "IStream::Commit", 2, st_ok },
    { "ole32", "IStream::Revert", 1, st_ok }, { "ole32", "IStream::LockRegion", 6, st_ok }, { "ole32", "IStream::UnlockRegion", 6, st_ok },
    { "ole32", "IStream::Stat", 3, st_Stat }, { "ole32", "IStream::Clone", 2, sm_Clone },
    { NULL, NULL, 0, NULL }
};
