/*
 * QRXOS3: 68k picture datatypes (LumiPNG, LumiGIF, webp.datatype ...).
 *
 * datatypes.library of QRXOS3 (qrx_os4_gfx.c) decodes PNG, JPEG and ILBM itself. For any other
 * picture it asks here: the 68k descriptors in SYS:Devs/DataTypes68k/ (and the program's
 * PROGDIR:Devs/DataTypes/) are read (FORM DTYP: DTHD, and DTCD, the descriptor's own 68k
 * recognition function, which gets a DTHookContext with the file's first bytes), the class
 * of the first one that takes the file ("datatypes/<basename>.datatype", from SYS:Classes68k/
 * and the other places of qrx_os3_open68) is opened, ObtainEngine (-30) gives its class and
 * NewObjectA makes the object with DTA_Handle on the file, as datatypes.library does.
 *
 * The class is a subclass of picture.datatype, here a built-in class (qrx_os4_boopsi.c,
 * B_PICDT) whose methods come to picdt(): it keeps the BitMapHeader, the colour registers and
 * the pixels the subclass writes (PDTM_WRITEPIXELARRAY in every format of picture.datatype V43,
 * or a planar PDTA_BitMap). Once the object is made, the picture becomes an ordinary picture
 * object of qrx_os4_gfx.c (ARGB), and the 68k object is disposed of.
 */
#include "qrx_os3.h"
#include "qrx_os4.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define RD16(a) qrx_mos_rd16(m, (a))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define RD8(a) qrx_mos_rd8(m, (a))
#define WR8(a, v) qrx_mos_wr8(m, (a), (uint8_t)(v))
#define MEMF_CLEAR (1u << 16)

#define OM_NEW 0x101u
#define OM_DISPOSE 0x102u
#define OM_SET 0x103u
#define OM_GET 0x104u
#define OM_UPDATE 0x106u
#define DTM_FRAMEBOX 0x601u
#define DTM_PROCLAYOUT 0x602u
#define DTM_ASYNCLAYOUT 0x603u
#define PDTM_WRITEPIXELARRAY 0x660u
#define PDTM_READPIXELARRAY 0x661u

#define DTA_Dummy 0x80001000u
#define DTA_SourceAddress (DTA_Dummy + 39)
#define DTA_SourceSize (DTA_Dummy + 40)
#define DTA_Name (DTA_Dummy + 100)
#define DTA_SourceType (DTA_Dummy + 101)
#define DTA_Handle (DTA_Dummy + 102)
#define DTA_DataType (DTA_Dummy + 103)
#define DTA_NominalHoriz (DTA_Dummy + 125)
#define DTA_NominalVert (DTA_Dummy + 124)
#define PDTA_ModeID (DTA_Dummy + 200)
#define PDTA_BitMapHeader (DTA_Dummy + 201)
#define PDTA_BitMap (DTA_Dummy + 202)
#define PDTA_ColorRegisters (DTA_Dummy + 203)
#define PDTA_CRegs (DTA_Dummy + 204)
#define PDTA_GRegs (DTA_Dummy + 205)
#define PDTA_ColorTable (DTA_Dummy + 206)
#define PDTA_ColorTable2 (DTA_Dummy + 207)
#define PDTA_NumColors (DTA_Dummy + 209)
#define PDTA_NumAlloc (DTA_Dummy + 210)
#define PDTA_DestBitMap (DTA_Dummy + 215)
#define PDTA_ClassBitMap (DTA_Dummy + 216)
#define PDTA_SourceMode (DTA_Dummy + 250)
#define PDTA_DestMode (DTA_Dummy + 251)
#define PDTA_AlphaChannel (DTA_Dummy + 256)
#define DTST_FILE 2u
#define DTST_MEMORY 5u

/* ------------------------------------------------------------ picture.datatype (built in) */

typedef struct {
    uint32_t obj;
    uint32_t bmh, cmap, cregs, gregs, ctab;   /* guest: BitMapHeader, ColorRegisters, CRegs, GRegs, ColorTable */
    uint32_t ncolors, modeid, bm, srcmode, alpha;
    uint32_t fh, name, stype, saddr, ssize;   /* the source, for the subclass' GetDTAttrs */
    uint8_t *argb;                            /* the pixels written (host), w x h */
    uint32_t w, h;
} pic_t;

#define MAX_PIC 16
static pic_t pics[MAX_PIC];

