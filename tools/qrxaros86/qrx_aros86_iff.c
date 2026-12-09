/*
 * QRXAROS86: iffparse.library.
 *
 * The program's IFF stream is held in host memory: OpenIFF for reading loads the whole stream
 * (a DOS file from its current position, or a clipboard unit), ParseIFF walks it; OpenIFF for
 * writing collects the chunks and CloseIFF writes them out at once. The structures the program
 * reads itself (IFFHandle's iff_Depth, ContextNode, StoredProperty, CollectionItem) live in its
 * memory. Streams with a program's own hook (InitIFF) are not supported (IFFERR_NOHOOK).
 *
 * The clipboard is clipboard.device in QRX OS One 64, so text a program copies is there for
 * native programs and the other way round; on Linux a buffer of this process.
 */
#include "qrx_aros86.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __AROS__
#include <proto/exec.h>
#include <exec/io.h>
#include <devices/clipboard.h>
#undef A
#endif

#define A(i) qa_arg(q, (i))
#define P (q->psize)

#define MKID(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))
#define ID_FORM MKID('F', 'O', 'R', 'M')
#define ID_LIST MKID('L', 'I', 'S', 'T')
#define ID_CAT  MKID('C', 'A', 'T', ' ')
#define ID_PROP MKID('P', 'R', 'O', 'P')

#define IFFERR_EOF     -1
#define IFFERR_EOC     -2
#define IFFERR_NOSCOPE -3
#define IFFERR_NOMEM   -4
#define IFFERR_READ    -5
#define IFFERR_WRITE   -6
#define IFFERR_MANGLED -8
#define IFFERR_SYNTAX  -9
#define IFFERR_NOTIFF  -10
#define IFFERR_NOHOOK  -11

enum { S_NONE, S_DOS, S_CLIP, S_HOOK };
enum { R_STOP, R_PROP, R_COLL, R_EXIT };
#define MAXDEPTH 32

typedef struct { uint64_t cn; uint32_t id, type, size; uint32_t start; uint32_t scan; int group, exited; } ctx_t;
typedef struct item { struct item *next; int kind; int level; uint32_t type, id; uint64_t g; } item_t;
typedef struct reg { struct reg *next; int kind; uint32_t type, id; } reg_t;

typedef struct iff {
    struct iff *next;
    uint64_t h;                 /* the IFFHandle in the program's memory */
    int stream, writing, open, started;
    uint8_t *buf;
    uint32_t len, cap;
    ctx_t st[MAXDEPTH];
    int depth;
    reg_t *regs;
    item_t *items;              /* stored properties and collection items */
} iff_t;

typedef struct clip { struct clip *next; uint64_t g; int unit; } clip_t;

static iff_t *iffs;
static clip_t *clips;

static iff_t *I(qa_ctx *q, uint64_t h)
{
    iff_t *f;
    (void)q;
    for (f = iffs; f; f = f->next) if (f->h == h) return f;
    return NULL;
}
static int clip_unit(uint64_t g, int *unit)
{
    clip_t *c;
    for (c = clips; c; c = c->next) if (c->g == g) { *unit = c->unit; return 1; }
    return 0;
}

static uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static int is_group(uint32_t id) { return id == ID_FORM || id == ID_LIST || id == ID_CAT || id == ID_PROP; }

static int grow(iff_t *f, uint32_t more)
{
    uint8_t *n;
    uint32_t cap;
    if (f->len + more <= f->cap) return 1;
    cap = f->cap ? f->cap : 4096;
    while (cap < f->len + more) cap *= 2;
    n = (uint8_t *)realloc(f->buf, cap);
    if (!n) return 0;
    f->buf = n;
    f->cap = cap;
    return 1;
}

/* ----------------------------------------------------------------- clipboard */
/* the clipboard of this process: the only one on Linux, and in QRX OS One 64 the fallback when
 * clipboard.device has nowhere to keep the clip (CLIPS: on RAM:, which may not be there) */
static struct { uint8_t *b; uint32_t n; } host_clip[256];
static int local_clip(int unit, int wr, iff_t *f)
{
    unit &= 255;
    if (wr) {
        free(host_clip[unit].b);
        host_clip[unit].b = (uint8_t *)malloc(f->len ? f->len : 1);
        if (!host_clip[unit].b) return 0;
        memcpy(host_clip[unit].b, f->buf, f->len);
        host_clip[unit].n = f->len;
        return 1;
    }
    if (!grow(f, host_clip[unit].n)) return 0;
    memcpy(f->buf + f->len, host_clip[unit].b, host_clip[unit].n);
    f->len += host_clip[unit].n;
    return 1;
}

