/*
 * QRXMorphOS/QRXOS3: icon.library on real .info files.
 *
 * GetDiskObject reads <name>.info (the classic format of AmigaOS 1.x-3.1, which every icon starts
 * with; the OS 3.5 colour data and PNG icons that may follow are skipped) and builds a struct
 * DiskObject in guest memory: the gadget with its planar images, the default tool, the tool types
 * (programs read their settings from them on a Workbench start, LumiGram its PUBSCREEN), the
 * window of a drawer and the stack size. FindToolType and MatchToolValue work on any guest
 * tool-type array. PutDiskObject writes the classic format back (without images it writes none).
 * A PNG icon (MorphOS, AmigaOS 4) gives a DiskObject without images, its tool types and the rest
 * from the PNG's "icOn" chunk. Without a .info file GetDiskObject gives NULL, GetDiskObjectNew a default icon of the right type.
 *
 * struct DiskObject: do_Magic 0, do_Version 2, do_Gadget 4 (44 bytes: Width 8, Height 10, Flags 12,
 * GadgetRender 18, SelectRender 22, UserData 40), do_Type 48, do_DefaultTool 50, do_ToolTypes 54,
 * do_CurrentX 58, do_CurrentY 62, do_DrawerData 66, do_ToolWindow 70, do_StackSize 74; 78 bytes.
 * Everything of one DiskObject lives in one guest block list, freed together by FreeDiskObject.
 */
#include "qrx_mos.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MEMF_CLEAR (1u << 16)
#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define RD16(a) qrx_mos_rd16(m, (a))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define WR8(a, v) qrx_mos_wr8(m, (a), (uint8_t)(v))
#define DO_SIZE 78u
#define MAX_PARTS 512

/* the guest blocks of each DiskObject we made, so FreeDiskObject frees them all */
static struct dobj {
    qrx_mos_t *m;
    uint32_t dobj, n, part[MAX_PARTS];
} objs[64];

static struct dobj *track(qrx_mos_t *m, uint32_t d)
{
    unsigned i;
    for (i = 0; i < sizeof(objs) / sizeof(objs[0]); i++)
        if (!objs[i].dobj) {
            objs[i].m = m;
            objs[i].dobj = d;
            objs[i].n = 0;
            return &objs[i];
        }
    return NULL;
}

static uint32_t part(qrx_mos_t *m, struct dobj *o, uint32_t size)
{
    uint32_t p = qrx_mos_alloc(m, size ? size : 1, MEMF_CLEAR);
    if (p && o && o->n < MAX_PARTS)
        o->part[o->n++] = p;
    return p;
}

static uint32_t guest_str(qrx_mos_t *m, struct dobj *o, const uint8_t *s, uint32_t len)
{
    uint32_t p = part(m, o, len + 1);
    if (p) {
        memcpy(m->mem + p, s, len);
        m->mem[p + len] = 0;
    }
    return p;
}

/* ---------------------------------------------------------------- reading */
typedef struct {
    const uint8_t *b;
    size_t n, at;
    int bad;
} rd_t;

static uint32_t be32(rd_t *r)
{
    uint32_t v;
    if (r->at + 4 > r->n) { r->bad = 1; return 0; }
    v = (uint32_t)r->b[r->at] << 24 | (uint32_t)r->b[r->at + 1] << 16 | (uint32_t)r->b[r->at + 2] << 8 | r->b[r->at + 3];
    r->at += 4;
    return v;
}

static const uint8_t *take(rd_t *r, size_t len)
{
    const uint8_t *p = r->b + r->at;
    if (r->at + len > r->n) { r->bad = 1; return NULL; }
    r->at += len;
    return p;
}

/* a struct Image (20 bytes) and its planes; the guest copy has ImageData pointing at the planes */
static uint32_t read_image(qrx_mos_t *m, struct dobj *o, rd_t *r)
{
    const uint8_t *im = take(r, 20);
    uint32_t g, w, h, depth, size, data;
    if (!im)
        return 0;
    w = (uint32_t)im[4] << 8 | im[5];
    h = (uint32_t)im[6] << 8 | im[7];
    depth = (uint32_t)im[8] << 8 | im[9];
    size = ((w + 15) / 16) * 2 * h * depth;
    g = part(m, o, 20);
    if (!g)
        return 0;
    memcpy(m->mem + g, im, 20);
    WR32(g + 16, 0);                                   /* NextImage */
    if (im[10] | im[11] | im[12] | im[13]) {           /* ImageData present */
        const uint8_t *planes = take(r, size);
        if (!planes)
            return g;
        data = part(m, o, size);   /* chip memory on real hardware; any memory here */
        if (data)
            memcpy(m->mem + data, planes, size);
        WR32(g + 10, data);
    } else {
        WR32(g + 10, 0);
    }
    return g;
}