/* the source of the object being made now (NewObjectA's tags carry it too) */
static uint32_t cur_fh, cur_name, cur_stype, cur_saddr, cur_ssize;

static pic_t *pic_of(uint32_t obj)
{
    unsigned i;
    for (i = 0; obj && i < MAX_PIC; i++)
        if (pics[i].obj == obj)
            return &pics[i];
    return NULL;
}

static void pic_free(qrx_mos_t *m, pic_t *p)
{
    if (p->bmh) qrx_mos_dealloc(m, p->bmh);
    if (p->cmap) qrx_mos_dealloc(m, p->cmap);
    if (p->cregs) qrx_mos_dealloc(m, p->cregs);
    if (p->gregs) qrx_mos_dealloc(m, p->gregs);
    if (p->ctab) qrx_mos_dealloc(m, p->ctab);
    free(p->argb);
    memset(p, 0, sizeof(*p));
}

static void pic_tags(qrx_mos_t *m, pic_t *p, uint32_t tags)
{
    uint32_t i;
    for (i = 0; tags && i < 128; i++) {
        uint32_t t = RD32(tags + 8u * i), v = RD32(tags + 8u * i + 4u);
        if (t == 0)
            break;
        if (t == 2) { tags = v; i = (uint32_t)-1; continue; }
        if (t == 3) { i += v; continue; }
        switch (t) {
        case PDTA_ModeID: p->modeid = v; break;
        case PDTA_NumColors: p->ncolors = v > 256 ? 256 : v; break;
        case PDTA_BitMap: case PDTA_ClassBitMap: p->bm = v; break;
        case PDTA_SourceMode: p->srcmode = v; break;
        case PDTA_AlphaChannel: p->alpha = v; break;
        case DTA_Handle: p->fh = v; break;
        case DTA_Name: p->name = v; break;
        case DTA_SourceType: p->stype = v; break;
        case DTA_SourceAddress: p->saddr = v; break;
        case DTA_SourceSize: p->ssize = v; break;
        }
    }
}

static int pic_get(qrx_mos_t *m, pic_t *p, uint32_t a, uint32_t st)
{
    uint32_t v;
    switch (a) {
    case DTA_Handle: v = p->fh; break;
    case DTA_Name: v = p->name; break;
    case DTA_SourceType: v = p->stype; break;
    case DTA_SourceAddress: v = p->saddr; break;
    case DTA_SourceSize: v = p->ssize; break;
    case PDTA_ModeID: v = p->modeid; break;
    case PDTA_BitMapHeader: v = p->bmh; break;
    case PDTA_ColorRegisters: v = p->cmap; break;
    case PDTA_CRegs: v = p->cregs; break;
    case PDTA_GRegs: v = p->gregs; break;
    case PDTA_ColorTable: case PDTA_ColorTable2: v = p->ctab; break;
    case PDTA_NumColors: case PDTA_NumAlloc: v = p->ncolors; break;
    case PDTA_BitMap: case PDTA_ClassBitMap: case PDTA_DestBitMap: v = p->bm; break;
    case PDTA_SourceMode: v = p->srcmode; break;
    case PDTA_DestMode: v = 1; break;                    /* PMODE_V43 */
    case PDTA_AlphaChannel: v = p->alpha; break;
    case DTA_NominalHoriz: v = RD16(p->bmh); break;
    case DTA_NominalVert: v = RD16(p->bmh + 2); break;
    default:
        if (a < DTA_Dummy || a >= DTA_Dummy + 0x1000u)
            return 0;
        v = 0;                                           /* DTA_ObjName, PDTA_Screen ...: none */
        break;
    }
    if (st)
        WR32(st, v);
    return 1;
}

