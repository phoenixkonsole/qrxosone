/*
 * QRXMorphOS/QRXOS3: iffparse.library.
 *
 * The IFF parser runs on the host. An IFFHandle is a 16-byte guest block (iff_Stream 0,
 * iff_Flags 4, iff_Depth 8) with host state behind it: the bytes of the stream read so far,
 * the context stack and the chunks the program registered (StopChunk, PropChunk,
 * CollectionChunk, StopOnExit).
 *
 * Streams: InitIFFasDOS (iff_Stream is a dos file handle; dos.library Read/Write are called),
 * InitIFFasClip (iff_Stream is a ClipboardHandle from OpenClipboard; the clip of a unit is the
 * file CLIPS:<unit>, which is where the clipboard.device of AROS keeps it, else
 * RAM:Clipboards/<unit>) and InitIFF with a stream hook (IFFCMD_READ/WRITE/INIT/CLEANUP).
 * Reading fetches only the bytes the parse needs, so a hook stream is never read past its end.
 * Writing collects the whole FORM and hands it to the stream when the outermost chunk is
 * popped (or at CloseIFF), with every chunk size filled in.
 *
 * Guest structures as libraries/iffparse.h has them: ContextNode (MinNode 0, cn_ID 8, cn_Type 12,
 * cn_Size 16, cn_Scan 20), StoredProperty (sp_Size 0, sp_Data 4), CollectionItem (ci_Next 0,
 * ci_Size 4, ci_Data 8), LocalContextItem (MinNode 0, lci_ID 8, lci_Type 12, lci_Ident 16; the
 * data of AllocLocalItem follows at 20). Entry and exit handlers are accepted and not called.
 */
#include "qrx_mos.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEMF_CLEAR (1u << 16)
#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))

#define ID4(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))
#define ID_FORM ID4('F', 'O', 'R', 'M')
#define ID_LIST ID4('L', 'I', 'S', 'T')
#define ID_CAT  ID4('C', 'A', 'T', ' ')
#define ID_PROP ID4('P', 'R', 'O', 'P')
#define ID_NULL ID4(' ', ' ', ' ', ' ')
#define IDENT_PROP ID4('p', 'r', 'o', 'p')
#define IDENT_COLL ID4('c', 'o', 'l', 'l')

#define IFFERR_EOF -1
#define IFFERR_EOC -2
#define IFFERR_NOSCOPE -3
#define IFFERR_NOMEM -4
#define IFFERR_READ -5
#define IFFERR_WRITE -6
#define IFFERR_NOTIFF -10
#define IFFERR_NOHOOK -11

#define IFFF_WRITE 1u
#define IFFPARSE_SCAN 0
#define IFFPARSE_STEP 1
#define IFFPARSE_RAWSTEP 2

enum { S_NONE, S_DOS, S_CLIP, S_HOOK };
enum { R_STOP, R_PROP, R_COLL, R_EXIT };

#define MAX_DEPTH 64
#define MAX_REG 128
#define MAX_ITEMS 256

typedef struct {
    uint32_t ident, type, id, lci;   /* lci: guest LocalContextItem */
} item_t;

typedef struct {
    uint32_t id, type, size, scan;   /* as in the guest ContextNode */
    uint32_t data;                   /* stream offset of the data (after id and size) */
    uint32_t cn;                     /* guest ContextNode */
    item_t *items;
    unsigned nitems;
} ctx_t;

typedef struct iffh {
    qrx_mos_t *m;
    uint32_t iff;
    int kind, open, write, pending_pop, eof;
    uint32_t hook;
    unsigned unit;
    uint8_t *buf;                    /* reading: the stream from its start; writing: the output */
    uint32_t have, cap;
    ctx_t st[MAX_DEPTH + 1];         /* st[0]: the stream itself */
    unsigned depth;
    struct { int kind; uint32_t type, id; } reg[MAX_REG];
    unsigned nreg;
    struct iffh *next;
} iffh_t;

static iffh_t *handles;

static iffh_t *find(qrx_mos_t *m, uint32_t iff)
{
    iffh_t *h;
    for (h = handles; h; h = h->next)
        if (h->m == m && h->iff == iff)
            return h;
    return NULL;
}

static int lib_index(qrx_mos_t *m, const char *name)
{
    uint32_t i;
    for (i = 0; i < m->nlibs; i++)
        if (!strcmp(m->libs[i].def->name, name))
            return (int)i;
    return -1;
}

static int grow(iffh_t *h, uint32_t need)
{
    uint8_t *nb;
    uint32_t cap = h->cap ? h->cap : 4096;
    if (need <= h->cap)
        return 1;
    while (cap < need)
        cap *= 2;
    nb = realloc(h->buf, cap);
    if (!nb)
        return 0;
    h->buf = nb;
    h->cap = cap;
    return 1;
}