#ifdef __AROS__
static int dev_clip(int unit, int wr, iff_t *f)
{
    struct MsgPort *port = CreateMsgPort();
    struct IOClipReq *r = port ? (struct IOClipReq *)CreateIORequest(port, sizeof(*r)) : NULL;
    int ok = 0;
    if (r && !OpenDevice((CONST_STRPTR)"clipboard.device", unit, (struct IORequest *)r, 0)) {
        r->io_Offset = 0;
        r->io_ClipID = 0;
        if (wr) {
            r->io_Command = CMD_WRITE;
            r->io_Data = (STRPTR)f->buf;
            r->io_Length = f->len;
            ok = !DoIO((struct IORequest *)r);
            r->io_Command = CMD_UPDATE;
            DoIO((struct IORequest *)r);
        } else {
            ok = 1;
            do {                       /* read on to the end: the device then lets the clip go */
                if (!grow(f, 65536)) { ok = 0; break; }
                r->io_Command = CMD_READ;
                r->io_Data = (STRPTR)(f->buf + f->len);
                r->io_Length = 65536;
                if (DoIO((struct IORequest *)r)) { ok = 0; break; }
                f->len += r->io_Actual;
            } while (r->io_Actual > 0);
        }
        CloseDevice((struct IORequest *)r);
    }
    if (r) DeleteIORequest((struct IORequest *)r);
    if (port) DeleteMsgPort(port);
    return ok;
}
static int clip_io(int unit, int wr, iff_t *f)
{
    if (wr) {
        local_clip(unit, 1, f);
        return dev_clip(unit, 1, f) || 1;
    }
    if (dev_clip(unit, 0, f) && f->len >= 12) return 1;
    f->len = 0;
    return local_clip(unit, 0, f);
}
#else
#define clip_io local_clip
#endif

/* ----------------------------------------------------------- context nodes */
static void cn_sync(qa_ctx *q, ctx_t *c)
{
    qa_wr32(q, c->cn + 2 * P, c->id);
    qa_wr32(q, c->cn + 2 * P + 4, c->type);
    qa_wr32(q, c->cn + 2 * P + 8, c->size);
    qa_wr32(q, c->cn + 2 * P + 12, c->scan);
}
static void set_depth(qa_ctx *q, iff_t *f) { qa_wr32(q, f->h + P + 4, (uint32_t)f->depth); }

static void free_items(qa_ctx *q, iff_t *f, int level)
{
    item_t **pp = &f->items, *i;
    while ((i = *pp) != NULL) {
        if (i->level >= level) {
            *pp = i->next;
            qa_free(q, i->g);
            free(i);
        } else pp = &i->next;
    }
}

static int push(qa_ctx *q, iff_t *f, uint32_t id, uint32_t type, uint32_t size, uint32_t start)
{
    ctx_t *c;
    if (f->depth >= MAXDEPTH) return IFFERR_NOMEM;
    c = &f->st[f->depth];
    memset(c, 0, sizeof(*c));
    c->cn = qa_alloc(q, 2 * P + 16, 1);
    if (!c->cn) return IFFERR_NOMEM;
    c->id = id;
    c->type = type;
    c->size = size;
    c->start = start;
    c->group = is_group(id);
    c->scan = c->group && !f->writing ? 4 : 0;
    f->depth++;
    cn_sync(q, c);
    set_depth(q, f);
    return 0;
}
static void pop(qa_ctx *q, iff_t *f)
{
    if (!f->depth) return;
    f->depth--;
    free_items(q, f, f->depth + 1);
    qa_free(q, f->st[f->depth].cn);
    set_depth(q, f);
}

static reg_t *find_reg(iff_t *f, int kind, uint32_t type, uint32_t id)
{
    reg_t *r;
    for (r = f->regs; r; r = r->next) if (r->kind == kind && r->type == type && r->id == id) return r;
    return NULL;
}
static int add_reg(iff_t *f, int kind, uint32_t type, uint32_t id)
{
    reg_t *r;
    if (find_reg(f, kind, type, id)) return 0;
    r = (reg_t *)calloc(1, sizeof(*r));
    if (!r) return IFFERR_NOMEM;
    r->kind = kind;
    r->type = type;
    r->id = id;
    r->next = f->regs;
    f->regs = r;
    return 0;
}