static uint32_t read_icon(qrx_mos_t *m, const uint8_t *b, size_t n)
{
    rd_t r = { b, n, 0, 0 };
    const uint8_t *hdr = take(&r, DO_SIZE);
    struct dobj *o;
    uint32_t d, has_drawer, has_render, has_select, has_tool, has_types, has_toolwin, len, i, cnt, arr;
    if (!hdr || hdr[0] != 0xE3 || hdr[1] != 0x10)
        return 0;
    d = qrx_mos_alloc(m, DO_SIZE, MEMF_CLEAR);
    if (!d)
        return 0;
    o = track(m, d);
    memcpy(m->mem + d, hdr, DO_SIZE);
    has_render = RD32(d + 4 + 18);
    has_select = RD32(d + 4 + 22);
    has_tool = RD32(d + 50);
    has_types = RD32(d + 54);
    has_drawer = RD32(d + 66);
    has_toolwin = RD32(d + 70);
    WR32(d + 4, 0);                                    /* NextGadget */
    WR32(d + 4 + 18, 0);
    WR32(d + 4 + 22, 0);
    WR32(d + 4 + 26, 0);                               /* GadgetText */
    WR32(d + 4 + 30, 0);
    WR32(d + 4 + 34, 0);                               /* SpecialInfo */
    WR32(d + 50, 0);
    WR32(d + 54, 0);
    WR32(d + 66, 0);
    WR32(d + 70, 0);
    if (has_drawer) {                                  /* struct OldDrawerData: 56 bytes */
        const uint8_t *dd = take(&r, 56);
        uint32_t g = dd ? part(m, o, 62) : 0;
        if (g) {
            memcpy(m->mem + g, dd, 56);
            WR32(g + 18, 0);                           /* nw_FirstGadget, CheckMark, Title, Screen, BitMap */
            WR32(g + 22, 0);
            WR32(g + 26, 0);
            WR32(g + 30, 0);
            WR32(g + 34, 0);
            WR32(d + 66, g);
        }
    }
    if (has_render)
        WR32(d + 4 + 18, read_image(m, o, &r));
    if (has_select && !r.bad)
        WR32(d + 4 + 22, read_image(m, o, &r));
    if (has_tool && !r.bad) {
        len = be32(&r);
        if (len && len < 4096) {
            const uint8_t *s = take(&r, len);
            if (s)
                WR32(d + 50, guest_str(m, o, s, len && !s[len - 1] ? len - 1 : len));
        }
    }
    if (has_types && !r.bad) {
        cnt = be32(&r) / 4;                            /* (entries + 1) * 4 */
        if (cnt > 0 && cnt < 1024) {
            arr = part(m, o, cnt * 4);
            for (i = 0; arr && i + 1 < cnt && !r.bad; i++) {
                const uint8_t *s;
                len = be32(&r);
                s = len < 4096 ? take(&r, len) : NULL;
                if (!s)
                    break;
                WR32(arr + 4 * i, guest_str(m, o, s, len && !s[len - 1] ? len - 1 : len));
            }
            if (arr)
                WR32(d + 54, arr);
        }
    }
    if (has_toolwin && !r.bad) {
        len = be32(&r);
        if (len && len < 4096) {
            const uint8_t *s = take(&r, len);
            if (s)
                WR32(d + 70, guest_str(m, o, s, len && !s[len - 1] ? len - 1 : len));
        }
    }
    return d;
}

/* A PNG icon (MorphOS, AmigaOS 4: no classic header at all): the size from IHDR, the rest from
 * the "icOn" chunk, a list of (tag, value) pairs where a string tag's value is the string itself,
 * NUL-terminated, in place of the longword. No planar images: GadgetRender stays 0. */