/* PDTM_WRITEPIXELARRAY { MethodID, PixelData, PixelFormat, PixelArrayMod, Left, Top, Width, Height } */
static uint32_t pic_write(qrx_mos_t *m, pic_t *p, uint32_t msg)
{
    uint32_t data = RD32(msg + 4), fmt = RD32(msg + 8), mod = RD32(msg + 12), l = RD32(msg + 16),
             t = RD32(msg + 20), w = RD32(msg + 24), h = RD32(msg + 28), x, y;
    static const unsigned bpp[] = { 3, 4, 4, 1, 1 };     /* PBPAFMT_RGB, RGBA, ARGB, LUT8, GREY8 */
    if (!p->argb) {
        p->w = RD16(p->bmh);
        p->h = RD16(p->bmh + 2);
        if (!p->w || !p->h || p->w > 16384 || p->h > 16384 || !(p->argb = (uint8_t *)calloc((size_t)p->w * p->h, 4)))
            return 0;
    }
    if (fmt > 4 || !data || !qrx_mos_valid(m, data, (h ? h - 1 : 0) * mod + w * bpp[fmt]))
        return 0;
    for (y = 0; y < h && t + y < p->h; y++) {
        const uint8_t *s = m->mem + data + y * mod;
        uint8_t *d = p->argb + ((size_t)(t + y) * p->w + l) * 4u;
        for (x = 0; x < w && l + x < p->w; x++, d += 4) {
            switch (fmt) {
            case 0: d[0] = 0xFF; d[1] = s[3 * x]; d[2] = s[3 * x + 1]; d[3] = s[3 * x + 2]; break;
            case 1: d[0] = s[4 * x + 3]; d[1] = s[4 * x]; d[2] = s[4 * x + 1]; d[3] = s[4 * x + 2]; break;
            case 2: memcpy(d, s + 4 * x, 4); break;
            case 3: {
                uint32_t c = p->cmap + 3u * s[x];
                d[0] = 0xFF; d[1] = RD8(c); d[2] = RD8(c + 1); d[3] = RD8(c + 2);
                break;
            }
            default: d[0] = 0xFF; d[1] = d[2] = d[3] = s[x]; break;
            }
        }
    }
    return 1;
}

static uint32_t picdt(qrx_mos_t *m, qrx_os4_t *o, uint32_t cl, uint32_t obj, uint32_t msg)
{
    uint32_t id = msg ? RD32(msg) : 0, r;
    pic_t *p;
    unsigned i;
    switch (id) {
    case OM_NEW:
        r = qrx_os4_boopsi_super(m, o, cl, obj, msg);
        if (!r)
            return 0;
        for (i = 0, p = NULL; i < MAX_PIC && !p; i++)
            if (!pics[i].obj)
                p = &pics[i];
        if (!p)
            return r;
        memset(p, 0, sizeof(*p));
        p->obj = r;
        p->bmh = qrx_mos_alloc(m, 20, MEMF_CLEAR);
        p->cmap = qrx_mos_alloc(m, 256 * 3, MEMF_CLEAR);
        p->cregs = qrx_mos_alloc(m, 256 * 12, MEMF_CLEAR);
        p->gregs = qrx_mos_alloc(m, 256 * 12, MEMF_CLEAR);
        p->ctab = qrx_mos_alloc(m, 256, MEMF_CLEAR);
        p->fh = cur_fh;
        p->name = cur_name;
        p->stype = cur_stype;
        p->saddr = cur_saddr;
        p->ssize = cur_ssize;
        p->srcmode = 0;                                  /* PMODE_V42 until the subclass says */
        if (p->bmh) {
            WR8(p->bmh + 14, 1);                         /* x/y aspect */
            WR8(p->bmh + 15, 1);
        }
        pic_tags(m, p, RD32(msg + 4));
        return r;
    case OM_SET:
    case OM_UPDATE:
        if ((p = pic_of(obj)) != NULL)
            pic_tags(m, p, RD32(msg + 4));
        qrx_os4_boopsi_super(m, o, cl, obj, msg);
        return 1;
    case OM_GET:
        if ((p = pic_of(obj)) != NULL && pic_get(m, p, RD32(msg + 4), RD32(msg + 8)))
            return 1;
        return qrx_os4_boopsi_super(m, o, cl, obj, msg);
    case OM_DISPOSE:
        if ((p = pic_of(obj)) != NULL)
            pic_free(m, p);
        return qrx_os4_boopsi_super(m, o, cl, obj, msg);
    case PDTM_WRITEPIXELARRAY:
        return (p = pic_of(obj)) != NULL ? pic_write(m, p, msg) : 0;
    case DTM_FRAMEBOX: case DTM_PROCLAYOUT: case DTM_ASYNCLAYOUT:
        return 1;
    default:
        return qrx_os4_boopsi_super(m, o, cl, obj, msg);
    }
}