/* a property or collection chunk just entered: copy its data into the program's memory, kept in the
 * context of the enclosing FORM/PROP */
static int store(qa_ctx *q, iff_t *f, int kind)
{
    ctx_t *c = &f->st[f->depth - 1];
    uint32_t n = c->size;
    uint64_t g, d;
    item_t *it;
    if (c->start + 8 + (uint64_t)n > f->len) n = f->len > c->start + 8 ? f->len - c->start - 8 : 0;
    g = qa_alloc(q, 3 * P + n + 1, 1);
    if (!g) return IFFERR_NOMEM;
    d = g + 3 * P;
    qa_write(q, d, f->buf + c->start + 8, n);
    if (kind == R_PROP) {                 /* StoredProperty { LONG sp_Size; APTR sp_Data; } */
        qa_wr32(q, g, n);
        qa_wrptr(q, g + P, d);
    } else {                              /* CollectionItem { ci_Next; LONG ci_Size; APTR ci_Data; } */
        item_t *prev;
        for (prev = f->items; prev; prev = prev->next)
            if (prev->kind == R_COLL && prev->type == c->type && prev->id == c->id) break;
        qa_wrptr(q, g, prev ? prev->g : 0);
        qa_wr32(q, g + P, n);
        qa_wrptr(q, g + 2 * P, d);
    }
    it = (item_t *)calloc(1, sizeof(*it));
    if (!it) return IFFERR_NOMEM;
    it->kind = kind;
    it->level = f->depth - 1;             /* dropped when the enclosing context ends */
    it->type = c->type;
    it->id = c->id;
    it->g = g;
    it->next = f->items;
    f->items = it;
    return 0;
}

/* one step through the stream: 1 = entered a chunk, 2 = at the end of one, <0 an error/EOF */
static int step(qa_ctx *q, iff_t *f)
{
    for (;;) {
        ctx_t *t = f->depth ? &f->st[f->depth - 1] : NULL;
        if (!t) {
            uint32_t id, size, type;
            if (f->started) return IFFERR_EOF;
            f->started = 1;
            if (f->len < 12) return IFFERR_NOTIFF;
            id = be32(f->buf);
            size = be32(f->buf + 4);
            type = be32(f->buf + 8);
            if (id != ID_FORM && id != ID_LIST && id != ID_CAT) return IFFERR_NOTIFF;
            if (push(q, f, id, type, size, 0)) return IFFERR_NOMEM;
            return 1;
        }
        if (t->group && !t->exited && t->scan + 8 <= t->size) {
            uint32_t at = t->start + 8 + t->scan, id, size, type;
            if (at + 8 > f->len) return IFFERR_MANGLED;
            id = be32(f->buf + at);
            size = be32(f->buf + at + 4);
            type = t->type;
            if (is_group(id)) {
                if (at + 12 > f->len) return IFFERR_MANGLED;
                type = be32(f->buf + at + 8);
            }
            t->scan += 8 + size + (size & 1);
            cn_sync(q, t);
            if (push(q, f, id, type, size, at)) return IFFERR_NOMEM;
            return 1;
        }
        if (!t->exited) {
            t->exited = 1;
            return 2;
        }
        pop(q, f);
    }
}