#define ATTR_(n) (0x80001000u + (n))
static uint32_t read_png_icon(qrx_mos_t *m, const uint8_t *b, size_t n)
{
    struct dobj *o;
    uint32_t d, types[64], ntypes = 0, type = 0, i;
    size_t pos = 8;
    if (n < 33 || memcmp(b, "\x89PNG\r\n\x1a\n", 8) != 0)
        return 0;
    d = qrx_mos_alloc(m, DO_SIZE, MEMF_CLEAR);
    if (!d)
        return 0;
    o = track(m, d);
    WR16(d, 0xE310);                                   /* WB_DISKMAGIC */
    WR16(d + 2, 1);
    WR32(d + 58, 0x80000000u);                         /* NO_ICON_POSITION */
    WR32(d + 62, 0x80000000u);
    WR32(d + 74, 4096);
    while (pos + 12 <= n) {
        uint32_t len = (uint32_t)b[pos] << 24 | (uint32_t)b[pos + 1] << 16 | (uint32_t)b[pos + 2] << 8 | b[pos + 3];
        const uint8_t *c = b + pos + 8;
        if (len > n - pos - 12)
            break;
        if (!memcmp(b + pos + 4, "IHDR", 4) && len >= 8) {
            WR16(d + 4 + 8, (c[2] << 8) | c[3]);       /* Width, Height (16 bits of the 32) */
            WR16(d + 4 + 10, (c[6] << 8) | c[7]);
        } else if (!memcmp(b + pos + 4, "icOn", 4)) {
            size_t q = 0;
            while (q + 8 <= len) {
                uint32_t tag = (uint32_t)c[q] << 24 | (uint32_t)c[q + 1] << 16 | (uint32_t)c[q + 2] << 8 | c[q + 3];
                q += 4;
                /* strings: TOOLWINDOW 8, DEFAULTTOOL 10, TOOLTYPE 11 (once per tool type) */
                if (tag == ATTR_(8) || tag == ATTR_(10) || tag == ATTR_(11)) {
                    size_t e = q;
                    uint32_t str;
                    while (e < len && c[e])
                        e++;
                    str = guest_str(m, o, c + q, (uint32_t)(e - q));
                    if (tag == ATTR_(8)) WR32(d + 70, str);
                    else if (tag == ATTR_(10)) WR32(d + 50, str);
                    else if (ntypes < 63) types[ntypes++] = str;
                    q = e + 1;
                    continue;
                }
                {
                    uint32_t v = (uint32_t)c[q] << 24 | (uint32_t)c[q + 1] << 16 | (uint32_t)c[q + 2] << 8 | c[q + 3];
                    q += 4;
                    if (tag == ATTR_(9)) WR32(d + 74, v);              /* STACKSIZE */
                    else if (tag == ATTR_(1)) WR32(d + 58, v);         /* ICONX */
                    else if (tag == ATTR_(2)) WR32(d + 62, v);         /* ICONY */
                    else if (tag == ATTR_(15)) type = v;               /* TYPE */
                }
            }
        }
        if (!memcmp(b + pos + 4, "IEND", 4))
            break;
        pos += 12u + len;
    }
    if (!type)
        type = RD32(d + 50) ? 4u : 3u;                 /* WBPROJECT with a default tool, else WBTOOL */
    WR8(d + 48, (uint8_t)type);
    if (ntypes) {
        uint32_t arr = part(m, o, (ntypes + 1) * 4);
        for (i = 0; arr && i < ntypes; i++)
            WR32(arr + 4 * i, types[i]);
        if (arr)
            WR32(d + 54, arr);
    }
    if (!RD16(d + 4 + 8)) {
        WR16(d + 4 + 8, 32);
        WR16(d + 4 + 10, 16);
    }
    return d;
}

static uint8_t *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    uint8_t *b = NULL;
    long sz;
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) == 0 && (sz = ftell(f)) > 0 && sz < (16L << 20) && fseek(f, 0, SEEK_SET) == 0) {
        b = (uint8_t *)malloc((size_t)sz);
        if (b && fread(b, 1, (size_t)sz, f) != (size_t)sz) {
            free(b);
            b = NULL;
        }
        *n = (size_t)sz;
    }
    fclose(f);
    return b;
}