/* a planar struct BitMap (up to 8 planes) with the colour registers as ARGB */
static uint8_t *planar_argb(qrx_mos_t *m, pic_t *p, uint32_t *w, uint32_t *h)
{
    uint32_t bm = p->bm, bpr, rows, depth, x, y, k, pl[8];
    uint8_t *out;
    if (!bm || !qrx_mos_valid(m, bm, 40))
        return NULL;
    bpr = RD16(bm);
    rows = RD16(bm + 2);
    depth = RD8(bm + 5);
    *w = RD16(p->bmh) ? RD16(p->bmh) : bpr * 8u;
    *h = RD16(p->bmh + 2) ? RD16(p->bmh + 2) : rows;
    if (!depth || depth > 8 || *w > bpr * 8u || *h > rows)
        return NULL;
    for (k = 0; k < depth; k++)
        if (!(pl[k] = RD32(bm + 8u + 4u * k)) || !qrx_mos_valid(m, pl[k], bpr * rows))
            return NULL;
    if (!(out = (uint8_t *)malloc((size_t)*w * *h * 4u)))
        return NULL;
    for (y = 0; y < *h; y++)
        for (x = 0; x < *w; x++) {
            uint32_t c = 0, a;
            uint8_t *d = out + ((size_t)y * *w + x) * 4u;
            for (k = 0; k < depth; k++)
                c |= (uint32_t)((m->mem[pl[k] + y * bpr + (x >> 3)] >> (7 - (x & 7))) & 1) << k;
            a = p->cmap + 3u * c;
            d[0] = 0xFF; d[1] = RD8(a); d[2] = RD8(a + 1); d[3] = RD8(a + 2);
        }
    return out;
}

/* ------------------------------------------------------------ the descriptors */

typedef struct {
    char name[40];           /* dth_Name: "LumiGIF" */
    char base[40];           /* dth_BaseName: the class is datatypes/<base>.datatype */
    uint32_t group;
    int pri;
    uint16_t mask[64];
    unsigned masklen;
    int iscase;
    uint32_t code;           /* the DTCD function (guest), 0 none */
    unsigned order;          /* as read: PROGDIR's first, for equal priorities */
} desc_t;

#define MAX_DESC 64
static desc_t descs[MAX_DESC];
static unsigned ndesc;
static int desc_read;

static uint32_t be32(const uint8_t *d) { return (uint32_t)d[0] << 24 | (uint32_t)d[1] << 16 | (uint32_t)d[2] << 8 | d[3]; }

static void desc_load(qrx_mos_t *m, const char *host)
{
    FILE *f = fopen(host, "rb");
    uint8_t *buf;
    size_t n, pos;
    desc_t d;
    int have = 0;
    if (!f)
        return;
    if (!(buf = (uint8_t *)malloc(1u << 20))) {
        fclose(f);
        return;
    }
    n = fread(buf, 1, 1u << 20, f);
    fclose(f);
    if (n < 12 || memcmp(buf, "FORM", 4) || memcmp(buf + 8, "DTYP", 4) || ndesc >= MAX_DESC) {
        free(buf);
        return;
    }
    memset(&d, 0, sizeof(d));
    for (pos = 12; pos + 8 <= n;) {
        uint32_t cl = be32(buf + pos + 4);
        const uint8_t *c = buf + pos + 8;
        if (pos + 8 + cl > n)
            break;
        if (!memcmp(buf + pos, "DTHD", 4) && cl >= 32) {
            /* struct DataTypeHeader with offsets for pointers: Name, BaseName, Pattern, Mask,
             * GroupID, ID, MaskLen (W), Pad, Flags (W), Priority (W) */
            uint32_t nm = be32(c), bn = be32(c + 4), mk = be32(c + 12), i;
            if (nm < cl)
                snprintf(d.name, sizeof(d.name), "%.*s", (int)(cl - nm), (const char *)c + nm);
            d.group = be32(c + 16);
            d.masklen = (unsigned)(c[24] << 8 | c[25]);
            d.iscase = (c[28] << 8 | c[29]) & 0x10;          /* DTF_CASE */
            d.pri = (int16_t)(c[30] << 8 | c[31]);
            if (bn < cl)
                snprintf(d.base, sizeof(d.base), "%.*s", (int)(cl - bn), (const char *)c + bn);
            if (d.masklen > 64)
                d.masklen = 64;
            for (i = 0; i < d.masklen && mk + 2 * i + 1 < cl; i++)
                d.mask[i] = (uint16_t)(c[mk + 2 * i] << 8 | c[mk + 2 * i + 1]);
            have = 1;
        } else if (!memcmp(buf + pos, "DTCD", 4) && cl >= 4 && be32(c) == 0x3F3) {
            /* the recognition function: a HUNK file of its own */
            uint32_t seg = 0, entry = m->entry, nsec = m->nsec;
            qrx_mos_section_t sec[QRX_MOS_MAX_SECTIONS];
            memcpy(sec, m->sec, sizeof(sec));
            if (qrx_os3_load(m, c, cl, &seg) == QRX_MOS_OK && seg)
                d.code = (seg << 2) + 4u;
            m->entry = entry;
            m->nsec = nsec;
            memcpy(m->sec, sec, sizeof(sec));
        }
        pos += 8 + cl + (cl & 1u);
    }
    free(buf);
    if (have && d.base[0] && d.group == 0x70696374u) {      /* 'pict' */
        d.order = ndesc;
        descs[ndesc++] = d;
    }
}