/* ------------------------------------------------------------------ calls */
static uint64_t f_alloc(qa_ctx *q)
{
    iff_t *f = (iff_t *)calloc(1, sizeof(*f));
    if (!f) return 0;
    f->h = qa_alloc(q, P + 8, 1);
    if (!f->h) { free(f); return 0; }
    f->next = iffs;
    iffs = f;
    return f->h;
}
static void close_iff(qa_ctx *q, iff_t *f)
{
    if (f->open && f->writing) {
        uint64_t s = qa_rdptr(q, f->h);
        int unit;
        while (f->depth) pop(q, f);
        if (f->stream == S_DOS) {
            FILE *fp = qa_dos_file(q, s);
            if (fp) { fwrite(f->buf, 1, f->len, fp); fflush(fp); }
        } else if (f->stream == S_CLIP && clip_unit(s, &unit)) clip_io(unit, 1, f);
    }
    while (f->depth) pop(q, f);
    free_items(q, f, 0);
    free(f->buf);
    f->buf = NULL;
    f->len = f->cap = 0;
    f->open = f->started = 0;
}
static uint64_t f_free(qa_ctx *q)
{
    iff_t **pp, *f;
    for (pp = &iffs; (f = *pp) != NULL; pp = &f->next)
        if (f->h == A(0)) {
            reg_t *r;
            close_iff(q, f);
            while ((r = f->regs) != NULL) { f->regs = r->next; free(r); }
            *pp = f->next;
            qa_free(q, f->h);
            free(f);
            break;
        }
    return 0;
}
static uint64_t f_close(qa_ctx *q) { iff_t *f = I(q, A(0)); if (f) close_iff(q, f); return 0; }

static uint64_t f_open(qa_ctx *q)
{
    iff_t *f = I(q, A(0));
    uint64_t s;
    int unit;
    if (!f) return (uint64_t)(int64_t)IFFERR_NOMEM;
    close_iff(q, f);
    s = qa_rdptr(q, f->h);
    f->writing = (int)(A(1) & 1);
    qa_wr32(q, f->h + P, (qa_rd32(q, f->h + P) & ~1u) | (uint32_t)f->writing);
    if (f->stream == S_HOOK) return (uint64_t)(int64_t)IFFERR_NOHOOK;
    if (!f->writing) {
        if (f->stream == S_DOS) {
            FILE *fp = qa_dos_file(q, s);
            size_t k;
            if (!fp) return (uint64_t)(int64_t)IFFERR_READ;
            while (grow(f, 65536) && (k = fread(f->buf + f->len, 1, 65536, fp)) > 0) f->len += (uint32_t)k;
        } else if (f->stream == S_CLIP) {
            if (!clip_unit(s, &unit) || !clip_io(unit, 0, f)) return (uint64_t)(int64_t)IFFERR_READ;
        } else return (uint64_t)(int64_t)IFFERR_NOHOOK;
    } else if (f->stream != S_DOS && f->stream != S_CLIP) return (uint64_t)(int64_t)IFFERR_NOHOOK;
    f->open = 1;
    set_depth(q, f);
    return 0;
}

static uint64_t f_parse(qa_ctx *q)
{
    iff_t *f = I(q, A(0));
    int32_t mode = (int32_t)A(1), e;
    if (!f || !f->open || f->writing) return (uint64_t)(int64_t)IFFERR_SYNTAX;
    for (;;) {
        ctx_t *t;
        e = step(q, f);
        if (e < 0) return (uint64_t)(int64_t)e;
        t = &f->st[f->depth - 1];
        if (e == 1) {
            if (mode != 2 && !t->group) {
                if (find_reg(f, R_PROP, t->type, t->id) && (e = store(q, f, R_PROP)) < 0) return (uint64_t)(int64_t)e;
                if (find_reg(f, R_COLL, t->type, t->id) && (e = store(q, f, R_COLL)) < 0) return (uint64_t)(int64_t)e;
            }
            if (mode != 0 || find_reg(f, R_STOP, t->type, t->id)) return 0;
        } else {
            if (mode != 0 || find_reg(f, R_EXIT, t->type, t->id)) return (uint64_t)(int64_t)IFFERR_EOC;
        }
    }
}

static uint64_t f_readbytes(qa_ctx *q)
{
    iff_t *f = I(q, A(0));
    ctx_t *t;
    uint32_t n = (uint32_t)A(2), left, at;
    if (!f || !f->depth || f->writing) return (uint64_t)(int64_t)IFFERR_EOF;
    t = &f->st[f->depth - 1];
    if (t->group) return (uint64_t)(int64_t)IFFERR_SYNTAX;
    left = t->size - t->scan;
    if ((int32_t)n < 0 || n > left) n = left;
    at = t->start + 8 + t->scan;
    if (at + n > f->len) n = at < f->len ? f->len - at : 0;
    qa_write(q, A(1), f->buf + at, n);
    t->scan += n;
    cn_sync(q, t);
    return n;
}
static uint64_t f_readrecords(qa_ctx *q)
{
    iff_t *f = I(q, A(0));
    ctx_t *t;
    uint32_t bpr = (uint32_t)A(2), n = (uint32_t)A(3), left;
    if (!f || !f->depth || !bpr) return (uint64_t)(int64_t)IFFERR_EOF;
    t = &f->st[f->depth - 1];
    left = (t->size - t->scan) / bpr;
    if (n > left) n = left;
    if (t->start + 8 + t->scan + n * bpr > f->len) return (uint64_t)(int64_t)IFFERR_MANGLED;
    qa_write(q, A(1), f->buf + t->start + 8 + t->scan, (uint64_t)n * bpr);
    t->scan += n * bpr;
    cn_sync(q, t);
    return n;
}