static void clip_path(qrx_mos_t *m, unsigned unit, char *host, size_t size)
{
    char amiga[64];
    snprintf(amiga, sizeof(amiga), "CLIPS:%u", unit);
    if (!qrx_mos_dos_host_path(m, amiga, host, size)) {
        snprintf(amiga, sizeof(amiga), "RAM:Clipboards/%u", unit);
        if (!qrx_mos_dos_host_path(m, amiga, host, size))
            host[0] = 0;
    }
}

/* dos.library Read/Write on the handle's file: guest buffer, d1 = fh, d2 = buf, d3 = len */
static int32_t dos_rw(iffh_t *h, int32_t lvo, uint8_t *data, uint32_t n)
{
    qrx_mos_t *m = h->m;
    int li = lib_index(m, "dos.library");
    uint32_t g, save[3], k;
    int32_t r;
    if (li < 0 || !n)
        return li < 0 ? -1 : 0;
    g = qrx_mos_alloc(m, n, 0);
    if (!g)
        return -1;
    if (lvo == -48)
        memcpy(m->mem + g, data, n);
    for (k = 0; k < 3; k++)
        save[k] = QRX_D(k + 1);
    qrx_mos_setreg(m, QRX_MOS_EH_D(1), RD32(h->iff));
    qrx_mos_setreg(m, QRX_MOS_EH_D(2), g);
    qrx_mos_setreg(m, QRX_MOS_EH_D(3), n);
    r = (int32_t)qrx_mos_lib_call(m, (uint32_t)li, lvo);
    for (k = 0; k < 3; k++)
        qrx_mos_setreg(m, QRX_MOS_EH_D(k + 1), save[k]);
    if (lvo == -42 && r > 0)
        memcpy(data, m->mem + g, (uint32_t)r);
    qrx_mos_dealloc(m, g);
    return r;
}

/* the stream hook: A0 hook, A2 iff, A1 struct IFFStreamCmd {sc_Command, sc_Buf, sc_NBytes} */
static int32_t hook_cmd(iffh_t *h, uint32_t cmd, uint8_t *data, uint32_t n)
{
    qrx_mos_t *m = h->m;
    uint32_t sc, g = 0;
    int32_t r;
    if (!h->hook)
        return IFFERR_NOHOOK;
    sc = qrx_mos_alloc(m, 12, MEMF_CLEAR);
    if (n)
        g = qrx_mos_alloc(m, n, 0);
    if (!sc || (n && !g)) {
        if (sc)
            qrx_mos_dealloc(m, sc);
        if (g)
            qrx_mos_dealloc(m, g);
        return IFFERR_NOMEM;
    }
    if (cmd == 3 && n)
        memcpy(m->mem + g, data, n);
    WR32(sc, cmd);
    WR32(sc + 4, g);
    WR32(sc + 8, n);
    r = (int32_t)qrx_mos_call_hook(m, h->hook, h->iff, sc);
    if (cmd == 2 && n && !r)
        memcpy(data, m->mem + g, n);
    if (g)
        qrx_mos_dealloc(m, g);
    qrx_mos_dealloc(m, sc);
    return r;
}