static int desc_cmp(const void *a, const void *b)
{
    const desc_t *x = (const desc_t *)a, *y = (const desc_t *)b;
    return x->pri != y->pri ? y->pri - x->pri : (int)x->order - (int)y->order;
}

static void desc_scan(qrx_mos_t *m)
{
    static const char *const dirs[] = { "PROGDIR:Devs/DataTypes", "SYS:Devs/DataTypes68k" };
    char host[1024], file[1300];
    unsigned k;
    desc_read = 1;
    for (k = 0; k < sizeof(dirs) / sizeof(dirs[0]); k++) {
        DIR *dp;
        struct dirent *e;
        if (!qrx_mos_host_path(m, dirs[k], host, sizeof(host)) || !(dp = opendir(host)))
            continue;
        while ((e = readdir(dp)) != NULL) {
            size_t l = strlen(e->d_name);
            if (e->d_name[0] == '.' || (l > 5 && !strcasecmp(e->d_name + l - 5, ".info")))
                continue;
            snprintf(file, sizeof(file), "%s/%s", host, e->d_name);
            desc_load(m, file);
        }
        closedir(dp);
    }
    qsort(descs, ndesc, sizeof(descs[0]), desc_cmp);
    if (m->trace)
        qrx_mos_log(m, "datatypes: %u 68k picture descriptors", ndesc);
}

static int desc_match(qrx_mos_t *m, const desc_t *d, const uint8_t *head, uint32_t hn, uint32_t dthc)
{
    unsigned i;
    if (d->masklen) {
        if (hn < d->masklen)
            return 0;
        for (i = 0; i < d->masklen; i++) {
            int16_t v = (int16_t)d->mask[i];
            uint8_t c = head[i], w = (uint8_t)v;
            if (v < 0)
                continue;                                     /* ANY */
            if (d->iscase ? c != w : (c | 0x20) != (w | 0x20) && c != w)
                return 0;
        }
    }
    if (d->code) {
        uint32_t regs[15] = { 0 };
        regs[8] = dthc;
        regs[14] = RD32(4);
        i = (qrx_mos_call_68k(m, d->code, regs) & 0xFFFFu) != 0;
        if (m->trace)
            qrx_mos_log(m, "datatypes: %s's recognition code: %s", d->base, i ? "yes" : "no");
        return (int)i;
    }
    return d->masklen != 0;
}

/* ------------------------------------------------------------ NewDTObjectA */