static uint64_t f_push(qa_ctx *q)
{
    iff_t *f = I(q, A(0));
    uint32_t type = (uint32_t)A(1), id = (uint32_t)A(2), size = (uint32_t)A(3), at;
    int g = is_group(id);
    if (!f || !f->open || !f->writing) return (uint64_t)(int64_t)IFFERR_SYNTAX;
    if (!f->depth && id != ID_FORM && id != ID_LIST && id != ID_CAT) return (uint64_t)(int64_t)IFFERR_NOTIFF;
    if (f->depth && !f->st[f->depth - 1].group) return (uint64_t)(int64_t)IFFERR_SYNTAX;
    if (!g && f->depth) type = f->st[f->depth - 1].type;
    if (!grow(f, 12)) return (uint64_t)(int64_t)IFFERR_NOMEM;
    at = f->len;
    put32(f->buf + at, id);
    put32(f->buf + at + 4, size);
    f->len += 8;
    if (g) { put32(f->buf + f->len, type); f->len += 4; }
    if (push(q, f, id, type, size, at)) return (uint64_t)(int64_t)IFFERR_NOMEM;
    if (g) { f->st[f->depth - 1].scan = 4; cn_sync(q, &f->st[f->depth - 1]); }
    return 0;
}
static uint64_t f_writebytes(qa_ctx *q)
{
    iff_t *f = I(q, A(0));
    ctx_t *t;
    uint32_t n = (uint32_t)A(2);
    if (!f || !f->depth || !f->writing) return (uint64_t)(int64_t)IFFERR_SYNTAX;
    t = &f->st[f->depth - 1];
    if (t->size != 0xFFFFFFFFu && t->scan + n > t->size) n = t->size - t->scan;
    if (!grow(f, n)) return (uint64_t)(int64_t)IFFERR_NOMEM;
    qa_read(q, A(1), f->buf + f->len, n);
    f->len += n;
    t->scan += n;
    cn_sync(q, t);
    return n;
}
static uint64_t f_writerecords(qa_ctx *q)
{
    uint64_t r;
    uint32_t bpr = (uint32_t)A(2), n = (uint32_t)A(3);
    iff_t *f = I(q, A(0));
    ctx_t *t;
    if (!f || !f->depth || !f->writing || !bpr) return (uint64_t)(int64_t)IFFERR_SYNTAX;
    t = &f->st[f->depth - 1];
    if (!grow(f, n * bpr)) return (uint64_t)(int64_t)IFFERR_NOMEM;
    qa_read(q, A(1), f->buf + f->len, (uint64_t)n * bpr);
    f->len += n * bpr;
    t->scan += n * bpr;
    cn_sync(q, t);
    r = n;
    return r;
}
static uint64_t f_pop(qa_ctx *q)
{
    iff_t *f = I(q, A(0));
    ctx_t *t;
    uint32_t size;
    if (!f || !f->depth) return (uint64_t)(int64_t)IFFERR_EOF;
    t = &f->st[f->depth - 1];
    if (f->writing) {
        size = f->len - t->start - 8;
        if (t->size != 0xFFFFFFFFu && t->size != size) return (uint64_t)(int64_t)IFFERR_MANGLED;
        put32(f->buf + t->start + 4, size);
        if (size & 1) {
            if (!grow(f, 1)) return (uint64_t)(int64_t)IFFERR_NOMEM;
            f->buf[f->len++] = 0;
        }
        if (f->depth > 1) {
            ctx_t *p = &f->st[f->depth - 2];
            p->scan += 8 + size + (size & 1);
            cn_sync(q, p);
        }
    } else if (f->depth > 1 && !t->group) {
        /* leave the chunk early: the next ParseIFF goes on after it */
    }
    pop(q, f);
    return 0;
}