static uint32_t get_icon(qrx_mos_t *m, uint32_t name)
{
    char amiga[QRX_MOS_PATH], host[QRX_MOS_PATH * 2];
    uint8_t *b;
    size_t n = 0;
    uint32_t d = 0;
    qrx_mos_str(m, name, amiga, sizeof(amiga) - 6);
    strcat(amiga, ".info");
    if (!qrx_mos_dos_host_path(m, amiga, host, sizeof(host)))
        return 0;
    b = slurp(host, &n);
    if (b) {
        d = read_icon(m, b, n);
        if (!d)
            d = read_png_icon(m, b, n);
        free(b);
    }
    if (m->trace)
        qrx_mos_log(m, "icon: \"%s\" -> %s", amiga, d ? "read" : "none");
    return d;
}

/* ---------------------------------------------------------------- functions */
static uint32_t default_icon(qrx_mos_t *m, uint32_t type)
{
    uint32_t d = qrx_mos_alloc(m, DO_SIZE, MEMF_CLEAR);
    if (d) {
        track(m, d);
        WR16(d, 0xE310);                               /* WB_DISKMAGIC */
        WR16(d + 2, 1);                                /* WB_DISKVERSION */
        WR16(d + 4 + 8, 32);
        WR16(d + 4 + 10, 16);
        WR8(d + 48, (uint8_t)type);
        WR32(d + 58, 0x80000000u);                     /* NO_ICON_POSITION */
        WR32(d + 62, 0x80000000u);
        WR32(d + 74, 4096);
    }
    return d;
}

static uint32_t i_getdiskobject(qrx_mos_t *m) { return get_icon(m, QRX_A(0)); }

static uint32_t i_getdiskobjectnew(qrx_mos_t *m)
{
    uint32_t d = get_icon(m, QRX_A(0));
    return d ? d : default_icon(m, 3);                 /* WBTOOL */
}

static uint32_t i_getdefdiskobject(qrx_mos_t *m) { return default_icon(m, QRX_D(0)); }

/* icon.library v44 tags (workbench/icon.h, ICONA_BASE = TAG_USER + 0x9000) */
#define ICONA(n) (0x80009000u + (n))

static uint32_t icon_tag(qrx_mos_t *m, uint32_t tags, uint32_t tag, uint32_t def)
{
    unsigned g = 0;
    while (tags && g++ < 256) {
        uint32_t t = RD32(tags), v = RD32(tags + 4);
        if (t == 0)
            break;
        if (t == 2) {                  /* TAG_MORE */
            tags = v;
            continue;
        }
        if (t == tag)
            return v;
        tags += t == 3 ? 8 + 8 * v : 8;   /* TAG_SKIP */
    }
    return def;
}

/* NewDiskObject(type d0): an empty icon of that type */
static uint32_t i_newdiskobject(qrx_mos_t *m) { return default_icon(m, QRX_D(0)); }

/* GetIconTagList(name a0, tags a1): the icon of name, else (or with ICONGETA_GetDefaultType)
 * the default icon of a type unless ICONGETA_FailIfUnavailable is set; ICONA_ErrorCode and
 * ICONGETA_IsDefaultIcon are answered */
static uint32_t i_geticontaglist(qrx_mos_t *m)
{
    uint32_t tags = QRX_A(1), d = 0, isdef = 0;
    uint32_t deftype = icon_tag(m, tags, ICONA(45), 0xFFFFFFFFu);
    uint32_t fail = icon_tag(m, tags, ICONA(47), 1);
    uint32_t err = icon_tag(m, tags, ICONA(1), 0), isd = icon_tag(m, tags, ICONA(49), 0);
    if (deftype != 0xFFFFFFFFu)
        d = default_icon(m, deftype), isdef = 1;
    else if (QRX_A(0)) {
        d = get_icon(m, QRX_A(0));
        if (!d && !fail)
            d = default_icon(m, 3), isdef = 1;     /* WBTOOL */
    }
    if (err && qrx_mos_valid(m, err, 4))
        WR32(err, d ? 0 : 205);                    /* ERROR_OBJECT_NOT_FOUND */
    if (isd && qrx_mos_valid(m, isd, 4))
        WR32(isd, isdef);
    return d;
}

/* PutIconTagList(name a0, icon a1, tags a2): PutDiskObject */
static uint32_t i_puticontaglist(qrx_mos_t *m);