/* reading: make the first `need` bytes of the stream available */
static int ensure(iffh_t *h, uint32_t need)
{
    if (need <= h->have)
        return 1;
    if (h->eof || !grow(h, need))
        return 0;
    if (h->kind == S_DOS) {
        while (h->have < need) {
            uint32_t want = need - h->have < 32768 ? 32768 : need - h->have;
            int32_t r;
            if (!grow(h, h->have + want))
                return 0;
            r = dos_rw(h, -42, h->buf + h->have, want);
            if (r <= 0) {
                h->eof = 1;
                return 0;
            }
            h->have += (uint32_t)r;
        }
        return 1;
    }
    if (h->kind == S_HOOK) {
        if (hook_cmd(h, 2, h->buf + h->have, need - h->have)) {
            h->eof = 1;
            return 0;
        }
        h->have = need;
        return 1;
    }
    return 0;                       /* a clip is read whole at OpenIFF */
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static int is_group(uint32_t id)
{
    return id == ID_FORM || id == ID_LIST || id == ID_CAT || id == ID_PROP;
}

static void cn_sync(iffh_t *h, ctx_t *c)
{
    qrx_mos_t *m = h->m;
    if (!c->cn)
        return;
    WR32(c->cn + 8, c->id);
    WR32(c->cn + 12, c->type);
    WR32(c->cn + 16, c->size);
    WR32(c->cn + 20, c->scan);
}

static void free_items(iffh_t *h, ctx_t *c)
{
    unsigned i;
    for (i = 0; i < c->nitems; i++)
        if (c->items[i].lci)
            qrx_mos_dealloc(h->m, c->items[i].lci);
    free(c->items);
    c->items = NULL;
    c->nitems = 0;
}

static void pop_ctx(iffh_t *h)
{
    ctx_t *c;
    if (!h->depth)
        return;
    c = &h->st[h->depth];
    free_items(h, c);
    if (c->cn)
        qrx_mos_dealloc(h->m, c->cn);
    memset(c, 0, sizeof(*c));
    h->depth--;
    qrx_mos_wr32(h->m, h->iff + 8, h->depth);
}

static ctx_t *push_ctx(iffh_t *h, uint32_t id, uint32_t type, uint32_t size, uint32_t data)
{
    ctx_t *c;
    if (h->depth >= MAX_DEPTH)
        return NULL;
    c = &h->st[++h->depth];
    memset(c, 0, sizeof(*c));
    c->id = id;
    c->type = type;
    c->size = size;
    c->data = data;
    c->cn = qrx_mos_alloc(h->m, 24, MEMF_CLEAR);
    cn_sync(h, c);
    qrx_mos_wr32(h->m, h->iff + 8, h->depth);
    return c;
}

static int store_item(ctx_t *c, uint32_t ident, uint32_t type, uint32_t id, uint32_t lci)
{
    item_t *ni;
    if (c->nitems >= MAX_ITEMS)
        return 0;
    ni = realloc(c->items, (c->nitems + 1) * sizeof(*ni));
    if (!ni)
        return 0;
    c->items = ni;
    ni[c->nitems].ident = ident;
    ni[c->nitems].type = type;
    ni[c->nitems].id = id;
    ni[c->nitems].lci = lci;
    c->nitems++;
    return 1;
}

static item_t *find_item(iffh_t *h, uint32_t ident, uint32_t type, uint32_t id)
{
    unsigned d, i;
    for (d = h->depth + 1; d-- > 0;) {
        ctx_t *c = &h->st[d];
        for (i = c->nitems; i-- > 0;)
            if (c->items[i].ident == ident && c->items[i].type == type && c->items[i].id == id)
                return &c->items[i];
    }
    return NULL;
}

static int registered(iffh_t *h, int kind, uint32_t type, uint32_t id)
{
    unsigned i;
    for (i = 0; i < h->nreg; i++)
        if (h->reg[i].kind == kind && h->reg[i].type == type && h->reg[i].id == id)
            return 1;
    return 0;
}

static uint32_t new_lci(qrx_mos_t *m, uint32_t type, uint32_t id, uint32_t ident, uint32_t size)
{
    uint32_t l = qrx_mos_alloc(m, 20 + size, MEMF_CLEAR);
    if (l) {
        WR32(l + 8, id);
        WR32(l + 12, type);
        WR32(l + 16, ident);
    }
    return l;
}

/* the context properties of a chunk are stored in: its group, or for a PROP the LIST around */
static ctx_t *prop_home(iffh_t *h)
{
    unsigned d = h->depth - 1;
    if (d && h->st[d].id == ID_PROP)
        d--;
    return &h->st[d];
}

/* a PropChunk or CollectionChunk: read the data into a local item of the group */
static int32_t take_chunk(iffh_t *h, ctx_t *c, int coll)
{
    qrx_mos_t *m = h->m;
    ctx_t *home = prop_home(h);
    uint32_t l;
    if (!ensure(h, c->data + c->size))
        return IFFERR_READ;
    l = new_lci(m, c->type, c->id, coll ? IDENT_COLL : IDENT_PROP, 12 + c->size);
    if (!l)
        return IFFERR_NOMEM;
    if (coll) {
        item_t *prev = find_item(h, IDENT_COLL, c->type, c->id);
        WR32(l + 20, prev ? prev->lci + 20 : 0);       /* ci_Next: the one before */
        WR32(l + 24, c->size);
        WR32(l + 28, l + 32);
    } else {
        WR32(l + 20, c->size);
        WR32(l + 24, l + 32);
    }
    memcpy(m->mem + l + 32, h->buf + c->data, c->size);
    if (!store_item(home, coll ? IDENT_COLL : IDENT_PROP, c->type, c->id, l)) {
        qrx_mos_dealloc(m, l);
        return IFFERR_NOMEM;
    }
    return 0;
}

/* one step: 1 entered a chunk, 2 the current chunk ends, or an IFFERR_ */
static int32_t step(iffh_t *h)
{
    ctx_t *top = &h->st[h->depth], *c;
    uint32_t off, id, size, type = 0;
    if (h->pending_pop) {
        h->pending_pop = 0;
        pop_ctx(h);
        top = &h->st[h->depth];
    }
    if (h->depth && (!is_group(top->id) || top->scan + 8 > top->size))
        return 2;
    off = top->data + top->scan;
    if (!ensure(h, off + 8))
        return h->depth ? IFFERR_READ : IFFERR_EOF;
    id = be32(h->buf + off);
    size = be32(h->buf + off + 4);
    if (!h->depth && !is_group(id))
        return IFFERR_NOTIFF;
    top->scan += 8 + size + (size & 1);
    if (h->depth && top->scan > top->size)
        top->scan = top->size;
    cn_sync(h, top);
    if (is_group(id)) {
        if (!ensure(h, off + 12))
            return IFFERR_READ;
        type = be32(h->buf + off + 8);
    } else
        type = h->depth ? top->type : 0;
    c = push_ctx(h, id, type, size, off + 8);
    if (!c)
        return IFFERR_NOMEM;
    if (is_group(id)) {
        c->scan = 4;
        cn_sync(h, c);
    }
    return 1;
}

static uint32_t f_allociff(qrx_mos_t *m)
{
    iffh_t *h;
    uint32_t a = qrx_mos_alloc(m, 16, MEMF_CLEAR);
    if (!a)
        return 0;
    h = calloc(1, sizeof(*h));
    if (!h) {
        qrx_mos_dealloc(m, a);
        return 0;
    }
    h->m = m;
    h->iff = a;
    h->next = handles;
    handles = h;
    return a;
}

static void close_iff(iffh_t *h);

static uint32_t f_freeiff(qrx_mos_t *m)
{
    iffh_t **pp, *h;
    uint32_t a = QRX_A(0);
    for (pp = &handles; (h = *pp); pp = &h->next)
        if (h->m == m && h->iff == a) {
            close_iff(h);
            *pp = h->next;
            free(h->buf);
            free(h);
            qrx_mos_dealloc(m, a);
            return 0;
        }
    return 0;
}

static uint32_t f_initiffasdos(qrx_mos_t *m)
{
    iffh_t *h = find(m, QRX_A(0));
    if (h)
        h->kind = S_DOS;
    return 0;
}

static uint32_t f_initiffasclip(qrx_mos_t *m)
{
    iffh_t *h = find(m, QRX_A(0));
    if (h)
        h->kind = S_CLIP;
    return 0;
}

static uint32_t f_initiff(qrx_mos_t *m)
{
    iffh_t *h = find(m, QRX_A(0));
    if (h) {
        h->kind = S_HOOK;
        h->hook = QRX_A(1);
        WR32(h->iff + 4, (RD32(h->iff + 4) & 3u) | (QRX_D(0) & ~3u));
    }
    return 0;
}

static uint32_t f_openiff(qrx_mos_t *m)
{
    iffh_t *h = find(m, QRX_A(0));
    uint32_t mode = QRX_D(0) & 1u;
    if (!h)
        return (uint32_t)IFFERR_NOMEM;
    if (!h->kind)
        return (uint32_t)IFFERR_NOHOOK;
    close_iff(h);
    h->write = (int)mode;
    h->have = 0;
    h->eof = 0;
    h->pending_pop = 0;
    h->depth = 0;
    memset(&h->st[0], 0, sizeof(h->st[0]));
    h->st[0].size = 0xFFFFFFFFu;
    WR32(h->iff + 4, (RD32(h->iff + 4) & ~1u) | mode);
    WR32(h->iff + 8, 0);
    if (h->kind == S_CLIP) {
        h->unit = RD32(RD32(h->iff) + 24);              /* io_Unit: we keep the unit number */
        if (!mode) {
            char host[QRX_MOS_PATH * 2];
            FILE *f;
            clip_path(m, h->unit, host, sizeof(host));
            f = host[0] ? fopen(host, "rb") : NULL;
            if (f) {
                uint8_t tmp[8192];
                size_t n;
                while ((n = fread(tmp, 1, sizeof(tmp), f)) > 0 && grow(h, h->have + (uint32_t)n)) {
                    memcpy(h->buf + h->have, tmp, n);
                    h->have += (uint32_t)n;
                }
                fclose(f);
            }
            h->eof = 1;
        }
    }
    if (h->kind == S_HOOK && hook_cmd(h, 0, NULL, 0))
        return (uint32_t)IFFERR_NOHOOK;
    h->open = 1;
    return 0;
}

/* writing: hand the collected bytes to the stream */
static int32_t flush(iffh_t *h)
{
    int32_t r = 0;
    if (!h->have)
        return 0;
    if (h->kind == S_DOS)
        r = dos_rw(h, -48, h->buf, h->have) == (int32_t)h->have ? 0 : IFFERR_WRITE;
    else if (h->kind == S_HOOK)
        r = hook_cmd(h, 3, h->buf, h->have) ? IFFERR_WRITE : 0;
    else if (h->kind == S_CLIP) {
        char host[QRX_MOS_PATH * 2];
        FILE *f;
        clip_path(h->m, h->unit, host, sizeof(host));
        f = host[0] ? fopen(host, "wb") : NULL;
        if (f) {
            if (fwrite(h->buf, 1, h->have, f) != h->have)
                r = IFFERR_WRITE;
            fclose(f);
        } else
            r = IFFERR_WRITE;
    }
    h->have = 0;
    return r;
}

static int32_t pop_write(iffh_t *h)
{
    ctx_t *c = &h->st[h->depth];
    uint32_t size;
    if (!h->depth)
        return IFFERR_EOF;
    size = h->have - c->data;
    put32(h->buf + c->data - 4, size);
    if (size & 1) {
        if (!grow(h, h->have + 1))
            return IFFERR_NOMEM;
        h->buf[h->have++] = 0;
    }
    pop_ctx(h);
    return h->depth ? 0 : flush(h);
}

static void close_iff(iffh_t *h)
{
    if (!h->open)
        return;
    if (h->write)
        while (h->depth)
            pop_write(h);
    while (h->depth)
        pop_ctx(h);
    free_items(h, &h->st[0]);
    if (h->kind == S_HOOK)
        hook_cmd(h, 1, NULL, 0);
    h->open = 0;
    h->have = 0;
    h->pending_pop = 0;
}

static uint32_t f_closeiff(qrx_mos_t *m)
{
    iffh_t *h = find(m, QRX_A(0));
    if (h)
        close_iff(h);
    return 0;
}

static uint32_t f_parseiff(qrx_mos_t *m)
{
    iffh_t *h = find(m, QRX_A(0));
    uint32_t mode = QRX_D(0);
    if (!h || !h->open || h->write)
        return (uint32_t)IFFERR_NOSCOPE;
    for (;;) {
        int32_t r = step(h);
        ctx_t *c = &h->st[h->depth];
        if (r < 0)
            return (uint32_t)r;
        if (r == 2) {
            h->pending_pop = 1;
            if (mode != IFFPARSE_SCAN || registered(h, R_EXIT, c->type, c->id))
                return (uint32_t)IFFERR_EOC;
            continue;
        }
        if (!is_group(c->id)) {
            if (registered(h, R_PROP, c->type, c->id) || registered(h, R_COLL, c->type, c->id)) {
                int32_t e = take_chunk(h, c, registered(h, R_COLL, c->type, c->id));
                if (e)
                    return (uint32_t)e;
            }
        }
        if (mode != IFFPARSE_SCAN)
            return 0;
        if (registered(h, R_STOP, c->type, c->id))
            return 0;
    }
}

static uint32_t f_readchunkbytes(qrx_mos_t *m)
{
    iffh_t *h = find(m, QRX_A(0));
    ctx_t *c;
    uint32_t buf = QRX_A(1), n = QRX_D(0);
    if (!h || !h->depth || h->write)
        return (uint32_t)IFFERR_EOF;
    c = &h->st[h->depth];
    if (n > c->size - c->scan)
        n = c->size - c->scan;
    if (!ensure(h, c->data + c->scan + n))
        return (uint32_t)IFFERR_READ;
    if (n && (uint64_t)buf + n <= m->mem_size)
        memcpy(m->mem + buf, h->buf + c->data + c->scan, n);
    c->scan += n;
    cn_sync(h, c);
    return n;
}

static uint32_t f_readchunkrecords(qrx_mos_t *m)
{
    uint32_t per = QRX_D(0), num = QRX_D(1), save = QRX_D(0), r;
    iffh_t *h = find(m, QRX_A(0));
    ctx_t *c;
    if (!h || !h->depth || !per)
        return 0;
    c = &h->st[h->depth];
    if ((c->size - c->scan) / per < num)
        num = (c->size - c->scan) / per;
    qrx_mos_setreg(m, QRX_MOS_EH_D(0), per * num);
    r = f_readchunkbytes(m);
    qrx_mos_setreg(m, QRX_MOS_EH_D(0), save);
    return (int32_t)r < 0 ? r : num;
}

static uint32_t f_pushchunk(qrx_mos_t *m)
{
    iffh_t *h = find(m, QRX_A(0));
    uint32_t type = QRX_D(0), id = QRX_D(1), size = QRX_D(2), head;
    ctx_t *c;
    if (!h || !h->open || !h->write)
        return (uint32_t)IFFERR_NOSCOPE;
    if (!h->depth && !is_group(id))
        return (uint32_t)IFFERR_NOTIFF;
    head = is_group(id) ? 12 : 8;
    if (!grow(h, h->have + head))
        return (uint32_t)IFFERR_NOMEM;
    put32(h->buf + h->have, id);
    put32(h->buf + h->have + 4, size);
    if (is_group(id))
        put32(h->buf + h->have + 8, type);
    else if (h->depth)
        type = h->st[h->depth].type;
    h->have += 8;
    c = push_ctx(h, id, type, size, h->have);
    if (!c)
        return (uint32_t)IFFERR_NOMEM;
    if (is_group(id)) {
        h->have += 4;
        c->scan = 4;
        cn_sync(h, c);
    }
    return 0;
}

static uint32_t f_popchunk(qrx_mos_t *m)
{
    iffh_t *h = find(m, QRX_A(0));
    if (!h || !h->open)
        return (uint32_t)IFFERR_EOF;
    if (!h->write) {
        if (!h->depth)
            return (uint32_t)IFFERR_EOF;
        pop_ctx(h);
        return 0;
    }
    return (uint32_t)pop_write(h);
}

static uint32_t f_writechunkbytes(qrx_mos_t *m)
{
    iffh_t *h = find(m, QRX_A(0));
    uint32_t buf = QRX_A(1), n = QRX_D(0);
    ctx_t *c;
    if (!h || !h->depth || !h->write)
        return (uint32_t)IFFERR_EOF;
    if ((uint64_t)buf + n > m->mem_size || !grow(h, h->have + n))
        return (uint32_t)IFFERR_NOMEM;
    memcpy(h->buf + h->have, m->mem + buf, n);
    h->have += n;
    c = &h->st[h->depth];
    c->scan += n;
    cn_sync(h, c);
    return n;
}

static uint32_t f_writechunkrecords(qrx_mos_t *m)
{
    uint32_t per = QRX_D(0), num = QRX_D(1), save = QRX_D(0), r;
    qrx_mos_setreg(m, QRX_MOS_EH_D(0), per * num);
    r = f_writechunkbytes(m);
    qrx_mos_setreg(m, QRX_MOS_EH_D(0), save);
    return (int32_t)r < 0 ? r : num;
}

static uint32_t reg_one(qrx_mos_t *m, int kind, uint32_t iffa, uint32_t type, uint32_t id)
{
    iffh_t *h = find(m, iffa);
    if (!h)
        return (uint32_t)IFFERR_NOMEM;
    if (!registered(h, kind, type, id)) {
        if (h->nreg >= MAX_REG)
            return (uint32_t)IFFERR_NOMEM;
        h->reg[h->nreg].kind = kind;
        h->reg[h->nreg].type = type;
        h->reg[h->nreg].id = id;
        h->nreg++;
    }
    return 0;
}

static uint32_t reg_many(qrx_mos_t *m, int kind)
{
    uint32_t arr = QRX_A(1), n = QRX_D(0), i, r;
    for (i = 0; i < n; i++)
        if ((r = reg_one(m, kind, QRX_A(0), RD32(arr + 8 * i), RD32(arr + 8 * i + 4))) != 0)
            return r;
    return 0;
}

static uint32_t f_stopchunk(qrx_mos_t *m) { return reg_one(m, R_STOP, QRX_A(0), QRX_D(0), QRX_D(1)); }
static uint32_t f_propchunk(qrx_mos_t *m) { return reg_one(m, R_PROP, QRX_A(0), QRX_D(0), QRX_D(1)); }
static uint32_t f_collchunk(qrx_mos_t *m) { return reg_one(m, R_COLL, QRX_A(0), QRX_D(0), QRX_D(1)); }
static uint32_t f_stoponexit(qrx_mos_t *m) { return reg_one(m, R_EXIT, QRX_A(0), QRX_D(0), QRX_D(1)); }
static uint32_t f_stopchunks(qrx_mos_t *m) { return reg_many(m, R_STOP); }
static uint32_t f_propchunks(qrx_mos_t *m) { return reg_many(m, R_PROP); }
static uint32_t f_collchunks(qrx_mos_t *m) { return reg_many(m, R_COLL); }

static uint32_t f_findprop(qrx_mos_t *m)
{
    iffh_t *h = find(m, QRX_A(0));
    item_t *it = h ? find_item(h, IDENT_PROP, QRX_D(0), QRX_D(1)) : NULL;
    return it ? it->lci + 20 : 0;
}

static uint32_t f_findcollection(qrx_mos_t *m)
{
    iffh_t *h = find(m, QRX_A(0));
    item_t *it = h ? find_item(h, IDENT_COLL, QRX_D(0), QRX_D(1)) : NULL;
    return it ? it->lci + 20 : 0;
}

static uint32_t f_currentchunk(qrx_mos_t *m)
{
    iffh_t *h = find(m, QRX_A(0));
    return h && h->depth ? h->st[h->depth].cn : 0;
}

static uint32_t f_parentchunk(qrx_mos_t *m)
{
    uint32_t cn = QRX_A(0);
    iffh_t *h;
    unsigned d;
    for (h = handles; h; h = h->next)
        if (h->m == m)
            for (d = 2; d <= h->depth; d++)
                if (h->st[d].cn == cn)
                    return h->st[d - 1].cn;
    return 0;
}

static uint32_t f_findpropcontext(qrx_mos_t *m)
{
    iffh_t *h = find(m, QRX_A(0));
    unsigned d;
    if (!h)
        return 0;
    for (d = h->depth; d > 0; d--)
        if (h->st[d].id == ID_FORM || h->st[d].id == ID_PROP)
            return h->st[d].cn;
    return 0;
}

static uint32_t f_alloclocalitem(qrx_mos_t *m)
{
    return new_lci(m, QRX_D(0), QRX_D(1), QRX_D(2), QRX_D(3));
}

static uint32_t f_localitemdata(qrx_mos_t *m)
{
    return QRX_A(0) ? QRX_A(0) + 20 : 0;
}

static uint32_t f_freelocalitem(qrx_mos_t *m)
{
    if (QRX_A(0))
        qrx_mos_dealloc(m, QRX_A(0));
    return 0;
}

static uint32_t f_findlocalitem(qrx_mos_t *m)
{
    iffh_t *h = find(m, QRX_A(0));
    item_t *it = h ? find_item(h, QRX_D(2), QRX_D(0), QRX_D(1)) : NULL;
    return it ? it->lci : 0;
}

static uint32_t f_storelocalitem(qrx_mos_t *m)
{
    iffh_t *h = find(m, QRX_A(0));
    uint32_t l = QRX_A(1), pos = QRX_D(0);
    ctx_t *c;
    if (!h || !l)
        return (uint32_t)IFFERR_NOSCOPE;
    if (pos == 1)
        c = &h->st[0];
    else if (pos == 3 && h->depth)
        c = prop_home(h);
    else
        c = &h->st[h->depth];
    return store_item(c, RD32(l + 16), RD32(l + 12), RD32(l + 8), l) ? 0 : (uint32_t)IFFERR_NOMEM;
}

static uint32_t f_storeitemincontext(qrx_mos_t *m)
{
    iffh_t *h = find(m, QRX_A(0));
    uint32_t l = QRX_A(1), cn = QRX_A(2);
    unsigned d;
    if (h && l)
        for (d = 0; d <= h->depth; d++)
            if (h->st[d].cn == cn || (!d && !cn)) {
                store_item(&h->st[d], RD32(l + 16), RD32(l + 12), RD32(l + 8), l);
                break;
            }
    return 0;
}

/* struct ClipboardHandle: IOClipReq (52 bytes; io_Unit 24 holds the unit), two MsgPorts */
static uint32_t f_openclipboard(qrx_mos_t *m)
{
    uint32_t c = qrx_mos_alloc(m, 52 + 34 + 34, MEMF_CLEAR);
    if (c)
        WR32(c + 24, QRX_D(0));
    return c;
}

static uint32_t f_closeclipboard(qrx_mos_t *m)
{
    if (QRX_A(0))
        qrx_mos_dealloc(m, QRX_A(0));
    return 0;
}

static int good_char(uint32_t c) { return c >= 0x20 && c <= 0x7E; }

static uint32_t f_goodid(qrx_mos_t *m)
{
    uint32_t id = QRX_D(0);
    int i;
    if ((id >> 24) == ' ')
        return 0;
    for (i = 0; i < 4; i++)
        if (!good_char((id >> (24 - 8 * i)) & 0xFF))
            return 0;
    return 1;
}

static uint32_t f_goodtype(qrx_mos_t *m)
{
    uint32_t id = QRX_D(0);
    int i;
    if (!f_goodid(m))
        return 0;
    for (i = 0; i < 4; i++) {
        uint32_t c = (id >> (24 - 8 * i)) & 0xFF;
        if ((c >= 'a' && c <= 'z') || (c != ' ' && (c < '0' || (c > '9' && c < 'A') || c > 'Z')))
            return 0;
    }
    return 1;
}

static uint32_t f_idtostr(qrx_mos_t *m)
{
    uint32_t id = QRX_D(0), b = QRX_A(0);
    int i;
    for (i = 0; i < 4; i++)
        qrx_mos_wr8(m, b + (uint32_t)i, (uint8_t)(id >> (24 - 8 * i)));
    qrx_mos_wr8(m, b + 4, 0);
    return b;
}

static uint32_t f_zero(qrx_mos_t *m) { (void)m; return 0; }

static const qrx_mos_func_t iffparse_funcs[] = {
    { -30, "AllocIFF", f_allociff, 0 },
    { -36, "OpenIFF", f_openiff, 0 },
    { -42, "ParseIFF", f_parseiff, 0 },
    { -48, "CloseIFF", f_closeiff, 0 },
    { -54, "FreeIFF", f_freeiff, 0 },
    { -60, "ReadChunkBytes", f_readchunkbytes, 0 },
    { -66, "WriteChunkBytes", f_writechunkbytes, 0 },
    { -72, "ReadChunkRecords", f_readchunkrecords, 0 },
    { -78, "WriteChunkRecords", f_writechunkrecords, 0 },
    { -84, "PushChunk", f_pushchunk, 0 },
    { -90, "PopChunk", f_popchunk, 0 },
    { -102, "EntryHandler", f_zero, 0 },
    { -108, "ExitHandler", f_zero, 0 },
    { -114, "PropChunk", f_propchunk, 0 },
    { -120, "PropChunks", f_propchunks, 0 },
    { -126, "StopChunk", f_stopchunk, 0 },
    { -132, "StopChunks", f_stopchunks, 0 },
    { -138, "CollectionChunk", f_collchunk, 0 },
    { -144, "CollectionChunks", f_collchunks, 0 },
    { -150, "StopOnExit", f_stoponexit, 0 },
    { -156, "FindProp", f_findprop, 0 },
    { -162, "FindCollection", f_findcollection, 0 },
    { -168, "FindPropContext", f_findpropcontext, 0 },
    { -174, "CurrentChunk", f_currentchunk, 0 },
    { -180, "ParentChunk", f_parentchunk, 0 },
    { -186, "AllocLocalItem", f_alloclocalitem, 0 },
    { -192, "LocalItemData", f_localitemdata, 0 },
    { -198, "SetLocalItemPurge", f_zero, 0 },
    { -204, "FreeLocalItem", f_freelocalitem, 0 },
    { -210, "FindLocalItem", f_findlocalitem, 0 },
    { -216, "StoreLocalItem", f_storelocalitem, 0 },
    { -222, "StoreItemInContext", f_storeitemincontext, 0 },
    { -228, "InitIFF", f_initiff, 0 },
    { -234, "InitIFFasDOS", f_initiffasdos, 0 },
    { -240, "InitIFFasClip", f_initiffasclip, 0 },
    { -246, "OpenClipboard", f_openclipboard, 0 },
    { -252, "CloseClipboard", f_closeclipboard, 0 },
    { -258, "GoodID", f_goodid, 0 },
    { -264, "GoodType", f_goodtype, 0 },
    { -270, "IDtoStr", f_idtostr, 0 },
};

const qrx_mos_libdef_t qrx_mos_iffparse_lib = {
    "iffparse.library", 51, 10, 64, iffparse_funcs, sizeof(iffparse_funcs) / sizeof(iffparse_funcs[0])
};

/* ------------------------------------------------------------ clipboard.device */

/* clipboard.device on the same clip files: a program that talks to the device itself (asynergyc
 * shares the clipboard with a Synergy server) reads and writes CLIPS:<unit>, which AROS'
 * clipboard.device and the iffparse above use too.  struct IOClipReq: io_Unit 24, io_Command 28,
 * io_Error 31, io_Actual 32, io_Length 36, io_Data 40, io_Offset 44, io_ClipID 48.  A write is
 * collected and becomes the clip at CMD_UPDATE. */
static struct { const qrx_mos_t *m; uint8_t *buf; uint32_t len, cap; } clip_w[256];
static int32_t clip_id;

int qrx_mos_clipdev_io(qrx_mos_t *m, uint32_t io)
{
    unsigned unit = RD32(io + 24) & 255u;
    uint16_t cmd = qrx_mos_rd16(m, io + 28);
    uint32_t len = RD32(io + 36), data = RD32(io + 40), off = RD32(io + 44);
    char host[512];
    qrx_mos_wr8(m, io + 31, 0);
    WR32(io + 32, 0);
    switch (cmd) {
    case 2: {                                   /* CMD_READ */
        FILE *f;
        uint32_t n = 0;
        if (!RD32(io + 48))
            WR32(io + 48, (uint32_t)++clip_id);
        clip_path(m, unit, host, sizeof(host));
        if (host[0] && (f = fopen(host, "rb")) != NULL) {
            if (fseek(f, (long)off, SEEK_SET) == 0) {
                if (data && qrx_mos_valid(m, data, len)) {
                    n = (uint32_t)fread(m->mem + data, 1, len, f);
                } else {                        /* io_Data NULL: skip */
                    long end;
                    fseek(f, 0, SEEK_END);
                    end = ftell(f);
                    n = end > (long)off ? (uint32_t)(end - (long)off) : 0u;
                    if (n > len)
                        n = len;
                }
            }
            fclose(f);
        }
        WR32(io + 32, n);
        WR32(io + 44, off + n);
        return 1;
    }
    case 3: {                                   /* CMD_WRITE */
        uint32_t need = off + len;
        if (!RD32(io + 48))
            WR32(io + 48, (uint32_t)++clip_id);
        if (clip_w[unit].m != m) {
            free(clip_w[unit].buf);
            memset(&clip_w[unit], 0, sizeof(clip_w[unit]));
            clip_w[unit].m = m;
        }
        if (need > clip_w[unit].cap) {
            uint32_t cap = need + 4096u;
            uint8_t *nb = (uint8_t *)realloc(clip_w[unit].buf, cap);
            if (!nb) {
                qrx_mos_wr8(m, io + 31, (uint8_t)-4);   /* IOERR_BADLENGTH */
                return 1;
            }
            memset(nb + clip_w[unit].cap, 0, cap - clip_w[unit].cap);
            clip_w[unit].buf = nb;
            clip_w[unit].cap = cap;
        }
        if (data && qrx_mos_valid(m, data, len))
            memcpy(clip_w[unit].buf + off, m->mem + data, len);
        if (need > clip_w[unit].len)
            clip_w[unit].len = need;
        WR32(io + 32, len);
        WR32(io + 44, need);
        return 1;
    }
    case 4: {                                   /* CMD_UPDATE: the written clip is the clip now */
        FILE *f;
        clip_path(m, unit, host, sizeof(host));
        if (clip_w[unit].m == m && clip_w[unit].buf && host[0] && (f = fopen(host, "wb")) != NULL) {
            fwrite(clip_w[unit].buf, 1, clip_w[unit].len, f);
            fclose(f);
        }
        if (clip_w[unit].m == m) {
            free(clip_w[unit].buf);
            memset(&clip_w[unit], 0, sizeof(clip_w[unit]));
        }
        return 1;
    }
    case 9:                                     /* CBD_POST: the clip is there at once */
        WR32(io + 48, (uint32_t)++clip_id);
        return 1;
    case 10: case 11:                           /* CBD_CURRENTREADID / CBD_CURRENTWRITEID */
        WR32(io + 48, (uint32_t)clip_id);
        return 1;
    case 12:                                    /* CBD_CHANGEHOOK: accepted, never called */
    case 5: case 8:                             /* CMD_CLEAR, CMD_FLUSH */
        return 1;
    }
    return 0;
}