static uint32_t dos(qrx_mos_t *m, int32_t lvo, uint32_t d1, uint32_t d2, uint32_t d3)
{
    uint32_t d[8] = { 0xFFFFFFFFu, d1, d2, d3, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
    return qrx_os4_mos_call(m, "dos.library", lvo, d, NULL);
}

static uint32_t tag_value(qrx_mos_t *m, uint32_t list, uint32_t tag, uint32_t def)
{
    return qrx_os4_tag_value(m, list, tag, def);
}

static uint32_t dt68_new(qrx_mos_t *m, qrx_os4_t *o, uint32_t name, uint32_t tags)
{
    uint32_t st = tag_value(m, tags, DTA_SourceType, DTST_FILE), fh = 0, lock = 0, fib = 0, buf = 0, dthc = 0, tl = 0;
    uint32_t hn = 0, res = 0, own_fh = 0, saddr = 0, ssize = 0;
    uint8_t head[1024];
    unsigned k;
    if (!desc_read)
        desc_scan(m);
    if (!ndesc)
        return 0;
    if (st == DTST_MEMORY) {
        saddr = tag_value(m, tags, DTA_SourceAddress, 0);
        ssize = tag_value(m, tags, DTA_SourceSize, 0);
        if (!saddr || !ssize || !qrx_mos_valid(m, saddr, ssize))
            return 0;
        hn = ssize < sizeof(head) ? ssize : (uint32_t)sizeof(head);
        memcpy(head, m->mem + saddr, hn);
    } else {
        fh = name ? 0 : tag_value(m, tags, DTA_Handle, 0);
        if (name) {
            lock = dos(m, -84, name, (uint32_t)-2, 0);           /* Lock(name, ACCESS_READ) */
            fh = own_fh = dos(m, -30, name, 1005, 0);            /* Open(name, MODE_OLDFILE) */
        }
        if (!fh)
            goto out;
        buf = qrx_mos_alloc(m, sizeof(head), MEMF_CLEAR);
        if (!buf)
            goto out;
        hn = dos(m, -42, fh, buf, sizeof(head));                 /* Read */
        if (hn == 0xFFFFFFFFu)
            hn = 0;
        memcpy(head, m->mem + buf, hn);
        dos(m, -66, fh, 0, (uint32_t)-1);                        /* Seek(fh, 0, OFFSET_BEGINNING) */
        if (lock && (fib = qrx_mos_alloc(m, 264, MEMF_CLEAR)) != 0)
            dos(m, -102, lock, fib, 0);                          /* Examine */
    }
    if (!buf && (buf = qrx_mos_alloc(m, sizeof(head), MEMF_CLEAR)) != 0)
        qrx_mos_put(m, buf, head, hn);
    /* struct DTHookContext: SysBase, DOSBase, IFFParseBase, UtilityBase, Lock, FIB, FileHandle,
     * IFF, Buffer, BufferLength */
    dthc = qrx_mos_alloc(m, 40, MEMF_CLEAR);
    tl = qrx_mos_alloc(m, 8 * 8, MEMF_CLEAR);
    if (!dthc || !tl || !buf)
        goto out;
    WR32(dthc, RD32(4));
    WR32(dthc + 4, qrx_mos_find_lib(m, "dos.library", 0));
    WR32(dthc + 8, qrx_mos_find_lib(m, "iffparse.library", 0));
    WR32(dthc + 12, qrx_mos_find_lib(m, "utility.library", 0));
    WR32(dthc + 16, lock);
    WR32(dthc + 20, fib);
    WR32(dthc + 24, fh);
    WR32(dthc + 32, buf);
    WR32(dthc + 36, hn);
    for (k = 0; k < ndesc && !res; k++) {
        char path[64];
        uint32_t base, cl, obj, w = 0, h = 0, i = 0;
        uint8_t *pix;
        pic_t *p;
        if (!desc_match(m, &descs[k], head, hn, dthc))
            continue;
        snprintf(path, sizeof(path), "datatypes/%s.datatype", descs[k].base);
        base = qrx_os3_open68(m, path, 0);
        if (!base) {
            qrx_mos_log(m, "datatypes: %s takes the file, but there is no 68k class %s", descs[k].base, path);
            continue;
        }
        {
            uint32_t regs[15] = { 0 };
            regs[14] = base;
            cl = qrx_mos_call_68k(m, base - 30u, regs);          /* ObtainEngine */
        }
        if (!cl) {
            qrx_mos_log(m, "datatypes: %s: ObtainEngine gave no class", path);
            continue;
        }
        if (fh)
            dos(m, -66, fh, 0, (uint32_t)-1);
        WR32(tl + 8 * i, DTA_SourceType); WR32(tl + 8 * i + 4, st == DTST_MEMORY ? DTST_MEMORY : DTST_FILE); i++;
        if (st == DTST_MEMORY) {
            WR32(tl + 8 * i, DTA_SourceAddress); WR32(tl + 8 * i + 4, saddr); i++;
            WR32(tl + 8 * i, DTA_SourceSize); WR32(tl + 8 * i + 4, ssize); i++;
        } else {
            WR32(tl + 8 * i, DTA_Handle); WR32(tl + 8 * i + 4, fh); i++;
            WR32(tl + 8 * i, DTA_Name); WR32(tl + 8 * i + 4, name); i++;
        }
        WR32(tl + 8 * i, 0);
        cur_fh = st == DTST_MEMORY ? 0 : fh;
        cur_name = name;
        cur_stype = st == DTST_MEMORY ? DTST_MEMORY : DTST_FILE;
        cur_saddr = saddr;
        cur_ssize = ssize;
        obj = qrx_os4_boopsi_new(m, o, cl, tl);
        cur_fh = cur_name = cur_saddr = cur_ssize = 0;
        if (!obj) {
            qrx_mos_log(m, "datatypes: %s did not make the object", path);
            continue;
        }
        p = pic_of(obj);
        pix = NULL;
        if (p && p->argb) {
            pix = p->argb;
            p->argb = NULL;
            w = p->w;
            h = p->h;
        } else if (p && p->bm) {
            pix = planar_argb(m, p, &w, &h);
        }
        if (pix) {
            int alpha = p->alpha || RD8(p->bmh + 9) == 4;        /* mskHasAlpha */
            if (!alpha) {
                size_t j;
                for (j = 0; j < (size_t)w * h; j++)
                    pix[4 * j] = 0xFF;
            }
            res = qrx_os4_dt_from_argb(m, pix, w, h, alpha);
            if (m->trace)
                qrx_mos_log(m, "datatypes: %s: %ux%u picture%s, first pixel %02x%02x%02x%02x", path, w, h,
                            alpha ? " with alpha" : "", pix[0], pix[1], pix[2], pix[3]);
            free(pix);
        } else
            qrx_mos_log(m, "datatypes: %s made an object without pixels", path);
        qrx_os4_boopsi_dispose(m, o, obj);
    }
out:
    if (own_fh)
        dos(m, -36, own_fh, 0, 0);
    else if (fh)
        dos(m, -66, fh, 0, (uint32_t)-1);
    if (lock)
        dos(m, -90, lock, 0, 0);                                 /* UnLock */
    if (fib) qrx_mos_dealloc(m, fib);
    if (buf) qrx_mos_dealloc(m, buf);
    if (dthc) qrx_mos_dealloc(m, dthc);
    if (tl) qrx_mos_dealloc(m, tl);
    return res;
}

/* ObtainDataTypeA(type, handle, attrs): a struct DataType for a picture the built-in decoders or
 * a 68k descriptor take (DTView2 asks before NewDTObject: "Unknow file!" for 0). The record:
 * DataType { Node1, Node2, Header at 28, ToolList at 32, FunctionName 46, AttrList 50, Length 54 }
 * and its DataTypeHeader { Name, BaseName, Pattern, Mask, GroupID, ID, MaskLen, Pad, Flags, Pri } */
#define DTST_RAM 1u
static uint32_t dt68_obtain(qrx_mos_t *m, qrx_os4_t *o, uint32_t type, uint32_t handle, uint32_t attrs)
{
    uint32_t fh = 0, buf = 0, dthc = 0, fib = 0, nbuf = 0, hn = 0, rec = 0, saddr = 0, ssize = 0;
    uint8_t head[1024];
    const char *name = NULL, *base = NULL;
    uint32_t group = 0x70696374u, id = 0;                    /* 'pict' */
    unsigned k;
    (void)o;
    if (type == DTST_FILE) {
        if (!handle || !(nbuf = qrx_mos_alloc(m, 512, MEMF_CLEAR)))
            return 0;
        if (!dos(m, -402, handle, nbuf, 512) || !(fh = dos(m, -30, nbuf, 1005, 0)))   /* NameFromLock, Open */
            goto out;
        if (!(buf = qrx_mos_alloc(m, sizeof(head), MEMF_CLEAR)))
            goto out;
        hn = dos(m, -42, fh, buf, sizeof(head));
        if (hn == 0xFFFFFFFFu)
            hn = 0;
        memcpy(head, m->mem + buf, hn);
        dos(m, -66, fh, 0, (uint32_t)-1);
        if ((fib = qrx_mos_alloc(m, 264, MEMF_CLEAR)) != 0)
            dos(m, -102, handle, fib, 0);                        /* Examine */
    } else if (type == DTST_MEMORY || type == DTST_RAM) {
        saddr = tag_value(m, attrs, DTA_SourceAddress, 0);
        ssize = tag_value(m, attrs, DTA_SourceSize, 0);
        if (!saddr || !ssize || !qrx_mos_valid(m, saddr, ssize))
            return 0;
        hn = ssize < sizeof(head) ? ssize : (uint32_t)sizeof(head);
        memcpy(head, m->mem + saddr, hn);
        if ((buf = qrx_mos_alloc(m, sizeof(head), MEMF_CLEAR)) != 0)
            qrx_mos_put(m, buf, head, hn);
    } else
        return 0;
    /* the built-in ones of qrx_os4_gfx.c first, as NewDTObjectA tries them first */
    if (hn >= 8 && !memcmp(head, "\x89PNG", 4)) { name = "PNG"; base = "png"; id = 0x706e6720u; }
    else if (hn >= 3 && head[0] == 0xFF && head[1] == 0xD8 && head[2] == 0xFF) { name = "JPEG"; base = "jpeg"; id = 0x6a706567u; }
    else if (hn >= 12 && !memcmp(head, "FORM", 4) && (!memcmp(head + 8, "ILBM", 4) || !memcmp(head + 8, "PBM ", 4))) {
        name = "ILBM"; base = "ilbm"; id = 0x696c626du;
    } else if (hn >= 12 && !memcmp(head, "FORM", 4) && !memcmp(head + 8, "8SVX", 4)) {
        name = "8SVX"; base = "8svx"; id = 0x38737678u; group = 0x736f756eu;    /* 'soun' */
    } else {
        if (!desc_read)
            desc_scan(m);
        dthc = qrx_mos_alloc(m, 40, MEMF_CLEAR);
        if (dthc && buf) {
            WR32(dthc, RD32(4));
            WR32(dthc + 4, qrx_mos_find_lib(m, "dos.library", 0));
            WR32(dthc + 8, qrx_mos_find_lib(m, "iffparse.library", 0));
            WR32(dthc + 12, qrx_mos_find_lib(m, "utility.library", 0));
            WR32(dthc + 16, type == DTST_FILE ? handle : 0);
            WR32(dthc + 20, fib);
            WR32(dthc + 24, fh);
            WR32(dthc + 32, buf);
            WR32(dthc + 36, hn);
            for (k = 0; k < ndesc && !name; k++)
                if (desc_match(m, &descs[k], head, hn, dthc)) {
                    name = descs[k].name[0] ? descs[k].name : descs[k].base;
                    base = descs[k].base;
                }
        }
    }
    if (name) {
        size_t ln = strlen(name), lb = strlen(base);
        rec = qrx_mos_alloc(m, 64 + 32 + (uint32_t)(ln + lb) + 8, MEMF_CLEAR);
        if (rec) {
            uint32_t h = rec + 64, sn = h + 32, sb = sn + (uint32_t)ln + 1, sp = sb + (uint32_t)lb + 1;
            qrx_mos_put(m, sn, name, (uint32_t)ln);
            qrx_mos_put(m, sb, base, (uint32_t)lb);
            WR8(sp, '#'); WR8(sp + 1, '?');
            WR32(rec + 10, sn);                                  /* dtn_Node1.ln_Name */
            WR32(rec + 24, sn);                                  /* dtn_Node2.ln_Name */
            WR32(rec + 28, h);
            WR32(rec + 32, rec + 36);                            /* ToolList: empty */
            WR32(rec + 40, rec + 32);
            WR32(rec + 54, 64 + 32);
            WR32(h, sn);
            WR32(h + 4, sb);
            WR32(h + 8, sp);
            WR32(h + 16, group);
            WR32(h + 20, id);
            WR16(h + 28, 0);                                     /* DTF_BINARY */
        }
        if (m->trace)
            qrx_mos_log(m, "ObtainDataTypeA: %s (%s) -> %08x", name, base, rec);
    }
out:
    if (fh)
        dos(m, -36, fh, 0, 0);
    if (fib) qrx_mos_dealloc(m, fib);
    if (buf) qrx_mos_dealloc(m, buf);
    if (dthc) qrx_mos_dealloc(m, dthc);
    if (nbuf) qrx_mos_dealloc(m, nbuf);
    return rec;
}

void qrx_os3_dt68_init(qrx_mos_t *m)
{
    qrx_os4_dt68_obtain_hook = dt68_obtain;
    (void)m;
    memset(pics, 0, sizeof(pics));
    ndesc = 0;
    desc_read = 0;
    qrx_os4_picdt_hook = picdt;
    qrx_os4_dt68_hook = dt68_new;
}