static uint64_t regs_from(qa_ctx *q, int kind, int arr)
{
    iff_t *f = I(q, A(0));
    if (!f) return (uint64_t)(int64_t)IFFERR_NOMEM;
    if (!arr) return (uint64_t)(int64_t)add_reg(f, kind, (uint32_t)A(1), (uint32_t)A(2));
    {
        uint64_t a = A(1);
        int32_t n = (int32_t)A(2), i, e;
        for (i = 0; i < n; i++)
            if ((e = add_reg(f, kind, qa_rd32(q, a + 8 * (uint64_t)i), qa_rd32(q, a + 8 * (uint64_t)i + 4))) < 0)
                return (uint64_t)(int64_t)e;
    }
    return 0;
}
static uint64_t f_propchunk(qa_ctx *q) { return regs_from(q, R_PROP, 0); }
static uint64_t f_propchunks(qa_ctx *q) { return regs_from(q, R_PROP, 1); }
static uint64_t f_stopchunk(qa_ctx *q) { return regs_from(q, R_STOP, 0); }
static uint64_t f_stopchunks(qa_ctx *q) { return regs_from(q, R_STOP, 1); }
static uint64_t f_collchunk(qa_ctx *q) { return regs_from(q, R_COLL, 0); }
static uint64_t f_collchunks(qa_ctx *q) { return regs_from(q, R_COLL, 1); }
static uint64_t f_stoponexit(qa_ctx *q) { return regs_from(q, R_EXIT, 0); }

static uint64_t find_item(qa_ctx *q, int kind)
{
    iff_t *f = I(q, A(0));
    item_t *i;
    if (!f) return 0;
    for (i = f->items; i; i = i->next)        /* the newest first: the innermost context's */
        if (i->kind == kind && i->type == (uint32_t)A(1) && i->id == (uint32_t)A(2)) return i->g;
    return 0;
}
static uint64_t f_findprop(qa_ctx *q) { return find_item(q, R_PROP); }
static uint64_t f_findcoll(qa_ctx *q) { return find_item(q, R_COLL); }

static uint64_t f_current(qa_ctx *q)
{
    iff_t *f = I(q, A(0));
    return f && f->depth ? f->st[f->depth - 1].cn : 0;
}
static uint64_t f_parent(qa_ctx *q)
{
    iff_t *f;
    int i;
    for (f = iffs; f; f = f->next)
        for (i = 1; i < f->depth; i++)
            if (f->st[i].cn == A(0)) return f->st[i - 1].cn;
    return 0;
}
static uint64_t f_findpropcontext(qa_ctx *q)
{
    iff_t *f = I(q, A(0));
    int i;
    if (!f) return 0;
    for (i = f->depth - 2; i >= 0; i--)
        if (f->st[i].id == ID_FORM || f->st[i].id == ID_PROP) return f->st[i].cn;
    return 0;
}

static uint64_t f_initiff(qa_ctx *q)
{
    iff_t *f = I(q, A(0));
    if (f) f->stream = S_HOOK;
    qa_wr32(q, A(0) + P, (uint32_t)A(1));
    if (q->trace) qa_log(q, "iffparse: InitIFF with the program's own stream hook is not supported");
    return 0;
}
static uint64_t f_initdos(qa_ctx *q) { iff_t *f = I(q, A(0)); if (f) f->stream = S_DOS; return 0; }
static uint64_t f_initclip(qa_ctx *q) { iff_t *f = I(q, A(0)); if (f) f->stream = S_CLIP; return 0; }

static uint64_t f_openclip(qa_ctx *q)
{
    clip_t *c = (clip_t *)calloc(1, sizeof(*c));
    if (!c) return 0;
    c->g = qa_alloc(q, 256, 1);        /* the program does not look into ClipboardHandle */
    if (!c->g) { free(c); return 0; }
    c->unit = (int)(A(0) & 0xFF);
    c->next = clips;
    clips = c;
    return c->g;
}
static uint64_t f_closeclip(qa_ctx *q)
{
    clip_t **pp, *c;
    for (pp = &clips; (c = *pp) != NULL; pp = &c->next)
        if (c->g == A(0)) { *pp = c->next; qa_free(q, c->g); free(c); break; }
    return 0;
}