static uint32_t i_true(qrx_mos_t *m)
{
    (void)m;
    return 1;
}

static uint32_t i_freediskobject(qrx_mos_t *m)
{
    uint32_t d = QRX_A(0), i, k;
    if (!d)
        return 0;
    for (i = 0; i < sizeof(objs) / sizeof(objs[0]); i++)
        if (objs[i].dobj == d && objs[i].m == m) {
            for (k = 0; k < objs[i].n; k++)
                qrx_mos_dealloc(m, objs[i].part[k]);
            objs[i].dobj = 0;
            break;
        }
    if (qrx_mos_alloc_size(m, d))
        qrx_mos_dealloc(m, d);
    return 0;
}

/* FindToolType(A0 array, A1 name): the value after "NAME=", or "" for a bare "NAME" */
static uint32_t i_findtooltype(qrx_mos_t *m)
{
    uint32_t arr = QRX_A(0), e, i;
    char name[128], val[512];
    size_t nl;
    if (!arr || !QRX_A(1))
        return 0;
    qrx_mos_str(m, QRX_A(1), name, sizeof(name));
    nl = strlen(name);
    for (i = 0; i < 1024 && (e = RD32(arr + 4 * i)) != 0; i++) {
        qrx_mos_str(m, e, val, sizeof(val));
        if (strncasecmp(val, name, nl) == 0 && (val[nl] == '=' || val[nl] == 0))
            return val[nl] == '=' ? e + (uint32_t)nl + 1 : e + (uint32_t)nl;
    }
    return 0;
}

/* MatchToolValue(A0 "a|b|c", A1 value) */
static uint32_t i_matchtoolvalue(qrx_mos_t *m)
{
    char s[512], v[128], *t, *save = NULL;
    if (!QRX_A(0) || !QRX_A(1))
        return 0;
    qrx_mos_str(m, QRX_A(0), s, sizeof(s));
    qrx_mos_str(m, QRX_A(1), v, sizeof(v));
    for (t = strtok_r(s, "|", &save); t; t = strtok_r(NULL, "|", &save))
        if (strcasecmp(t, v) == 0)
            return 1;
    return 0;
}

/* PutDiskObject(A0 name, A1 diskobj): the classic format, with the images it has */
static void put32(FILE *f, uint32_t v)
{
    fputc((int)(v >> 24), f); fputc((int)(v >> 16) & 255, f); fputc((int)(v >> 8) & 255, f); fputc((int)v & 255, f);
}

static void put_image(qrx_mos_t *m, FILE *f, uint32_t im)
{
    uint32_t w = RD16(im + 4), h = RD16(im + 6), depth = RD16(im + 8), data = RD32(im + 10);
    uint32_t size = ((w + 15) / 16) * 2 * h * depth;
    fwrite(m->mem + im, 1, 20, f);
    if (data && qrx_mos_valid(m, data, size))
        fwrite(m->mem + data, 1, size, f);
}

static void put_str(qrx_mos_t *m, FILE *f, uint32_t s)
{
    char b[4096];
    qrx_mos_str(m, s, b, sizeof(b));
    put32(f, (uint32_t)strlen(b) + 1);
    fwrite(b, 1, strlen(b) + 1, f);
}

static uint32_t i_putdiskobject(qrx_mos_t *m)
{
    char amiga[QRX_MOS_PATH], host[QRX_MOS_PATH * 2];
    uint32_t d = QRX_A(1), types, i, n = 0;
    uint8_t hdr[DO_SIZE];
    FILE *f;
    if (!d || !QRX_A(0))
        return 0;
    qrx_mos_str(m, QRX_A(0), amiga, sizeof(amiga) - 6);
    strcat(amiga, ".info");
    if (!qrx_mos_dos_host_path(m, amiga, host, sizeof(host)) || !(f = fopen(host, "wb")))
        return 0;
    memcpy(hdr, m->mem + d, DO_SIZE);
    if (RD32(d + 66))                                  /* the drawer window: not written here */
        memset(hdr + 66, 0, 4);
    fwrite(hdr, 1, DO_SIZE, f);
    if (RD32(d + 4 + 18))
        put_image(m, f, RD32(d + 4 + 18));
    if (RD32(d + 4 + 22))
        put_image(m, f, RD32(d + 4 + 22));
    if (RD32(d + 50))
        put_str(m, f, RD32(d + 50));
    if ((types = RD32(d + 54)) != 0) {
        while (n < 1024 && RD32(types + 4 * n))
            n++;
        put32(f, (n + 1) * 4);
        for (i = 0; i < n; i++)
            put_str(m, f, RD32(types + 4 * i));
    }
    if (RD32(d + 70))
        put_str(m, f, RD32(d + 70));
    fclose(f);
    return 1;
}