static int good_id(uint32_t id)
{
    int i;
    if ((id >> 24) == ' ') return 0;
    for (i = 0; i < 4; i++) {
        unsigned ch = (id >> (24 - 8 * i)) & 0xFF;
        if (ch < 0x20 || ch > 0x7E) return 0;
    }
    return 1;
}
static uint64_t f_goodid(qa_ctx *q) { return good_id((uint32_t)A(0)) ? 1 : 0; }
static uint64_t f_goodtype(qa_ctx *q)
{
    uint32_t id = (uint32_t)A(0);
    int i;
    if (!good_id(id)) return 0;
    for (i = 0; i < 4; i++) {
        unsigned ch = (id >> (24 - 8 * i)) & 0xFF;
        if (!(ch == ' ' || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9'))) return 0;
    }
    return 1;
}
static uint64_t f_idtostr(qa_ctx *q)
{
    uint8_t s[5];
    put32(s, (uint32_t)A(0));
    s[4] = 0;
    qa_write(q, A(1), s, 5);
    return A(1);
}

/* local context items: kept, not searched by the parser (no entry/exit handlers either) */
static uint64_t f_alloclocal(qa_ctx *q)
{
    uint64_t hdr = 2 * P + 16, g = qa_alloc(q, hdr + (uint32_t)A(3), 1);
    if (!g) return 0;
    qa_wr32(q, g + 2 * P, (uint32_t)A(1));
    qa_wr32(q, g + 2 * P + 4, (uint32_t)A(0));
    qa_wr32(q, g + 2 * P + 8, (uint32_t)A(2));
    return g;
}
static uint64_t f_localdata(qa_ctx *q) { return A(0) ? A(0) + 2 * P + 16 : 0; }
static uint64_t f_freelocal(qa_ctx *q) { if (A(0)) qa_free(q, A(0)); return 0; }
static uint64_t f_handler(qa_ctx *q)
{
    if (q->trace) qa_log(q, "iffparse: entry/exit handlers are not called");
    return 0;
}
static uint64_t f_zero(qa_ctx *q) { (void)q; return 0; }

static const qa_func iff_funcs[] = {
    { -30, "AllocIFF", f_alloc }, { -36, "OpenIFF", f_open }, { -42, "ParseIFF", f_parse },
    { -48, "CloseIFF", f_close }, { -54, "FreeIFF", f_free }, { -60, "ReadChunkBytes", f_readbytes },
    { -66, "WriteChunkBytes", f_writebytes }, { -72, "ReadChunkRecords", f_readrecords },
    { -78, "WriteChunkRecords", f_writerecords }, { -84, "PushChunk", f_push }, { -90, "PopChunk", f_pop },
    { -96, "EntryHandler", f_handler }, { -102, "ExitHandler", f_handler }, { -108, "PropChunk", f_propchunk },
    { -114, "PropChunks", f_propchunks }, { -120, "StopChunk", f_stopchunk }, { -126, "StopChunks", f_stopchunks },
    { -132, "CollectionChunk", f_collchunk }, { -138, "CollectionChunks", f_collchunks },
    { -144, "StopOnExit", f_stoponexit }, { -150, "FindProp", f_findprop }, { -156, "FindCollection", f_findcoll },
    { -162, "FindPropContext", f_findpropcontext }, { -168, "CurrentChunk", f_current },
    { -174, "ParentChunk", f_parent }, { -180, "AllocLocalItem", f_alloclocal }, { -186, "LocalItemData", f_localdata },
    { -192, "SetLocalItemPurge", f_zero }, { -198, "FreeLocalItem", f_freelocal }, { -204, "FindLocalItem", f_zero },
    { -210, "StoreLocalItem", f_zero }, { -216, "StoreItemInContext", f_zero }, { -222, "InitIFF", f_initiff },
    { -228, "InitIFFasDOS", f_initdos }, { -234, "InitIFFasClip", f_initclip }, { -240, "OpenClipboard", f_openclip },
    { -246, "CloseClipboard", f_closeclip }, { -252, "GoodID", f_goodid }, { -258, "GoodType", f_goodtype },
    { -264, "IDtoStr", f_idtostr },
};
const qa_libdef qa_iffparse_lib = { "iffparse.library", 40, iff_funcs, sizeof(iff_funcs) / sizeof(iff_funcs[0]), 0, 0, NULL, 0 };