static uint32_t i_puticontaglist(qrx_mos_t *m) { return i_putdiskobject(m); }

/* DupDiskObjectA(A0 diskobj, A1 tags): a copy through the file format, in memory */
static uint32_t i_dupdiskobject(qrx_mos_t *m)
{
    uint32_t d = QRX_A(0), types, i, n = 0, nd;
    struct dobj *o;
    if (!d)
        return 0;
    nd = qrx_mos_alloc(m, DO_SIZE, MEMF_CLEAR);
    if (!nd)
        return 0;
    o = track(m, nd);
    memcpy(m->mem + nd, m->mem + d, DO_SIZE);
    if (RD32(d + 50)) {
        char b[4096];
        qrx_mos_str(m, RD32(d + 50), b, sizeof(b));
        WR32(nd + 50, guest_str(m, o, (const uint8_t *)b, (uint32_t)strlen(b)));
    }
    if ((types = RD32(d + 54)) != 0) {
        uint32_t arr;
        while (n < 1024 && RD32(types + 4 * n))
            n++;
        arr = part(m, o, (n + 1) * 4);
        for (i = 0; arr && i < n; i++) {
            char b[4096];
            qrx_mos_str(m, RD32(types + 4 * i), b, sizeof(b));
            WR32(arr + 4 * i, guest_str(m, o, (const uint8_t *)b, (uint32_t)strlen(b)));
        }
        WR32(nd + 54, arr);
    }
    return nd;
}

static uint32_t i_deletediskobject(qrx_mos_t *m)
{
    char amiga[QRX_MOS_PATH], host[QRX_MOS_PATH * 2];
    if (!QRX_A(0))
        return 0;
    qrx_mos_str(m, QRX_A(0), amiga, sizeof(amiga) - 6);
    strcat(amiga, ".info");
    return qrx_mos_dos_host_path(m, amiga, host, sizeof(host)) && remove(host) == 0;
}

static uint32_t i_zero(qrx_mos_t *m) { (void)m; return 0; }

static const qrx_mos_func_t icon_funcs[] = {
    { -54, "FreeFreeList", i_zero, 0 },
    { -78, "GetDiskObject", i_getdiskobject, 0 },
    { -84, "PutDiskObject", i_putdiskobject, 0 },
    { -90, "FreeDiskObject", i_freediskobject, 0 },
    { -96, "FindToolType", i_findtooltype, 0 },
    { -102, "MatchToolValue", i_matchtoolvalue, 0 },
    { -108, "BumpRevision", i_zero, 0 },
    { -120, "GetDefDiskObject", i_getdefdiskobject, 0 },
    { -126, "PutDefDiskObject", i_zero, 0 },
    { -132, "GetDiskObjectNew", i_getdiskobjectnew, 0 },
    { -138, "DeleteDiskObject", i_deletediskobject, 0 },
    { -150, "DupDiskObjectA", i_dupdiskobject, 0 },
    { -156, "IconControlA", i_zero, 0 },          /* no settings: 0 tags handled */
    { -162, "DrawIconStateA", i_zero, 0 },
    { -168, "GetIconRectangleA", i_zero, 0 },
    { -174, "NewDiskObject", i_newdiskobject, 0 },
    { -180, "GetIconTagList", i_geticontaglist, 0 },
    { -186, "PutIconTagList", i_puticontaglist, 0 },
    { -192, "LayoutIconA", i_true, 0 },
    { -198, "ChangeToSelectedIconColor", i_zero, 0 },
    { -204, "", 0, 0 },
};
const qrx_mos_libdef_t qrx_mos_icon_lib = {
    "icon.library", 51, 20, 256, icon_funcs, sizeof(icon_funcs) / sizeof(icon_funcs[0])
};
