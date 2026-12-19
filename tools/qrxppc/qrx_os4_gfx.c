/*
 * QRXOS4: Picasso96API, datatypes (pictures) and the graphics calls that work on their bitmaps.
 *
 * A Picasso96 bitmap of an AmigaOS 4 program is chunky pixel memory in guest memory, in the
 * RGB format the program asked for, behind a guest struct BitMap whose Planes[0] is that memory:
 * the program may lock it and write the pixels itself, as it would on a graphics card.
 * Drawing into a window (p96WritePixelArray, BltBitMapRastPort...) converts the rectangle to ARGB
 * and hands it to QRXMorphOS' cybergraphics WritePixelArray, which puts it into the real window.
 *
 * A picture datatype object is the decoded picture (ARGB) in guest memory; PDTM_READPIXELARRAY
 * copies from it, PDTA_BitMap / PDTA_DestBitMap make a Picasso96 bitmap of it. PNG and JPEG.
 */
#include "qrx_os4.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MEMF_CLEAR (1u << 16)
#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define RD16(a) qrx_mos_rd16(m, (a))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define WR8(a, v) qrx_mos_wr8(m, (a), (uint8_t)(v))
#define ARG(n) qrx_os4_arg(m, (n))
/* a UWORD argument: 68k programs may leave the upper word of the register undefined (Chess AI RTG's
 * p96WritePixelArray sizes) */
#define UW(n) ((uint32_t)(uint16_t)ARG(n))

uint8_t *qrx_os4_png_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h);
uint8_t *qrx_os4_jpeg_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h);
uint8_t *qrx_os4_ilbm_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h);
uint8_t *qrx_os4_gif_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h);

/* RGBFTYPE */
enum { RGBFB_NONE, RGBFB_CLUT, RGBFB_R8G8B8, RGBFB_B8G8R8, RGBFB_R5G6B5PC, RGBFB_R5G5B5PC,
       RGBFB_A8R8G8B8, RGBFB_A8B8G8R8, RGBFB_R8G8B8A8, RGBFB_B8G8R8A8, RGBFB_R5G6B5, RGBFB_R5G5B5,
       RGBFB_B5G6R5PC, RGBFB_B5G5R5PC };
enum { P96BMA_WIDTH, P96BMA_HEIGHT, P96BMA_DEPTH, P96BMA_MEMORY, P96BMA_BYTESPERROW,
       P96BMA_BYTESPERPIXEL, P96BMA_BITSPERPIXEL, P96BMA_RGBFORMAT, P96BMA_ISP96 };
#define TAG_USER 0x80000000u
#define DTA_Dummy (TAG_USER + 0x1000u)
#define DTA_NominalHoriz (DTA_Dummy + 125)
#define DTA_NominalVert (DTA_Dummy + 124)
#define PDTA_BitMapHeader (DTA_Dummy + 201)
#define PDTA_BitMap (DTA_Dummy + 202)
#define PDTA_ColorRegisters (DTA_Dummy + 203)
#define PDTA_NumColors (DTA_Dummy + 208)
#define PDTA_DestBitMap (DTA_Dummy + 215)
#define DTM_FRAMEBOX 0x601u
#define DTM_PROCLAYOUT 0x602u
#define PDTM_WRITEPIXELARRAY 0x660u
#define PDTM_READPIXELARRAY 0x661u
#define OM_DISPOSE 0x102u
#define OM_GET 0x104u
/* cybergraphics RECTFMT_ARGB */
#define RECTFMT_ARGB 2u

typedef struct {
    uint32_t bm;        /* guest struct BitMap, 0 free */
    uint32_t mem;       /* guest pixel memory */
    uint32_t w, h, bpr, fmt, depth;
    int adopted;        /* the program's own struct BitMap and pixels (adopt_bitmap) */
} softbm_t;

typedef struct {
    uint32_t obj;       /* guest token, 0 free */
    uint32_t argb, w, h;
    uint32_t bmh;       /* guest struct BitMapHeader */
    int alpha;          /* the picture has an alpha channel (PDTA_AlphaChannel) */
    uint32_t bm;        /* bitmap made of it, 0 none */
    int guibm;          /* bm is QRXOS3's graphics bitmap (qrx_mos_gui_bitmap_argb) */
    uint32_t sample, slen, rate, vhdr;   /* a sound (8SVX): 8-bit signed samples in guest memory */
    /* as a gadget (AddDTObject, QRXOS3): its window and GA_Left/Top/Width/Height (rel: GA_Rel...) */
    uint32_t win;
    int32_t gl, gt, gw, gh;
    uint8_t has[4], rel[4];
} dtpic_t;

#define MAX_BM 256
#define MAX_DT 128
static softbm_t bms[MAX_BM];
static dtpic_t dts[MAX_DT];

/* ------------------------------------------------------------ helpers */

#define mos_call qrx_os4_mos_call

static unsigned fmt_bpp(uint32_t f)
{
    switch (f) {
    case RGBFB_CLUT: return 1;
    case RGBFB_R8G8B8: case RGBFB_B8G8R8: return 3;
    case RGBFB_R5G6B5PC: case RGBFB_R5G5B5PC: case RGBFB_R5G6B5: case RGBFB_R5G5B5:
    case RGBFB_B5G6R5PC: case RGBFB_B5G5R5PC: return 2;
    default: return 4;
    }
}

static softbm_t *soft(uint32_t bm)
{
    unsigned i;
    if (!bm)
        return NULL;
    for (i = 0; i < MAX_BM; i++)
        if (bms[i].bm == bm)
            return &bms[i];
    return NULL;
}

void qrx_os4_gfx_forget(uint32_t bm)
{
    softbm_t *s = soft(bm);
    if (s)
        s->bm = 0;      /* (its memory went with graphics' FreeBitMap) */
}

/* A struct BitMap the program made itself around a chunky buffer of its own (Amelinium's page:
 * depth 32, BytesPerRow 4 x width, Planes[0] its pixels, Planes[1] 0): taken as a soft bitmap, so
 * that Text, RectFill... on a RastPort on it draw there. QRXMorphOS' graphics only wraps planar
 * bitmaps of up to 8 planes, and its own bitmaps show depth 8 at most with no planes. */
static softbm_t *adopt_bitmap(qrx_mos_t *m, uint32_t bm)
{
    softbm_t *s = soft(bm);
    uint32_t bpr, rows, depth, mem;
    unsigned i;
    if (s && !s->adopted)
        return s;
    if (!bm || !qrx_mos_valid(m, bm, 40))
        return NULL;
    /* (adopted ones looked at again: the program may change or reuse its struct) */
    bpr = qrx_mos_rd16(m, bm);
    rows = qrx_mos_rd16(m, bm + 2);
    depth = qrx_mos_rd8(m, bm + 5);
    mem = qrx_mos_rd32(m, bm + 8);
    if ((depth != 32 && depth != 24) || bpr < 4 || !rows || bpr % (depth / 8u) || qrx_mos_rd32(m, bm + 12) ||
        !mem || !qrx_mos_valid(m, mem, bpr * rows)) {
        if (s)
            s->bm = 0;
        return NULL;
    }
    for (i = 0; i < MAX_BM; i++)
        if (s ? &bms[i] == s : !bms[i].bm) {
            int fresh = s == NULL;
            s = &bms[i];
            s->adopted = 1;
            s->bm = bm;
            s->mem = mem;
            s->w = bpr / (depth / 8u);
            s->h = rows;
            s->bpr = bpr;
            s->fmt = depth == 32 ? RGBFB_A8R8G8B8 : RGBFB_R8G8B8;
            s->depth = depth;
            if (fresh && getenv("QRX_OS4_GFXDEBUG"))
                qrx_mos_log(m, "QRXOS4: the program's own %ux%u bitmap %08x (depth %u) drawn into here",
                            s->w, rows, bm, depth);
            return s;
        }
    return NULL;
}

static dtpic_t *dtpic(uint32_t obj)
{
    unsigned i;
    if (!obj)
        return NULL;
    for (i = 0; i < MAX_DT; i++)
        if (dts[i].obj == obj)
            return &dts[i];
    return NULL;
}

/* One pixel of format f at p (host pointer) as 0xAARRGGBB, and back. */
static uint32_t get_px(const uint8_t *p, uint32_t f)
{
    uint32_t v;
    switch (f) {
    case RGBFB_CLUT: return 0xFF000000u | p[0] * 0x010101u;
    case RGBFB_R8G8B8: return 0xFF000000u | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
    case RGBFB_B8G8R8: return 0xFF000000u | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
    case RGBFB_A8R8G8B8: return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    case RGBFB_A8B8G8R8: return (uint32_t)p[0] << 24 | (uint32_t)p[3] << 16 | (uint32_t)p[2] << 8 | p[1];
    case RGBFB_R8G8B8A8: return (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
    case RGBFB_B8G8R8A8: return (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
    case RGBFB_R5G6B5: case RGBFB_R5G6B5PC: case RGBFB_B5G6R5PC:
        v = f == RGBFB_R5G6B5 ? (uint32_t)(p[0] << 8 | p[1]) : (uint32_t)(p[1] << 8 | p[0]);
        if (f == RGBFB_B5G6R5PC)
            v = (v & 0x07E0u) | (v >> 11) | ((v & 31u) << 11);
        return 0xFF000000u | ((v >> 11) * 255u / 31u) << 16 | (((v >> 5) & 63u) * 255u / 63u) << 8 | (v & 31u) * 255u / 31u;
    default:   /* 15-bit formats */
        v = f == RGBFB_R5G5B5 ? (uint32_t)(p[0] << 8 | p[1]) : (uint32_t)(p[1] << 8 | p[0]);
        if (f == RGBFB_B5G5R5PC)
            v = (v & 0x03E0u) | ((v >> 10) & 31u) | ((v & 31u) << 10);
        return 0xFF000000u | (((v >> 10) & 31u) * 255u / 31u) << 16 | (((v >> 5) & 31u) * 255u / 31u) << 8 | (v & 31u) * 255u / 31u;
    }
}

static void put_px(uint8_t *p, uint32_t f, uint32_t c)
{
    uint8_t a = (uint8_t)(c >> 24), r = (uint8_t)(c >> 16), g = (uint8_t)(c >> 8), b = (uint8_t)c;
    uint32_t v;
    switch (f) {
    case RGBFB_CLUT: p[0] = (uint8_t)((r * 77 + g * 151 + b * 28) >> 8); return;
    case RGBFB_R8G8B8: p[0] = r; p[1] = g; p[2] = b; return;
    case RGBFB_B8G8R8: p[0] = b; p[1] = g; p[2] = r; return;
    case RGBFB_A8R8G8B8: p[0] = a; p[1] = r; p[2] = g; p[3] = b; return;
    case RGBFB_A8B8G8R8: p[0] = a; p[1] = b; p[2] = g; p[3] = r; return;
    case RGBFB_R8G8B8A8: p[0] = r; p[1] = g; p[2] = b; p[3] = a; return;
    case RGBFB_B8G8R8A8: p[0] = b; p[1] = g; p[2] = r; p[3] = a; return;
    case RGBFB_R5G6B5: case RGBFB_R5G6B5PC: case RGBFB_B5G6R5PC:
        v = f == RGBFB_B5G6R5PC ? (uint32_t)(b >> 3) << 11 | (uint32_t)(g >> 2) << 5 | (r >> 3)
                                : (uint32_t)(r >> 3) << 11 | (uint32_t)(g >> 2) << 5 | (b >> 3);
        break;
    default:
        v = f == RGBFB_B5G5R5PC ? (uint32_t)(b >> 3) << 10 | (uint32_t)(g >> 3) << 5 | (r >> 3)
                                : (uint32_t)(r >> 3) << 10 | (uint32_t)(g >> 3) << 5 | (b >> 3);
        break;
    }
    if (f == RGBFB_R5G6B5 || f == RGBFB_R5G5B5) {
        p[0] = (uint8_t)(v >> 8);
        p[1] = (uint8_t)v;
    } else {
        p[0] = (uint8_t)v;
        p[1] = (uint8_t)(v >> 8);
    }
}

/* ------------------------------------------------------------ bitmaps */

static uint32_t new_bitmap(qrx_mos_t *m, uint32_t w, uint32_t h, uint32_t depth, uint32_t fmt, int clear)
{
    unsigned i, bpp;
    softbm_t *s = NULL;
    uint32_t bm, mem, bpr;
    if (!w || !h || w > 8192 || h > 8192)
        return 0;
    if (fmt == RGBFB_NONE || fmt > RGBFB_B5G5R5PC)
        fmt = RGBFB_A8R8G8B8;
    for (i = 0; i < MAX_BM && !s; i++)
        if (!bms[i].bm)
            s = &bms[i];
    if (!s)
        return 0;
    bpp = fmt_bpp(fmt);
    bpr = (w * bpp + 15u) & ~15u;
    bm = qrx_mos_alloc(m, 40, MEMF_CLEAR);
    mem = qrx_mos_alloc(m, bpr * h, clear ? MEMF_CLEAR : 0);
    if (!bm || !mem) {
        if (bm)
            qrx_mos_dealloc(m, bm);
        if (mem)
            qrx_mos_dealloc(m, mem);
        return 0;
    }
    /* struct BitMap: BytesPerRow, Rows, Flags, Depth, pad, Planes[8] */
    WR16(bm, bpr > 0xFFFF ? 0xFFFF : bpr);
    WR16(bm + 2, h);
    WR8(bm + 4, 0x40);                  /* BMF_STANDARD clear, "interleaved" no: chunky marker */
    WR8(bm + 5, depth ? depth : bpp * 8u);
    WR32(bm + 8, mem);
    s->bm = bm;
    s->adopted = 0;
    s->mem = mem;
    s->w = w;
    s->h = h;
    s->bpr = bpr;
    s->fmt = fmt;
    s->depth = depth ? depth : bpp * 8u;
    return bm;
}

static void free_bitmap(qrx_mos_t *m, uint32_t bm)
{
    softbm_t *s = soft(bm);
    if (!s)
        return;
    qrx_mos_dealloc(m, s->mem);
    qrx_mos_dealloc(m, s->bm);
    memset(s, 0, sizeof(*s));
}

/* A rectangle as ARGB from guest pixel memory (pix, bytes per row mod, format f) into the
 * RastPort rp: a Picasso96 bitmap's or a window's. */
static void argb_to_rp(qrx_mos_t *m, uint32_t argb, uint32_t mod, uint32_t sx, uint32_t sy, uint32_t rp,
                       int32_t dx, int32_t dy, uint32_t w, uint32_t h)
{
    softbm_t *d = rp ? soft(RD32(rp + 4)) : NULL;
    if (!w || !h)
        return;
    if (d) {
        uint32_t x, y;
        for (y = 0; y < h; y++) {
            int32_t ty = dy + (int32_t)y;
            if (ty < 0 || (uint32_t)ty >= d->h)
                continue;
            for (x = 0; x < w; x++) {
                int32_t tx = dx + (int32_t)x;
                uint32_t c;
                if (tx < 0 || (uint32_t)tx >= d->w)
                    continue;
                c = RD32(argb + (sy + y) * mod + (sx + x) * 4u);
                put_px(m->mem + d->mem + (uint32_t)ty * d->bpr + (uint32_t)tx * fmt_bpp(d->fmt), d->fmt, c);
            }
        }
        return;
    }
    {
        uint32_t dr[8] = { sx, sy, mod, (uint32_t)dx, (uint32_t)dy, w, h, RECTFMT_ARGB };
        uint32_t ar[6] = { argb, rp, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
        mos_call(m, "cybergraphics.library", -126, dr, ar);     /* WritePixelArray */
    }
}

/* From RastPort rp into an ARGB rectangle (guest memory, mod bytes per row). */
static void rp_to_argb(qrx_mos_t *m, uint32_t rp, int32_t sx, int32_t sy, uint32_t argb, uint32_t mod,
                       uint32_t w, uint32_t h)
{
    softbm_t *s = rp ? soft(RD32(rp + 4)) : NULL;
    if (s) {
        uint32_t x, y;
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++) {
                int32_t tx = sx + (int32_t)x, ty = sy + (int32_t)y;
                uint32_t c = 0;
                if (tx >= 0 && ty >= 0 && (uint32_t)tx < s->w && (uint32_t)ty < s->h)
                    c = get_px(m->mem + s->mem + (uint32_t)ty * s->bpr + (uint32_t)tx * fmt_bpp(s->fmt), s->fmt);
                WR32(argb + y * mod + x * 4u, c);
            }
        return;
    }
    {
        uint32_t dr[8] = { 0, 0, mod, (uint32_t)sx, (uint32_t)sy, w, h, RECTFMT_ARGB };
        uint32_t ar[6] = { argb, rp, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
        mos_call(m, "cybergraphics.library", -120, dr, ar);     /* ReadPixelArray */
    }
}

/* 8-bit pens (guest memory pix, bytes per row bpr) into a RastPort that is not a Picasso96
 * bitmap's: graphics' WriteChunkyPixels, which keeps them as pens */
static void clut_to_rp(qrx_mos_t *m, uint32_t pix, uint32_t bpr, uint32_t rp, int32_t dx, int32_t dy,
                       uint32_t w, uint32_t h)
{
    uint32_t d[8] = { (uint32_t)dx, (uint32_t)dy, (uint32_t)(dx + (int32_t)w - 1), (uint32_t)(dy + (int32_t)h - 1),
                      bpr, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
    uint32_t a[6] = { rp, 0xFFFFFFFFu, pix, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
    if (rp && w && h)
        mos_call(m, "graphics.library", -1056, d, a);
}

/* and back: the pens of a RastPort that is not a Picasso96 bitmap's (ReadPixelArray8) */
static void rp_to_clut(qrx_mos_t *m, uint32_t rp, int32_t sx, int32_t sy, uint32_t pix, uint32_t bpr,
                       uint32_t w, uint32_t h)
{
    uint32_t mod = (w + 15u) & ~15u, t = qrx_mos_alloc(m, mod * h, MEMF_CLEAR), y;
    uint32_t d[8] = { (uint32_t)sx, (uint32_t)sy, (uint32_t)(sx + (int32_t)w - 1), (uint32_t)(sy + (int32_t)h - 1),
                      0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
    uint32_t a[6] = { rp, 0, t, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
    if (!t)
        return;
    if (rp && w && h)
        mos_call(m, "graphics.library", -780, d, a);
    for (y = 0; y < h; y++)
        memcpy(m->mem + pix + y * bpr, m->mem + t + y * mod, w);
    qrx_mos_dealloc(m, t);
}

/* Pixels of format f (guest memory pix, bytes per row bpr) to an ARGB copy. */
static uint32_t to_argb(qrx_mos_t *m, uint32_t pix, uint32_t bpr, uint32_t f, uint32_t sx, uint32_t sy,
                        uint32_t w, uint32_t h)
{
    uint32_t t = qrx_mos_alloc(m, w * h * 4u, 0), x, y;
    unsigned bpp = fmt_bpp(f);
    if (!t)
        return 0;
    if (f == RGBFB_A8R8G8B8) {
        for (y = 0; y < h; y++)
            memcpy(m->mem + t + y * w * 4u, m->mem + pix + (sy + y) * bpr + sx * 4u, w * 4u);
        return t;
    }
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++)
            WR32(t + (y * w + x) * 4u, get_px(m->mem + pix + (sy + y) * bpr + (sx + x) * bpp, f));
    return t;
}

static void blit_bm_rp(qrx_mos_t *m, softbm_t *s, int32_t sx, int32_t sy, uint32_t rp, int32_t dx, int32_t dy,
                       int32_t w, int32_t h)
{
    uint32_t t;
    if (sx < 0) { dx -= sx; w += sx; sx = 0; }
    if (sy < 0) { dy -= sy; h += sy; sy = 0; }
    if (sx + w > (int32_t)s->w) w = (int32_t)s->w - sx;
    if (sy + h > (int32_t)s->h) h = (int32_t)s->h - sy;
    if (w <= 0 || h <= 0)
        return;
    if (s->fmt == RGBFB_CLUT && !(rp && soft(RD32(rp + 4)))) {
        clut_to_rp(m, s->mem + (uint32_t)sy * s->bpr + (uint32_t)sx, s->bpr, rp, dx, dy, (uint32_t)w, (uint32_t)h);
        return;
    }
    t = to_argb(m, s->mem, s->bpr, s->fmt, (uint32_t)sx, (uint32_t)sy, (uint32_t)w, (uint32_t)h);
    if (!t)
        return;
    argb_to_rp(m, t, (uint32_t)w * 4u, 0, 0, rp, dx, dy, (uint32_t)w, (uint32_t)h);
    qrx_mos_dealloc(m, t);
}

/* ------------------------------------------------------------ Picasso96API */

static int p96(qrx_mos_t *m, const char *name, uint32_t *r)
{
#define IS(x) (name[0] == (x)[0] && name[1] == (x)[1] && !strcmp(name, x))   /* (two characters first: cheap) */
    if (IS("p96AllocBitMap")) {
        /* (SizeX, SizeY, Depth, Flags, Friend, RGBFormat); BMF_CLEAR = 1 */
        uint32_t fmt = ARG(6), fr = ARG(5);
        softbm_t *f = soft(fr);
        if ((fmt == RGBFB_NONE || fmt == RGBFB_CLUT) && ARG(3) > 8)
            fmt = f ? f->fmt : RGBFB_A8R8G8B8;
        *r = new_bitmap(m, ARG(1), ARG(2), ARG(3), fmt, ARG(4) & 1u);
        return 1;
    }
    if (IS("p96FreeBitMap")) {
        free_bitmap(m, ARG(1));
        *r = 0;
        return 1;
    }
    if (IS("p96GetBitMapAttr")) {
        softbm_t *s = soft(ARG(1));
        uint32_t a = ARG(2);
        *r = 0;
        if (s) {
            *r = a == P96BMA_WIDTH ? s->w : a == P96BMA_HEIGHT ? s->h : a == P96BMA_DEPTH ? s->depth :
                 a == P96BMA_MEMORY ? s->mem : a == P96BMA_BYTESPERROW ? s->bpr :
                 a == P96BMA_BYTESPERPIXEL ? fmt_bpp(s->fmt) : a == P96BMA_BITSPERPIXEL ? fmt_bpp(s->fmt) * 8u :
                 a == P96BMA_RGBFORMAT ? s->fmt : a == P96BMA_ISP96 ? 1u : 0u;
        } else if (ARG(1)) {
            /* a bitmap of the window bridge (the Workbench screen's): an RTG bitmap in ARGB,
             * drawn through WritePixelArray; its memory is not the program's to lock */
            uint32_t d[8] = { 0xFFFFFFFFu, a == P96BMA_HEIGHT ? 0u : 8u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                              0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
            uint32_t ad[6] = { ARG(1), 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
            *r = a == P96BMA_ISP96 ? 1u : a == P96BMA_RGBFORMAT ? RGBFB_A8R8G8B8 : a == P96BMA_DEPTH ? 32u :
                 a == P96BMA_BYTESPERPIXEL ? 4u : a == P96BMA_BITSPERPIXEL ? 32u :
                 a == P96BMA_WIDTH || a == P96BMA_HEIGHT ? mos_call(m, "graphics.library", -960, d, ad) :
                 a == P96BMA_BYTESPERROW ? 4u * mos_call(m, "graphics.library", -960, d, ad) : 0u;
        }
        return 1;
    }
    if (IS("p96LockBitMap")) {
        /* (BitMap, Buffer: struct RenderInfo, Size) -> lock */
        softbm_t *s = soft(ARG(1));
        uint32_t ri = ARG(2);
        *r = 0;
        if (s && ri && ARG(3) >= 12) {
            WR32(ri, s->mem);
            WR16(ri + 4, s->bpr);
            WR16(ri + 6, 0);
            WR32(ri + 8, s->fmt);
            *r = 1;
        }
        return 1;
    }
    if (IS("p96UnlockBitMap")) {
        if (getenv("QRX_OS4_GFXDEBUG") && soft(ARG(1))) {
            softbm_t *b = soft(ARG(1));
            uint32_t nz = 0, i;
            for (i = 0; i < b->bpr * b->h; i++)
                nz += m->mem[b->mem + i] != 0;
            fprintf(stderr, "[gfx] p96UnlockBitMap %08x: %u of %u bytes not 0\n", ARG(1), nz, b->bpr * b->h);
        }
        *r = 0;
        return 1;
    }
    if (IS("p96WritePixelArray")) {
        /* (RenderInfo, SrcX, SrcY, RastPort, DestX, DestY, SizeX, SizeY) */
        uint32_t ri = ARG(1), w = UW(7), h = UW(8), t;
        *r = 0;
        if (!ri || !w || !h || w > 8192 || h > 8192)
            return 1;
        if (qrx_mos_tracefn("p96WritePixelArray"))
            qrx_mos_log(m, "p96WritePixelArray: format %u, BitMap %08x%s", RD32(ri + 8), ARG(4) ? RD32(ARG(4) + 4) : 0,
                        ARG(4) && soft(RD32(ARG(4) + 4)) ? " (soft)" : "");
        if (RD32(ri + 8) == RGBFB_CLUT && !(ARG(4) && soft(RD32(ARG(4) + 4)))) {
            /* pens into a screen's RastPort: the indices themselves, not grey (FireFront's
             * tiles on its 8-bit screen) */
            clut_to_rp(m, RD32(ri) + UW(3) * RD16(ri + 4) + UW(2), RD16(ri + 4), ARG(4),
                       (int32_t)(int16_t)ARG(5), (int32_t)(int16_t)ARG(6), w, h);
            return 1;
        }
        t = to_argb(m, RD32(ri), RD16(ri + 4), RD32(ri + 8), UW(2), UW(3), w, h);
        if (t) {
            argb_to_rp(m, t, w * 4u, 0, 0, ARG(4), (int32_t)(int16_t)ARG(5), (int32_t)(int16_t)ARG(6), w, h);
            qrx_mos_dealloc(m, t);
        }
        return 1;
    }
    if (IS("p96ReadPixelArray")) {
        /* (RenderInfo, DestX, DestY, RastPort, SrcX, SrcY, SizeX, SizeY) */
        uint32_t ri = ARG(1), w = UW(7), h = UW(8), t, x, y, pix, bpr, f;
        *r = 0;
        if (!ri || !w || !h || w > 8192 || h > 8192)
            return 1;
        pix = RD32(ri);
        bpr = RD16(ri + 4);
        f = RD32(ri + 8);
        if (f == RGBFB_CLUT && !(ARG(4) && soft(RD32(ARG(4) + 4)))) {
            rp_to_clut(m, ARG(4), (int32_t)(int16_t)ARG(5), (int32_t)(int16_t)ARG(6), pix + UW(3) * bpr + UW(2), bpr, w, h);
            return 1;
        }
        t = qrx_mos_alloc(m, w * h * 4u, MEMF_CLEAR);
        if (!t)
            return 1;
        rp_to_argb(m, ARG(4), (int32_t)(int16_t)ARG(5), (int32_t)(int16_t)ARG(6), t, w * 4u, w, h);
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++)
                put_px(m->mem + pix + (UW(3) + y) * bpr + (UW(2) + x) * fmt_bpp(f), f, RD32(t + (y * w + x) * 4u));
        qrx_mos_dealloc(m, t);
        return 1;
    }
    if (IS("p96RectFill")) {
        /* (RastPort, MinX, MinY, MaxX, MaxY, ARGB) */
        int32_t x0 = (int16_t)ARG(2), y0 = (int16_t)ARG(3), x1 = (int16_t)ARG(4), y1 = (int16_t)ARG(5);   /* (WORDs) */
        uint32_t rp = ARG(1), c = ARG(6);
        softbm_t *s = rp ? soft(RD32(rp + 4)) : NULL;
        *r = 0;
        if (x1 < x0 || y1 < y0)
            return 1;
        if (s) {
            int32_t x, y;
            for (y = y0 < 0 ? 0 : y0; y <= y1 && (uint32_t)y < s->h; y++)
                for (x = x0 < 0 ? 0 : x0; x <= x1 && (uint32_t)x < s->w; x++)
                    put_px(m->mem + s->mem + (uint32_t)y * s->bpr + (uint32_t)x * fmt_bpp(s->fmt), s->fmt, c);
        } else {
            uint32_t dr[8] = { (uint32_t)x0, (uint32_t)y0, (uint32_t)(x1 - x0 + 1), (uint32_t)(y1 - y0 + 1), c,
                               0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
            uint32_t ar[6] = { 0xFFFFFFFFu, rp, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
            mos_call(m, "cybergraphics.library", -150, dr, ar);  /* FillPixelArray */
        }
        return 1;
    }
    if (IS("p96WritePixel")) {
        uint32_t t = qrx_mos_alloc(m, 4, 0);
        if (t) {
            WR32(t, ARG(4));
            argb_to_rp(m, t, 4, 0, 0, ARG(1), (int16_t)ARG(2), (int16_t)ARG(3), 1, 1);
            qrx_mos_dealloc(m, t);
        }
        *r = 0;
        return 1;
    }
    if (IS("p96ReadPixel")) {
        uint32_t t = qrx_mos_alloc(m, 4, MEMF_CLEAR);
        *r = 0;
        if (t) {
            rp_to_argb(m, ARG(1), (int32_t)UW(2), (int32_t)UW(3), t, 4, 1, 1);
            *r = RD32(t);
            qrx_mos_dealloc(m, t);
        }
        return 1;
    }
    if (IS("p96EncodeColor")) {
        /* (RGBFormat, Color ARGB) */
        uint8_t b[4] = { 0, 0, 0, 0 };
        put_px(b, ARG(1), ARG(2));
        *r = fmt_bpp(ARG(1)) == 4 ? (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3] :
             fmt_bpp(ARG(1)) == 3 ? (uint32_t)b[0] << 16 | (uint32_t)b[1] << 8 | b[2] :
             fmt_bpp(ARG(1)) == 2 ? (uint32_t)b[0] << 8 | b[1] : b[0];
        return 1;
    }
    if (IS("p96GetModeIDAttr")) {
        /* (DisplayID, attr): every mode is the Workbench's RTG mode, 32-bit ARGB */
        static const uint32_t v[] = { 1024, 768, 32, 4, 32, RGBFB_A8R8G8B8, 1, 0, 4096 };
        uint32_t a = ARG(2);
        *r = a < sizeof(v) / sizeof(v[0]) ? v[a] : a == 9 ? qrx_mos_perm_str(m, "QRX OS One") : 0u;
        return 1;
    }
    if (IS("p96BestModeIDTagList") || IS("p96RequestModeIDTagList") ||
        IS("p96AllocModeListTagList") || IS("p96OpenScreenTagList") || IS("p96PIP_OpenTagList") ||
        IS("p96GetRTGDataTagList") || IS("p96GetBoardDataTagList")) {
        *r = 0;              /* no screen modes of its own: windows on the Workbench */
        return 1;
    }
    if (IS("p96FreeModeList") || IS("p96CloseScreen") || IS("p96PIP_Close")) {
        *r = 0;
        return 1;
    }
    return 0;
#undef IS
}

/* ------------------------------------------------------------ datatypes */

/* The whole file name (guest string) through QRXMorphOS' dos.library, in a host buffer. */
static uint8_t *read_fh(qrx_mos_t *m, uint32_t fh, size_t *len, int close);

static uint8_t *read_file(qrx_mos_t *m, uint32_t name, size_t *len)
{
    uint32_t d[8] = { 0xFFFFFFFFu, name, 1005u /* MODE_OLDFILE */, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                      0xFFFFFFFFu, 0xFFFFFFFFu };
    uint32_t fh = mos_call(m, "dos.library", -30, d, NULL);
    if (!fh)
        return NULL;
    return read_fh(m, fh, len, 1);
}

/* The rest of an open file (a BPTR FileHandle), closed afterwards if close. */
static uint8_t *read_fh(qrx_mos_t *m, uint32_t fh, size_t *len, int close)
{
    uint32_t buf, got;
    uint8_t *out = NULL;
    size_t n = 0;
    buf = qrx_mos_alloc(m, 65536, 0);
    while (buf) {
        uint32_t rd[8] = { 0xFFFFFFFFu, fh, buf, 65536, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
        uint8_t *no;
        got = mos_call(m, "dos.library", -42, rd, NULL);
        if (got == 0 || got == 0xFFFFFFFFu || n > (64u << 20))
            break;
        no = (uint8_t *)realloc(out, n + got);
        if (!no)
            break;
        out = no;
        memcpy(out + n, m->mem + buf, got);
        n += got;
    }
    if (buf)
        qrx_mos_dealloc(m, buf);
    if (close) {
        uint32_t cd[8] = { 0xFFFFFFFFu, fh, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
        mos_call(m, "dos.library", -36, cd, NULL);
    }
    *len = n;
    return out;
}

#define DTA_SourceAddress (DTA_Dummy + 39)
#define DTA_SourceSize (DTA_Dummy + 40)
#define DTA_SourceType (DTA_Dummy + 101)
#define DTA_Handle (DTA_Dummy + 102)
#define DTST_FILE 2u
#define DTST_MEMORY 5u

/* NewDTObjectA(name, tags): a file by name, an open file (DTA_Handle) or memory
 * (DTST_MEMORY with DTA_SourceAddress and DTA_SourceSize). */
/* A datatype object is a BOOPSI object: its class before it (OCLASS(o) = ((Class **)o)[-1]), so
 * that DoMethod() of a 68k program reaches dt_method through the class' dispatcher (QRXOS3 sets
 * qrx_os4_dt_class; AmiMatters' emoji went to a garbage h_Entry before) */
uint32_t qrx_os4_dt_class;

static uint32_t dt_obj_alloc(qrx_mos_t *m)
{
    uint32_t blk = qrx_mos_alloc(m, 68, MEMF_CLEAR);
    if (!blk)
        return 0;
    WR32(blk, qrx_os4_dt_class);
    return blk + 4u;
}

uint32_t (*qrx_os4_dt68_hook)(qrx_mos_t *m, qrx_os4_t *o, uint32_t name, uint32_t tags);
uint32_t (*qrx_os4_dt68_obtain_hook)(qrx_mos_t *m, qrx_os4_t *o, uint32_t type, uint32_t handle, uint32_t attrs);

static uint32_t new_dtobject(qrx_mos_t *m, qrx_os4_t *o, uint32_t name, uint32_t tags)
{
    size_t n = 0;
    uint8_t *data = NULL, *pix;
    uint32_t w, h, i, st = qrx_os4_tag_value(m, tags, DTA_SourceType, DTST_FILE);
    int alpha = 0;
    dtpic_t *p = NULL;
    char nm[256] = "";
    if (name)
        qrx_mos_str(m, name, nm, sizeof(nm));
    if (st == DTST_MEMORY) {
        uint32_t a = qrx_os4_tag_value(m, tags, DTA_SourceAddress, 0), sz = qrx_os4_tag_value(m, tags, DTA_SourceSize, 0);
        if (a && sz && qrx_mos_valid(m, a, sz) && (data = (uint8_t *)malloc(sz)) != NULL) {
            memcpy(data, m->mem + a, sz);
            n = sz;
        }
        snprintf(nm, sizeof(nm), "(memory %08x)", a);
    } else if (!name && qrx_os4_tag_value(m, tags, DTA_Handle, 0)) {
        data = read_fh(m, qrx_os4_tag_value(m, tags, DTA_Handle, 0), &n, 0);
        snprintf(nm, sizeof(nm), "(file handle)");
    } else if (name) {
        data = read_file(m, name, &n);
    }
    if (!data) {
        if (m->trace)
            qrx_mos_log(m, "NewDTObject(\"%s\"): no such file", nm);
        return 0;
    }
    if (n > 12 && !memcmp(data, "FORM", 4) && !memcmp(data + 8, "8SVX", 4)) {
        /* sound.datatype's 8SVX: VHDR (samples per second at 12, volume at 16) and BODY */
        size_t pos = 12;
        uint32_t rate = 8363, body = 0, blen = 0, vh = 0;
        while (pos + 8 <= n) {
            uint32_t cl = (uint32_t)data[pos + 4] << 24 | (uint32_t)data[pos + 5] << 16 | (uint32_t)data[pos + 6] << 8 | data[pos + 7];
            if (!memcmp(data + pos, "VHDR", 4) && cl >= 20 && pos + 8 + 20 <= n) {
                rate = (uint32_t)data[pos + 20] << 8 | data[pos + 21];
                vh = (uint32_t)pos + 8u;
            } else if (!memcmp(data + pos, "BODY", 4)) {
                body = (uint32_t)pos + 8u;
                blen = cl;
                if (body + blen > n)
                    blen = (uint32_t)(n - body);
            }
            pos += 8 + cl + (cl & 1u);
        }
        for (i = 0; i < MAX_DT && !p; i++)
            if (!dts[i].obj)
                p = &dts[i];
        if (!p || !body) {
            free(data);
            return 0;
        }
        memset(p, 0, sizeof(*p));
        p->obj = dt_obj_alloc(m);
        p->sample = qrx_mos_alloc(m, blen + 4u, MEMF_CLEAR);
        p->vhdr = qrx_mos_alloc(m, 20, MEMF_CLEAR);
        if (!p->obj || !p->sample || !p->vhdr) {
            free(data);
            memset(p, 0, sizeof(*p));
            return 0;
        }
        qrx_mos_put(m, p->sample, data + body, blen);
        if (vh)
            qrx_mos_put(m, p->vhdr, data + vh, 20);
        p->slen = blen;
        p->rate = rate ? rate : 8363;
        free(data);
        if (m->trace)
            qrx_mos_log(m, "NewDTObject(\"%s\") -> %08x (8SVX, %u bytes at %u Hz)", nm, p->obj, blen, p->rate);
        return p->obj;
    }
    pix = qrx_os4_png_decode(data, n, &w, &h);
    if (pix) {
        /* a PNG with an alpha channel (colour type 4 or 6) or a tRNS chunk: png.datatype says
         * mskHasAlpha in its BitMapHeader (Hollywood's LoadBrush with LoadAlpha asks so) */
        alpha = n > 25 && (data[25] == 4 || data[25] == 6);
        for (i = 8; !alpha && i + 8 <= n; i += 12u + ((uint32_t)data[i] << 24 | data[i + 1] << 16 | data[i + 2] << 8 | data[i + 3])) {
            if (!memcmp(data + i + 4, "tRNS", 4))
                alpha = 1;
            if (!memcmp(data + i + 4, "IDAT", 4))
                break;
        }
    }
    if (!pix)
        pix = qrx_os4_jpeg_decode(data, n, &w, &h);
    if (!pix)
        pix = qrx_os4_ilbm_decode(data, n, &w, &h);
    if (!pix && !qrx_mos_env_on("QRX_NOGIFDT"))
        pix = qrx_os4_gif_decode(data, n, &w, &h);   /* (QRX_NOGIFDT=1: GIF to a 68k datatype instead) */
    free(data);
    if (!pix) {
        uint32_t r68 = qrx_os4_dt68_hook ? qrx_os4_dt68_hook(m, o, name, tags) : 0;
        if (r68) {
            if (m->trace)
                qrx_mos_log(m, "NewDTObject(\"%s\") -> %08x (68k datatype)", nm, r68);
            return r68;
        }
        qrx_mos_log(m, "NewDTObject(\"%s\"): not a picture QRXOS4 can read (PNG, JPEG, IFF ILBM and GIF)", nm);
        return 0;
    }
    i = qrx_os4_dt_from_argb(m, pix, w, h, alpha);
    free(pix);
    if (i && m->trace)
        qrx_mos_log(m, "NewDTObject(\"%s\") -> %08x (%ux%u)", nm, i, w, h);
    return i;
}

/* a picture object of the decoded picture (ARGB bytes, host memory) */
uint32_t qrx_os4_dt_from_argb(qrx_mos_t *m, const uint8_t *pix, uint32_t w, uint32_t h, int alpha)
{
    dtpic_t *p = NULL;
    uint32_t i;
    for (i = 0; i < MAX_DT && !p; i++)
        if (!dts[i].obj)
            p = &dts[i];
    if (!p || !w || !h)
        return 0;
    memset(p, 0, sizeof(*p));
    p->obj = dt_obj_alloc(m);
    p->argb = qrx_mos_alloc(m, w * h * 4u, 0);
    p->bmh = qrx_mos_alloc(m, 20, MEMF_CLEAR);
    if (!p->obj || !p->argb || !p->bmh) {
        memset(p, 0, sizeof(*p));
        return 0;
    }
    qrx_mos_put(m, p->argb, pix, w * h * 4u);
    p->w = w;
    p->h = h;
    p->alpha = alpha;
    WR16(p->bmh, w);
    WR16(p->bmh + 2, h);
    WR8(p->bmh + 8, alpha ? 32 : 24);       /* bmh_Depth */
    WR8(p->bmh + 9, alpha ? 4 : 0);         /* bmh_Masking: mskHasAlpha */
    WR8(p->bmh + 14, 1);       /* x/y aspect */
    WR8(p->bmh + 15, 1);
    WR16(p->bmh + 16, w);
    WR16(p->bmh + 18, h);
    return p->obj;
}

static uint32_t dt_get(qrx_mos_t *m, dtpic_t *p, uint32_t tag, uint32_t store)
{
    uint32_t v;
    if (tag == PDTA_BitMapHeader)
        v = p->bmh;
    else if (tag == PDTA_BitMap || tag == PDTA_DestBitMap) {
        /* QRXOS3: a bitmap of its graphics.library (AROS), which its blits and ReadPixel know */
        if (!p->bm && m->cpu68_run)
            p->guibm = (p->bm = qrx_mos_gui_bitmap_argb(m, p->argb, p->w, p->h)) != 0;
        if (!p->bm && (p->bm = new_bitmap(m, p->w, p->h, 24, RGBFB_A8R8G8B8, 0)) != 0) {
            softbm_t *s = soft(p->bm);
            uint32_t y;
            for (y = 0; y < p->h; y++)
                memcpy(m->mem + s->mem + y * s->bpr, m->mem + p->argb + y * p->w * 4u, p->w * 4u);
        }
        v = p->bm;
    } else if (tag == DTA_NominalHoriz || tag == DTA_Dummy + 16 || tag == DTA_Dummy + 17)   /* Visible, TotalHoriz */
        v = p->w;
    else if (tag == DTA_NominalVert || tag == DTA_Dummy + 12 || tag == DTA_Dummy + 13)      /* Visible, TotalVert */
        v = p->h;
    else if (tag == PDTA_NumColors)
        v = 0;
    else if (tag == DTA_Dummy + 256)                     /* PDTA_AlphaChannel */
        v = p->alpha;
    else if (p->sample && (tag == DTA_Dummy + 502 || tag == DTA_Dummy + 513 || tag == DTA_Dummy + 514))
        v = p->sample;                                   /* SDTA_Sample, LeftSample, RightSample */
    else if (p->sample && tag == DTA_Dummy + 503)
        v = p->slen;                                     /* SDTA_SampleLength */
    else if (p->sample && tag == DTA_Dummy + 504)
        v = 3579545u / p->rate;                          /* SDTA_Period */
    else if (p->sample && tag == DTA_Dummy + 505)
        v = 64;                                          /* SDTA_Volume */
    else if (p->sample && tag == DTA_Dummy + 506)
        v = 1;                                           /* SDTA_Cycles */
    else if (p->sample && tag == DTA_Dummy + 511)
        v = p->rate;                                     /* SDTA_SamplesPerSec */
    else if (p->sample && tag == DTA_Dummy + 501)
        v = p->vhdr;                                     /* SDTA_VoiceHeader */
    else
        return 0;
    if (store)
        WR32(store, v);
    return 1;
}

/* GA_Left .. GA_RelHeight (GA_Dummy + 1..8) of a picture object used as a gadget */
static void dt_gtags(qrx_mos_t *m, dtpic_t *p, uint32_t tags)
{
    uint32_t i;
    for (i = 0; p && tags && i < 128; i++) {
        uint32_t t = RD32(tags + 8u * i), v = RD32(tags + 8u * i + 4u), k;
        if (t == 0)
            break;
        if (t == 2) { tags = v; i = (uint32_t)-1; continue; }
        if (t == 3) { i += v; continue; }
        if (t < 0x80030001u || t > 0x80030008u)
            continue;
        k = t - 0x80030001u;             /* 0 Left, 1 RelRight, 2 Top, 3 RelBottom, 4 Width, 5 RelWidth, 6 Height, 7 RelHeight */
        p->has[k / 2] = 1;
        p->rel[k / 2] = (uint8_t)(k & 1);
        if (k / 2 == 0) p->gl = (int32_t)v;
        else if (k / 2 == 1) p->gt = (int32_t)v;
        else if (k / 2 == 2) p->gw = (int32_t)v;
        else p->gh = (int32_t)v;
    }
}

/* the picture into a window as its gadget box says (the top left part when the box is smaller) */
static void dt_draw_win(qrx_mos_t *m, dtpic_t *p, uint32_t win)
{
    int32_t ww, wh, bl, bt, br, bb, x, y, w, h;
    if (!p || !win || !p->argb || !RD32(win + 50))
        return;
    ww = (int16_t)RD16(win + 8);
    wh = (int16_t)RD16(win + 10);
    bl = qrx_mos_rd8(m, win + 54);
    bt = qrx_mos_rd8(m, win + 55);
    br = qrx_mos_rd8(m, win + 56);
    bb = qrx_mos_rd8(m, win + 57);
    x = p->has[0] ? (p->rel[0] ? ww + p->gl : p->gl) : bl;
    y = p->has[1] ? (p->rel[1] ? wh + p->gt : p->gt) : bt;
    w = p->has[2] ? (p->rel[2] ? ww + p->gw : p->gw) : ww - bl - br;
    h = p->has[3] ? (p->rel[3] ? wh + p->gh : p->gh) : wh - bt - bb;
    if (w > (int32_t)p->w) w = (int32_t)p->w;
    if (h > (int32_t)p->h) h = (int32_t)p->h;
    if (x + w > ww - br) w = ww - br - x;
    if (y + h > wh - bb) h = wh - bb - y;
    if (w <= 0 || h <= 0)
        return;
    argb_to_rp(m, p->argb, p->w * 4u, 0, 0, RD32(win + 50), x, y, (uint32_t)w, (uint32_t)h);
}

/* A BOOPSI method on a picture object: 1 if obj is one. */
static int dt_method(qrx_mos_t *m, uint32_t obj, uint32_t msg, uint32_t *r)
{
    dtpic_t *p = dtpic(obj);
    uint32_t id;
    if (!p)
        return 0;
    id = msg ? RD32(msg) : 0;
    *r = 0;
    if (id == PDTM_READPIXELARRAY) {
        /* { MethodID, PixelData, PixelFormat, PixelArrayMod, Left, Top, Width, Height } */
        uint32_t data = RD32(msg + 4), fmt = RD32(msg + 8), mod = RD32(msg + 12), l = RD32(msg + 16),
                 t = RD32(msg + 20), w = RD32(msg + 24), h = RD32(msg + 28), x, y;
        for (y = 0; y < h && t + y < p->h; y++)
            for (x = 0; x < w && l + x < p->w; x++) {
                uint32_t c = RD32(p->argb + ((t + y) * p->w + l + x) * 4u), o;
                uint8_t a = (uint8_t)(c >> 24), rr = (uint8_t)(c >> 16), g = (uint8_t)(c >> 8), b = (uint8_t)c;
                switch (fmt) {
                case 0: o = data + y * mod + x * 3u; WR8(o, rr); WR8(o + 1, g); WR8(o + 2, b); break;
                case 1: WR32(data + y * mod + x * 4u, (uint32_t)rr << 24 | (uint32_t)g << 16 | (uint32_t)b << 8 | a); break;
                case 2: WR32(data + y * mod + x * 4u, c); break;
                default: WR8(data + y * mod + x, (rr * 77 + g * 151 + b * 28) >> 8); break;
                }
            }
        *r = 1;
        return 1;
    }
    if (id == OM_GET) {
        *r = dt_get(m, p, RD32(msg + 4), RD32(msg + 8));
        return 1;
    }
    if (id == OM_DISPOSE) {
        if (p->bm && p->guibm)
            qrx_mos_gui_bitmap_free(m, p->bm);
        else if (p->bm)
            free_bitmap(m, p->bm);
        qrx_mos_dealloc(m, p->argb);
        qrx_mos_dealloc(m, p->bmh);
        qrx_mos_dealloc(m, p->obj - 4u);
        memset(p, 0, sizeof(*p));
        return 1;
    }
    *r = id == DTM_PROCLAYOUT || id == DTM_FRAMEBOX ? 1u : 0u;
    return 1;
}

int qrx_os4_dt_dispatch(qrx_mos_t *m, uint32_t obj, uint32_t msg, uint32_t *r)
{
    return dt_method(m, obj, msg, r);
}

/* SetDTAttrsA / GetDTAttrsA / DoDTMethodA on an object of a real BOOPSI class (a 68k picture
 * datatype of QRXOS3 working on its own object, qrx_os3_dt68.c): OM_SET, OM_GET, the method */
static uint32_t boopsi_tagmsg(qrx_mos_t *m, qrx_os4_t *o, uint32_t obj, uint32_t id, uint32_t a, uint32_t b)
{
    uint32_t msg = qrx_mos_alloc(m, 16, MEMF_CLEAR), r = 0;
    if (!msg)
        return 0;
    WR32(msg, id);
    WR32(msg + 4, a);
    WR32(msg + 8, b);
    r = qrx_os4_boopsi_do(m, o, obj, msg);
    qrx_mos_dealloc(m, msg);
    return r;
}

static int datatypes(qrx_mos_t *m, qrx_os4_t *o, const char *name, uint32_t *r)
{
#define IS(x) (name[0] == (x)[0] && name[1] == (x)[1] && !strcmp(name, x))   /* (two characters first: cheap) */
    if (IS("NewDTObjectA")) {
        *r = new_dtobject(m, o, ARG(1), ARG(2));
        dt_gtags(m, dtpic(*r), ARG(2));
        return 1;
    }
    if (!dtpic(ARG(1)) && qrx_os4_boopsi_is_obj(ARG(1))) {
        if (IS("GetDTAttrsA")) {
            uint32_t list = ARG(2), n = 0, i;
            for (i = 0; list && i < 64; i++) {
                uint32_t t = RD32(list + 8u * i);
                if (t == 0)
                    break;
                if (t == 2) { list = RD32(list + 8u * i + 4u); i = (uint32_t)-1; continue; }
                if (t == 1 || t == 3)
                    continue;
                n += boopsi_tagmsg(m, o, ARG(1), OM_GET, t, RD32(list + 8u * i + 4u)) != 0;
            }
            *r = n;
            return 1;
        }
        if (IS("SetDTAttrsA")) {                     /* (object, window, requester, tags) */
            *r = boopsi_tagmsg(m, o, ARG(1), 0x103u, ARG(4), 0);    /* OM_SET */
            return 1;
        }
        if (IS("DoDTMethodA")) {
            *r = qrx_os4_boopsi_do(m, o, ARG(1), ARG(4));
            return 1;
        }
        if (IS("DisposeDTObject")) {
            qrx_os4_boopsi_dispose(m, o, ARG(1));
            *r = 0;
            return 1;
        }
    }
    if (IS("ObtainDataTypeA") && qrx_os4_dt68_obtain_hook) {   /* QRXOS3: a DataType record */
        *r = qrx_os4_dt68_obtain_hook(m, o, ARG(1), ARG(2), ARG(3));
        return 1;
    }
    if (IS("ReleaseDataType") && qrx_os4_dt68_obtain_hook) {
        if (ARG(1))
            qrx_mos_dealloc(m, ARG(1));
        *r = 0;
        return 1;
    }
    if (IS("ObtainDataTypeA") || IS("ReleaseDataType")) {   /* no DataType records: "unknown type" */
        *r = 0;
        return 1;
    }
    if (IS("DisposeDTObject")) {
        uint32_t msg = qrx_mos_alloc(m, 4, 0);
        if (msg) {
            WR32(msg, OM_DISPOSE);
            dt_method(m, ARG(1), msg, r);
            qrx_mos_dealloc(m, msg);
        }
        *r = 0;
        return 1;
    }
    if (IS("GetDTAttrsA")) {
        /* (object, taglist of tag/storage pairs) -> number of attributes got */
        dtpic_t *p = dtpic(ARG(1));
        uint32_t list = ARG(2), n = 0, i;
        for (i = 0; p && list && i < 64; i++) {
            uint32_t t = RD32(list + 8u * i);
            if (t == 0)
                break;
            if (t == 2) { list = RD32(list + 8u * i + 4u); i = (uint32_t)-1; continue; }
            if (t == 1 || t == 3)
                continue;
            n += dt_get(m, p, t, RD32(list + 8u * i + 4u));
        }
        *r = n;
        return 1;
    }
    if (IS("SetDTAttrsA")) {                         /* (object, window, requester, tags) */
        dt_gtags(m, dtpic(ARG(1)), ARG(4));
        *r = 0;
        return 1;
    }
    if (IS("RefreshDTObjectA")) {                    /* (object, window, requester, tags) */
        dtpic_t *p = dtpic(ARG(1));
        if (p && (ARG(2) || p->win))
            dt_draw_win(m, p, ARG(2) ? ARG(2) : p->win);
        *r = 0;
        return 1;
    }
    if (IS("AddDTObject")) {
        /* (window, requester, object, position): the picture is laid out at once; the program
         * hears it as IDCMP_IDCMPUPDATE with DTA_Sync (DTView2 waits for that) */
        dtpic_t *p = dtpic(ARG(3));
        *r = (uint32_t)-1;
        if (p && ARG(1)) {
            uint32_t tg[6] = { DTA_Dummy + 28, 0, DTA_Dummy + 29, 1, 0x8003000Fu, 0 };   /* Busy, Sync, GA_ID */
            p->win = ARG(1);
            dt_draw_win(m, p, p->win);
            qrx_mos_gui_post(m, p->win, 0x00800000u, 0, tg, 3);
            *r = 0;
        }
        return 1;
    }
    if (IS("RemoveDTObject")) {                      /* (window, object) */
        dtpic_t *p = dtpic(ARG(2));
        if (p)
            p->win = 0;
        *r = p ? 0 : (uint32_t)-1;
        return 1;
    }
    if (IS("DrawDTObjectA")) {                       /* (rp, object, x, y, w, h, th, tv) */
        dtpic_t *p = dtpic(ARG(2));
        uint32_t w = ARG(5), h = ARG(6), th = ARG(7), tv = ARG(8);
        *r = 0;
        if (p && p->argb && ARG(1) && th < p->w && tv < p->h) {
            if (w > p->w - th) w = p->w - th;
            if (h > p->h - tv) h = p->h - tv;
            argb_to_rp(m, p->argb, p->w * 4u, th, tv, ARG(1), (int32_t)ARG(3), (int32_t)ARG(4), w, h);
            *r = 1;
        }
        return 1;
    }
    if (IS("DoDTMethodA")) {
        /* (object, window, requester, msg) */
        if (!dt_method(m, ARG(1), ARG(4), r))
            *r = 0;
        return 1;
    }
    return 0;
#undef IS
}

/* ------------------------------------------------------------ entry points */


/* ------------------------------------------------------------ headless (host) */
/* intuition GetWindowAttr(win, attr, data, size) and GetWindowAttrsA(win, taglist) of AmigaOS 4:
 * the position and sizes from the window (struct Window: LeftEdge 4, TopEdge 6, Width 8, Height 10,
 * BorderLeft..BorderBottom 54..57); SDL asks for them */
static int scaled_size(uint32_t win, int *vw, int *vh);
static int get_window_attrs(qrx_mos_t *m, const char *name, uint32_t *r)
{
    uint32_t win = ARG(1);
    int single = !strcmp(name, "GetWindowAttr");
    uint32_t tags = single ? 0 : (!strcmp(name, "GetWindowAttrs") ? qrx_os4_varargs(m) : ARG(2)), g = 0;
    if (!win)
        return 0;
    for (;;) {
        uint32_t t = single ? ARG(2) : RD32(tags), p = single ? ARG(3) : RD32(tags + 4), v;
        if (!single && (t == 0 || g++ > 64))
            break;
        if (!single && t == 2) {                                  /* TAG_MORE */
            tags = p;
            continue;
        }
        switch (t) {
        case 0x80000064u: v = RD16(win + 4); break;                /* WA_Left */
        case 0x80000065u: v = RD16(win + 6); break;                /* WA_Top */
        case 0x80000066u: v = RD16(win + 8); break;                /* WA_Width */
        case 0x80000067u: v = RD16(win + 10); break;               /* WA_Height */
        case 0x80000076u: v = (uint32_t)((int)RD16(win + 8) - qrx_mos_rd8(m, win + 54) - qrx_mos_rd8(m, win + 56)); break;
        case 0x80000077u: v = (uint32_t)((int)RD16(win + 10) - qrx_mos_rd8(m, win + 55) - qrx_mos_rd8(m, win + 57)); break;
        default: v = 0; break;
        }
        {   /* a window scaled down to fit (scaled_open): the size the program asked for */
            int vw, vh;
            if (scaled_size(win, &vw, &vh)) {
                int bw = qrx_mos_rd8(m, win + 54) + qrx_mos_rd8(m, win + 56), bh = qrx_mos_rd8(m, win + 55) + qrx_mos_rd8(m, win + 57);
                if (t == 0x80000066u) v = (uint32_t)(vw + bw);
                else if (t == 0x80000067u) v = (uint32_t)(vh + bh);
                else if (t == 0x80000076u) v = (uint32_t)vw;
                else if (t == 0x80000077u) v = (uint32_t)vh;
            }
        }
        if (p)
            WR32(p, v);
        if (single)
            break;
        tags += 8;
    }
    *r = 0;
    return 1;
}

#ifndef __AROS__
/* QRX_OS4_HEADLESS=file.ppm on a host without a display: a public screen and windows whose
 * RastPorts draw into chunky bitmaps in guest memory; the last window opened is written to
 * the file when it closes and when the program ends. For testing GUI programs on the host. */
static qrx_mos_t *hl_m;
static uint32_t hl_screen, hl_win;
static const char *hl_file;

static void hl_dump(void)
{
    qrx_mos_t *m = hl_m;
    softbm_t *s;
    FILE *fp;
    uint32_t x, y;
    if (!m || !hl_win || !(s = soft(RD32(RD32(hl_win + 50) + 4))) || !(fp = fopen(hl_file, "wb"))) {
        if (getenv("QRX_OS4_GFXDEBUG") && m && hl_win)
            fprintf(stderr, "[headless] no picture: rp %08x bitmap %08x\n", RD32(hl_win + 50),
                    RD32(RD32(hl_win + 50) + 4));
        return;
    }
    if (getenv("QRX_OS4_HEADLESS_SERIES")) {
        /* also every picture numbered (file.NNN.ppm), for programs whose last picture is black */
        static unsigned n;
        char name[1100];
        FILE *f2;
        snprintf(name, sizeof(name), "%s.%03u.ppm", hl_file, n++);
        if ((f2 = fopen(name, "wb")) != NULL) {
            fprintf(f2, "P6\n%u %u\n255\n", s->w, s->h);
            for (y = 0; y < s->h; y++)
                for (x = 0; x < s->w; x++) {
                    uint32_t c = get_px(m->mem + s->mem + y * s->bpr + x * fmt_bpp(s->fmt), s->fmt);
                    fputc((int)(c >> 16 & 0xFF), f2);
                    fputc((int)(c >> 8 & 0xFF), f2);
                    fputc((int)(c & 0xFF), f2);
                }
            fclose(f2);
        }
    }
    fprintf(fp, "P6\n%u %u\n255\n", s->w, s->h);
    for (y = 0; y < s->h; y++)
        for (x = 0; x < s->w; x++) {
            uint32_t c = get_px(m->mem + s->mem + y * s->bpr + x * fmt_bpp(s->fmt), s->fmt);
            fputc((int)(c >> 16 & 0xFF), fp);
            fputc((int)(c >> 8 & 0xFF), fp);
            fputc((int)(c & 0xFF), fp);
        }
    fclose(fp);
}

/* the window once more, when the program is ended from outside (qrx-os4's SIGTERM) */
void qrx_os4_headless_dump(void)
{
    hl_dump();
}

static uint32_t hl_rastport(qrx_mos_t *m, uint32_t bm)
{
    uint32_t rp = qrx_mos_alloc(m, 100, MEMF_CLEAR);
    if (rp) {
        WR32(rp + 4, bm);
        WR8(rp + 25, 1);                 /* FgPen */
        WR8(rp + 28, 0);                 /* DrawMode JAM1 */
    }
    return rp;
}

/* Input for tests without a display: QRX_OS4_KEYS="ms:k:rawkey,ms:m:x:y,ms:v:x:y,..." posts IDCMP_RAWKEY
 * (key down, up 80 ms later), mouse clicks (m: IDCMP_MOUSEBUTTONS at window position x,y) and
 * pointer moves (v) to the window, ms after it opened. */
static uint64_t hl_open_ms;
static struct { uint32_t ms, cls, code, x, y; } hl_ev[256];
static int hl_nev = -1, hl_next;

static void hl_post(qrx_mos_t *m, uint32_t cls, uint32_t code, uint32_t x, uint32_t y)
{
    uint32_t d[8] = { 0 }, a[6] = { 0 }, im = qrx_mos_alloc(m, 64, MEMF_CLEAR), port = RD32(hl_win + 86);
    if (!im || !port)
        return;
    qrx_mos_wr8(m, im + 8, 5);                  /* NT_MESSAGE */
    WR16(im + 18, 52);
    WR32(im + 20, cls);
    WR16(im + 24, code);
    WR16(im + 32, x);
    WR16(im + 34, y);
    WR32(im + 44, hl_win);
    WR16(hl_win + 12, y);                       /* Window.MouseY, MouseX */
    WR16(hl_win + 14, x);
    a[0] = port;
    a[1] = im;
    qrx_os4_mos_call(m, "exec.library", -366, d, a);   /* PutMsg */
}

static int hl_pump(qrx_mos_t *m)
{
    int n = 0;
    if (hl_nev < 0) {
        const char *e = getenv("QRX_OS4_KEYS");
        hl_nev = 0;
        while (e && *e && hl_nev < 250) {
            unsigned ms, a1, a2 = 0;
            char t;
            if (sscanf(e, "%u:%c:%i:%i", &ms, &t, &a1, &a2) < 3)
                break;
            if (t == 'k') {
                hl_ev[hl_nev].ms = ms; hl_ev[hl_nev].cls = 0x400u; hl_ev[hl_nev++].code = a1;
                hl_ev[hl_nev].ms = ms + 80; hl_ev[hl_nev].cls = 0x400u; hl_ev[hl_nev++].code = a1 | 0x80u;
            } else if (t == 'v') {      /* the pointer only moves there */
                hl_ev[hl_nev].ms = ms; hl_ev[hl_nev].cls = 0x10u; hl_ev[hl_nev].x = a1; hl_ev[hl_nev++].y = a2;
            } else {
                hl_ev[hl_nev].ms = ms; hl_ev[hl_nev].cls = 0x10u; hl_ev[hl_nev].x = a1; hl_ev[hl_nev++].y = a2;
                hl_ev[hl_nev].ms = ms + 1; hl_ev[hl_nev].cls = 0x8u; hl_ev[hl_nev].code = 0x68;
                hl_ev[hl_nev].x = a1; hl_ev[hl_nev++].y = a2;
                hl_ev[hl_nev].ms = ms + 80; hl_ev[hl_nev].cls = 0x8u; hl_ev[hl_nev].code = 0xE8;
                hl_ev[hl_nev].x = a1; hl_ev[hl_nev++].y = a2;
            }
            e = strchr(e, ',');
            if (e)
                e++;
        }
    }
    if (!hl_win)
        return 0;
    if (!hl_open_ms)
        hl_open_ms = qrx_mos_now_ms();
    while (hl_next < hl_nev && qrx_mos_now_ms() - hl_open_ms >= hl_ev[hl_next].ms) {
        hl_post(m, hl_ev[hl_next].cls, hl_ev[hl_next].code, hl_ev[hl_next].x, hl_ev[hl_next].y);
        if (getenv("QRX_OS4_GFXDEBUG"))
            fprintf(stderr, "[headless] input %08x code %02x at %u ms\n", hl_ev[hl_next].cls, hl_ev[hl_next].code,
                    hl_ev[hl_next].ms);
        hl_next++;
        n++;
    }
    {
        /* the picture to the file every second, also while the program only waits */
        static uint64_t last;
        uint64_t now = qrx_mos_now_ms();
        if (now - last >= 1000u) {
            last = now;
            hl_dump();
        }
    }
    return n;
}

static int headless(qrx_mos_t *m, const char *name, uint32_t *r)
{
    if (!strcmp(name, "LockPubScreen") || !strcmp(name, "GetDefaultPubScreen")) {
        if (!hl_screen) {
            uint32_t sc = qrx_mos_alloc(m, 400, MEMF_CLEAR), bm = new_bitmap(m, 1024, 768, 32, RGBFB_A8R8G8B8, 1);
            if (!sc || !bm)
                return 0;
            WR16(sc + 12, 1024);
            WR16(sc + 14, 768);
            WR8(sc + 30, 18);            /* BarHeight */
            WR8(sc + 35, 4); WR8(sc + 36, 4); WR8(sc + 37, 4); WR8(sc + 38, 4);
            WR32(sc + 84 + 4, bm);       /* RastPort.BitMap */
            hl_screen = sc;
        }
        *r = hl_screen;
        return 1;
    }
    if (!strcmp(name, "UnlockPubScreen")) {
        *r = 0;
        return 1;
    }
    if (!strcmp(name, "OpenWindowTagList") || !strcmp(name, "OpenWindowTags")) {
        uint32_t tags = !strcmp(name, "OpenWindowTags") ? qrx_os4_varargs(m) : ARG(2), g = 0;
        uint32_t w = 640, h = 480, iw = 0, ih = 0, left = 0, top = 0, win, bm, rp, port, layer, uport = 0;
        uint32_t d[8] = { 0 }, a[6] = { 0 };
        while (tags && g++ < 512) {
            uint32_t t = RD32(tags), v = RD32(tags + 4);
            if (t == 0)
                break;
            if (t == 2) { tags = v; continue; }                  /* TAG_MORE */
            if (getenv("QRX_OS4_GFXDEBUG"))
                fprintf(stderr, "[gfx] window tag %08x = %08x\n", t, v);
            if (t == 0x80000064u) left = v;
            else if (t == 0x80000065u) top = v;
            else if (t == 0x80000066u) w = v;
            else if (t == 0x80000067u) h = v;
            else if (t == 0x80000076u) iw = v;
            else if (t == 0x80000077u) ih = v;
            else if (t == 0x8000009Du) uport = v;          /* WA_UserPort: the program's own */
            tags += 8;
        }
        if (iw) w = iw + 8;
        if (ih) h = ih + 22;
        /* the window's bitmap is its own here, while programs that draw into a locked bitmap
         * (SDL) count from the screen's corner: the window sits at 0,0 */
        left = top = 0;
        if (w > 4096 || h > 4096 || !w || !h)
            w = 640, h = 480;
        if (!hl_screen) {                    /* a window without LockPubScreen before */
            uint32_t sr;
            headless(m, "LockPubScreen", &sr);
        }
        win = qrx_mos_alloc(m, 256, MEMF_CLEAR);
        bm = new_bitmap(m, w, h, 32, RGBFB_A8R8G8B8, 1);
        layer = qrx_mos_alloc(m, 200, MEMF_CLEAR);
        if (!win || !bm || !layer || !(rp = hl_rastport(m, bm)))
            return 0;
        port = uport ? uport : qrx_os4_mos_call(m, "exec.library", -666, d, a);    /* CreateMsgPort */
        WR16(win + 4, left); WR16(win + 6, top); WR16(win + 8, w); WR16(win + 10, h);
        WR16(win + 16, 1); WR16(win + 18, 1); WR16(win + 20, 4096); WR16(win + 22, 4096);
        WR32(win + 46, hl_screen);
        WR32(win + 50, rp);
        WR8(win + 54, 4); WR8(win + 55, 18); WR8(win + 56, 4); WR8(win + 57, 4);
        WR32(win + 86, port);
        WR16(win + 112, w - 8); WR16(win + 114, h - 22);
        WR32(win + 124, layer);
        WR32(layer + 12, rp);            /* Layer.rp */
        WR16(layer + 16, left); WR16(layer + 18, top);
        WR16(layer + 20, left + w - 1); WR16(layer + 22, top + h - 1);
        WR32(rp, layer);
        hl_win = win;
        hl_m = m;
        hl_open_ms = qrx_mos_now_ms();
        m->idle_pump = hl_pump;
        fprintf(stderr, "[headless] window %ux%u opened (window %08x rp %08x bitmap %08x)\n", w, h, win, rp, bm);
        *r = win;
        return 1;
    }
    if (!strcmp(name, "CloseWindow")) {
        if (ARG(1) == hl_win)
            hl_dump();
        *r = 0;
        return 1;
    }
    if (!strcmp(name, "GetWindowAttr") || !strcmp(name, "GetWindowAttrs") || !strcmp(name, "GetWindowAttrsA"))
        return get_window_attrs(m, name, r);
    if (!strcmp(name, "ModifyIDCMP") || !strcmp(name, "SetWindowTitles") || !strcmp(name, "ActivateWindow") ||
        !strcmp(name, "WindowToFront") || !strcmp(name, "WindowLimits") || !strcmp(name, "ScreenToFront") ||
        !strcmp(name, "SetWindowPointerA") || !strcmp(name, "SetWindowPointer")) {
        *r = 1;
        return 1;
    }
    if (!strcmp(name, "SetWindowAttrsA") || !strcmp(name, "SetWindowAttrs") || !strcmp(name, "SetWindowAttr")) {
        *r = 0;                 /* 0: done (SDL's GL window takes anything else as a failure) */
        return 1;
    }
    return 0;
}
#endif


/* graphics.library (AmigaOS 4.1) WritePixelArray(src, srcX, srcY, srcBPR, PIX_FMT, rp, dstX, dstY, w, h):
 * PIX_FMT numbers are the RGBFB ones. */
static int g_writepixelarray(qrx_mos_t *m, uint32_t *r)
{
    uint32_t src = ARG(1), sx = ARG(2), sy = ARG(3), bpr = ARG(4), f = ARG(5), rp = ARG(6);
    int32_t dx = (int32_t)ARG(7), dy = (int32_t)ARG(8);
    uint32_t w = ARG(9), h = ARG(10), bpp, t, x, y;
    *r = 0;
    if (!rp || !src || !w || !h || w > 8192 || h > 8192 || f == RGBFB_NONE || f > RGBFB_B5G5R5PC)
        return 1;
    bpp = fmt_bpp(f);
    if (!qrx_mos_valid(m, src + sy * bpr + sx * bpp, (h - 1) * bpr + w * bpp))
        return 1;
    if (getenv("QRX_OS4_GFXDEBUG")) {
        uint32_t nz = 0, i;
        for (i = 0; i < w * bpp && i < bpr * h; i++)
            nz += m->mem[src + (sy + h / 2) * bpr + sx * bpp + i] != 0;
        const uint8_t *b = m->mem + src + (sy + h / 2) * bpr + sx * bpp;
        fprintf(stderr, "[gfx] WritePixelArray fmt %u %ux%u -> rp %08x (%d,%d) bm %08x soft %d, mid row nonzero %u:"
                " %02x%02x%02x%02x %02x%02x%02x%02x\n", f, w, h, rp, dx, dy, RD32(rp + 4),
                soft(RD32(rp + 4)) != NULL, nz, b[0], b[1], b[2], b[3], b[400], b[401], b[402], b[403]);
    }
    t = qrx_mos_alloc(m, w * h * 4u, 0);
    if (!t)
        return 1;
    for (y = 0; y < h; y++) {
        const uint8_t *sp = m->mem + src + (sy + y) * bpr + sx * bpp;
        uint8_t *tp = m->mem + t + y * w * 4u;
        for (x = 0; x < w; x++, sp += bpp, tp += 4) {
            uint32_t c = get_px(sp, f);
            tp[0] = (uint8_t)(c >> 24); tp[1] = (uint8_t)(c >> 16); tp[2] = (uint8_t)(c >> 8); tp[3] = (uint8_t)c;
        }
    }
    argb_to_rp(m, t, w * 4u, 0, 0, rp, dx, dy, w, h);
    qrx_mos_dealloc(m, t);
    return 1;
}

/* ReadPixelArray(rp, srcX, srcY, dst, dstX, dstY, dstBPR, PIX_FMT, w, h) */
static int g_readpixelarray(qrx_mos_t *m, uint32_t *r)
{
    uint32_t rp = ARG(1), dst = ARG(4), dxo = ARG(5), dyo = ARG(6), bpr = ARG(7), f = ARG(8);
    uint32_t w = ARG(9), h = ARG(10), bpp, t, x, y;
    *r = 0;
    if (!rp || !dst || !w || !h || w > 8192 || h > 8192 || f == RGBFB_NONE || f > RGBFB_B5G5R5PC)
        return 1;
    bpp = fmt_bpp(f);
    if (!qrx_mos_valid(m, dst + dyo * bpr + dxo * bpp, (h - 1) * bpr + w * bpp))
        return 1;
    t = qrx_mos_alloc(m, w * h * 4u, MEMF_CLEAR);
    if (!t)
        return 1;
    rp_to_argb(m, rp, (int32_t)ARG(2), (int32_t)ARG(3), t, w * 4u, w, h);
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++)
            put_px(m->mem + dst + (dyo + y) * bpr + (dxo + x) * bpp, f, RD32(t + (y * w + x) * 4u));
    qrx_mos_dealloc(m, t);
    return 1;
}

/* CompositeTagList(op, srcbm, dstbm, tags) between bitmaps in guest memory: COMPOSITE_Src,
 * Src_Over_Dest (with the source's alpha, SrcAlpha 16.16) and Clear; a scaled rectangle or
 * textured triangles (vertex array mode), by nearest pixel; DestX/Y/Width/Height clip. */
/* ------------------------------------------------------------ windows larger than the screen */
/* A program that asks for a window larger than the screen (Wesnoth 1.19: at least 1280x720, the
 * desk is 1024x768) gets one scaled down to fit, in the same proportions. It keeps seeing the size
 * it asked for (GetWindowAttrs WA_InnerWidth/Height), its BltBitMapTagList blits into the window
 * are scaled down (bilinear), and the mouse positions of its IDCMP messages are scaled up. */
typedef struct { uint32_t win, rp; int vw, vh, rw, rh, bl, bt; } scaledwin_t;
static scaledwin_t scaled[8];

static scaledwin_t *scaled_by_win(uint32_t win)
{
    unsigned i;
    for (i = 0; win && i < 8; i++)
        if (scaled[i].win == win)
            return &scaled[i];
    return NULL;
}

static scaledwin_t *scaled_by_rp(uint32_t rp)
{
    unsigned i;
    for (i = 0; rp && i < 8; i++)
        if (scaled[i].win && scaled[i].rp == rp)
            return &scaled[i];
    return NULL;
}

static int scaled_size(uint32_t win, int *vw, int *vh)
{
    scaledwin_t *w = scaled_by_win(win);
    if (!w)
        return 0;
    *vw = w->vw;
    *vh = w->vh;
    return 1;
}

/* the hook of qrx_mos_gui.c: a scaled window's mouse position (window coordinates) as the
 * program sees it */
extern void (*qrx_mos_mouse_map)(qrx_mos_t *m, uint32_t gwin, int *x, int *y);
extern void (*qrx_mos_size_map)(qrx_mos_t *m, uint32_t gwin, int *w, int *h);
static void scaled_wsize(qrx_mos_t *m, uint32_t gwin, int *w, int *h)
{
    scaledwin_t *s = scaled_by_win(gwin);
    if (!s)
        return;
    *w = *w - s->rw + s->vw;
    *h = *h - s->rh + s->vh;
}
static void scaled_mouse(qrx_mos_t *m, uint32_t gwin, int *x, int *y)
{
    scaledwin_t *w = scaled_by_win(gwin);
    (void)m;
    if (!w)
        return;
    *x = w->bl + (*x - w->bl) * w->vw / w->rw;
    *y = w->bt + (*y - w->bt) * w->vh / w->rh;
}

/* the ARGB rectangle t (w x h) at window position (dx, dy) of a scaled window, into its RastPort */
static void scaled_blit(qrx_mos_t *m, scaledwin_t *sw, uint32_t t, int32_t dx, int32_t dy, uint32_t w, uint32_t h)
{
    int32_t x0 = sw->bl + (int32_t)((int64_t)(dx - sw->bl) * sw->rw / sw->vw);
    int32_t y0 = sw->bt + (int32_t)((int64_t)(dy - sw->bt) * sw->rh / sw->vh);
    int32_t x1 = sw->bl + (int32_t)((int64_t)(dx + (int32_t)w - sw->bl) * sw->rw / sw->vw);
    int32_t y1 = sw->bt + (int32_t)((int64_t)(dy + (int32_t)h - sw->bt) * sw->rh / sw->vh);
    uint32_t ow = x1 > x0 ? (uint32_t)(x1 - x0) : 0, oh = y1 > y0 ? (uint32_t)(y1 - y0) : 0, x, y, o;
    if (!ow || !oh || !(o = qrx_mos_alloc(m, ow * oh * 4u, 0)))
        return;
    for (y = 0; y < oh; y++) {
        /* the source position of this pixel's centre, 16.16, relative to the rectangle */
        int64_t fy = (((int64_t)(y0 + (int32_t)y - sw->bt) * 2 + 1) * sw->vh * 32768) / sw->rh - (int64_t)(dy - sw->bt) * 65536 - 32768;
        int32_t iy = (int32_t)(fy >> 16), ay = (int32_t)(fy & 0xFFFF), iy1;
        if (fy < 0) { iy = 0; ay = 0; }
        if (iy >= (int32_t)h - 1) { iy = (int32_t)h - 1; ay = 0; }
        iy1 = iy + 1 < (int32_t)h ? iy + 1 : iy;
        for (x = 0; x < ow; x++) {
            int64_t fx = (((int64_t)(x0 + (int32_t)x - sw->bl) * 2 + 1) * sw->vw * 32768) / sw->rw - (int64_t)(dx - sw->bl) * 65536 - 32768;
            int32_t ix = (int32_t)(fx >> 16), ax = (int32_t)(fx & 0xFFFF), ix1, c;
            uint32_t p00, p01, p10, p11, out = 0;
            if (fx < 0) { ix = 0; ax = 0; }
            if (ix >= (int32_t)w - 1) { ix = (int32_t)w - 1; ax = 0; }
            ix1 = ix + 1 < (int32_t)w ? ix + 1 : ix;
            p00 = RD32(t + ((uint32_t)iy * w + (uint32_t)ix) * 4u);
            p01 = RD32(t + ((uint32_t)iy * w + (uint32_t)ix1) * 4u);
            p10 = RD32(t + ((uint32_t)iy1 * w + (uint32_t)ix) * 4u);
            p11 = RD32(t + ((uint32_t)iy1 * w + (uint32_t)ix1) * 4u);
            for (c = 0; c < 32; c += 8) {
                int64_t a = (p00 >> c) & 255, b = (p01 >> c) & 255, cc = (p10 >> c) & 255, d = (p11 >> c) & 255;
                int64_t top = a * (65536 - ax) + b * ax, bot = cc * (65536 - ax) + d * ax;
                out |= (uint32_t)(((top * (65536 - ay) + bot * ay) >> 32) & 255) << c;
            }
            WR32(o + (y * ow + x) * 4u, out);
        }
    }
    argb_to_rp(m, o, ow * 4u, 0, 0, sw->rp, x0, y0, ow, oh);
    qrx_mos_dealloc(m, o);
}

/* WA_UserPort is WA_Dummy + 58 (0x8000009D) on AmigaOS 4 and WA_Dummy + 162 (0x80000105) on
 * MorphOS, which the bridge knows: without it the window gets a port of its own and a program that
 * waits at its shared port (SDL's videodata->userPort) never hears its IDCMP messages. The tag
 * becomes the MorphOS one for the time of the call. 0: no such tag (the usual path opens it). */
static int scaled_open(qrx_mos_t *m, const char *name, uint32_t *r);
static int os4_userport_open(qrx_mos_t *m, const char *name, uint32_t *r)
{
    uint32_t tags = !strcmp(name, "OpenWindowTags") ? qrx_os4_varargs(m) : ARG(2), nw = ARG(1);
    uint32_t at[4], n = 0, t, g = 0, a[6] = { 0, 0, 0, 0, 0, 0 }, win = 0, i;
    int p;
#ifndef __AROS__
    if (!hl_file)
        hl_file = getenv("QRX_OS4_HEADLESS") ? getenv("QRX_OS4_HEADLESS") : "";
    if (hl_file[0])
        return 0;                              /* (the headless window reads the OS4 tag itself) */
#endif
    for (t = tags; t && g++ < 128 && n < 4; t += 8) {
        uint32_t tg = RD32(t), v = RD32(t + 4);
        if (tg == 0) break;
        if (tg == 2) { t = v - 8; continue; }  /* TAG_MORE */
        if (tg == 3) { t += 8 * v; continue; } /* TAG_SKIP */
        if (tg == 0x8000009Du)
            at[n++] = t;
    }
    if (!n)
        return 0;
    for (i = 0; i < n; i++)
        WR32(at[i], 0x80000105u);
    a[0] = nw;
    a[1] = tags;
    if (scaled_open(m, name, r))               /* (a window too big for the screen) */
        p = 1;
    else if ((p = qrx_os4_intuition_call(m, NULL, "OpenWindowTagList", -606, a, &win)) != 0)
        *r = win;
    for (i = 0; i < n; i++)
        WR32(at[i], 0x8000009Du);
    return p != 0;
}

/* intuition OpenWindowTagList/OpenWindowTags: 0 when the window fits (the usual path opens it) */
static int scaled_open(qrx_mos_t *m, const char *name, uint32_t *r)
{
    uint32_t TW = 0x80000063u, tags = !strcmp(name, "OpenWindowTags") ? qrx_os4_varargs(m) : ARG(2), nw = ARG(1);
    uint32_t scr = 0, a[6] = { 0, 0, 0, 0, 0, 0 }, t, p, iwp = 0, ihp = 0, wp = 0, hp = 0, g = 0, win = 0;
    uint32_t oiw = 0, oih = 0, ow = 0, oh = 0, locked = 0;
    int iw = -1, ih = -1, wo = -1, ho = -1, sw, sh, bar, availw, availh, vw, vh, nwv, nhv, i;
    scaledwin_t *slot = NULL;
    if (nw || !tags)
        return 0;
    for (t = tags; g++ < 128; t += 8) {          /* the size tags and the screen */
        uint32_t tg = RD32(t), v = RD32(t + 4);
        if (tg == 0) break;
        if (tg == 2) { t = v - 8; continue; }    /* TAG_MORE */
        if (tg == TW + 0x13) { iw = (int)v; iwp = t + 4; }
        else if (tg == TW + 0x14) { ih = (int)v; ihp = t + 4; }
        else if (tg == TW + 3) { wo = (int)v; wp = t + 4; }
        else if (tg == TW + 4) { ho = (int)v; hp = t + 4; }
        else if (tg == TW + 0x0D || tg == TW + 0x16) scr = v;   /* WA_CustomScreen, WA_PubScreen */
    }
    if (!scr && qrx_os4_intuition_call(m, NULL, "LockPubScreen", -510, a, &scr) && scr)
        locked = scr;
    if (!scr)
        return 0;
    sw = (int)(int16_t)RD16(scr + 12);
    sh = (int)(int16_t)RD16(scr + 14);
    bar = qrx_mos_rd8(m, scr + 30);
    if (locked) {
        a[0] = 0; a[1] = locked;
        qrx_os4_intuition_call(m, NULL, "UnlockPubScreen", -516, a, &t);
    }
    /* the inner area a window can have there: borders 4 left and right, a title bar a little higher
     * than the screen's, 4 below it */
    availw = sw - 8;
    availh = sh - (bar + 1) - (bar + 1) - 4;
    vw = iw >= 0 ? iw : wo >= 0 ? wo - 8 : -1;
    vh = ih >= 0 ? ih : ho >= 0 ? ho - (bar + 1) - 4 : -1;
    if (vw <= 0 || vh <= 0 || availw <= 0 || availh <= 0 || (vw <= availw && vh <= availh))
        return 0;
    for (i = 0; i < 8 && !slot; i++)
        if (!scaled[i].win)
            slot = &scaled[i];
    if (!slot)
        return 0;
    if ((int64_t)vw * availh > (int64_t)vh * availw) { nwv = availw; nhv = (int)((int64_t)vh * availw / vw); }
    else { nhv = availh; nwv = (int)((int64_t)vw * availh / vh); }
    if (nwv < 1) nwv = 1;
    if (nhv < 1) nhv = 1;
    /* the tags with the size that fits, for the time of the call */
    if (iwp) { oiw = RD32(iwp); WR32(iwp, (uint32_t)nwv); }
    if (ihp) { oih = RD32(ihp); WR32(ihp, (uint32_t)nhv); }
    if (wp) { ow = RD32(wp); WR32(wp, (uint32_t)(wo - vw + nwv)); }
    if (hp) { oh = RD32(hp); WR32(hp, (uint32_t)(ho - vh + nhv)); }
    a[0] = 0; a[1] = tags;
    p = qrx_os4_intuition_call(m, NULL, "OpenWindowTagList", -606, a, &win);
    if (iwp) WR32(iwp, oiw);
    if (ihp) WR32(ihp, oih);
    if (wp) WR32(wp, ow);
    if (hp) WR32(hp, oh);
    if (!p)
        return 0;
    *r = win;
    if (win) {
        slot->win = win;
        slot->rp = RD32(win + 50);
        slot->bl = qrx_mos_rd8(m, win + 54);
        slot->bt = qrx_mos_rd8(m, win + 55);
        slot->rw = (int)(int16_t)RD16(win + 8) - slot->bl - qrx_mos_rd8(m, win + 56);
        slot->rh = (int)(int16_t)RD16(win + 10) - slot->bt - qrx_mos_rd8(m, win + 57);
        slot->vw = vw;
        slot->vh = vh;
        if (slot->rw <= 0 || slot->rh <= 0)
            slot->win = 0;
        else {
            /* the program's struct Window: the size it asked for (Width 8, Height 10, GZZWidth 112,
             * GZZHeight 114); AROS' own window keeps the real one */
            WR16(win + 8, RD16(win + 8) - slot->rw + vw);
            WR16(win + 10, RD16(win + 10) - slot->rh + vh);
            WR16(win + 112, vw);
            WR16(win + 114, vh);
            qrx_mos_mouse_map = scaled_mouse;
            qrx_mos_size_map = scaled_wsize;
        }
        qrx_mos_log(m, "intuition: the window of %dx%d does not fit on the %dx%d screen: shown scaled to %dx%d",
                    vw, vh, sw, sh, slot->rw, slot->rh);
    }
    return 1;
}

/* graphics 4.1 BltBitMapTagList(tags): BLITA_* (TAG_USER + 1..20); the source as ARGB (a
 * bitmap, RastPort or a chunky/RGB24/ARGB32 buffer), mixed by its alpha with BLITA_UseSrcAlpha,
 * into a bitmap, RastPort or ARGB32 buffer */
static int g_blttaglist(qrx_mos_t *m, uint32_t *r)
{
    uint32_t tags = ARG(1), TU = 0x80000000u;
    int32_t sx = (int32_t)qrx_os4_tag_value(m, tags, TU + 1, 0), sy = (int32_t)qrx_os4_tag_value(m, tags, TU + 2, 0);
    int32_t dx = (int32_t)qrx_os4_tag_value(m, tags, TU + 3, 0), dy = (int32_t)qrx_os4_tag_value(m, tags, TU + 4, 0);
    uint32_t w = qrx_os4_tag_value(m, tags, TU + 5, 0), h = qrx_os4_tag_value(m, tags, TU + 6, 0);
    uint32_t src = qrx_os4_tag_value(m, tags, TU + 7, 0), dst = qrx_os4_tag_value(m, tags, TU + 8, 0);
    uint32_t sbpr = qrx_os4_tag_value(m, tags, TU + 13, 0), stype = qrx_os4_tag_value(m, tags, TU + 14, 0);
    uint32_t dbpr = qrx_os4_tag_value(m, tags, TU + 15, 0), dtype = qrx_os4_tag_value(m, tags, TU + 16, 0);
    int alpha = qrx_os4_tag_value(m, tags, TU + 17, 0) != 0;
    uint32_t t = 0, i, x, y;
    *r = 0;
    if (getenv("QRX_OS4_GFXDEBUG"))
        fprintf(stderr, "[gfx] BltBitMapTagList %08x type %u (%d,%d) -> %08x type %u (%d,%d) %ux%u alpha %d soft %d/%d\n",
                src, stype, sx, sy, dst, dtype, dx, dy, w, h, alpha, soft(src) != NULL, soft(dst) != NULL);
    if (!tags || !src || !dst || !w || !h || w > 8192 || h > 8192 || sx < 0 || sy < 0)
        return 1;
    if (stype == 0) {                                   /* BLITT_BITMAP */
        softbm_t *b = soft(src);
        if (!b)
            return 0;                                   /* a system bitmap: the classic path */
        t = to_argb(m, b->mem, b->bpr, b->fmt, (uint32_t)sx, (uint32_t)sy, w, h);
    } else if (stype == 1) {                            /* BLITT_RASTPORT */
        if ((t = qrx_mos_alloc(m, w * h * 4u, 0)) != 0)
            rp_to_argb(m, src, sx, sy, t, w * 4u, w, h);
    } else if (stype == 6) {                            /* BLITT_ARGB32 */
        t = to_argb(m, src, sbpr ? sbpr : w * 4u, RGBFB_A8R8G8B8, (uint32_t)sx, (uint32_t)sy, w, h);
    } else if (stype == 5) {                            /* BLITT_RGB24 */
        t = to_argb(m, src, sbpr ? sbpr : w * 3u, RGBFB_R8G8B8, (uint32_t)sx, (uint32_t)sy, w, h);
        alpha = 0;
    } else if (stype == 4) {                            /* BLITT_CHUNKY: grey */
        if ((t = qrx_mos_alloc(m, w * h * 4u, 0)) != 0)
            for (y = 0; y < h; y++)
                for (x = 0; x < w; x++)
                    WR32(t + (y * w + x) * 4u, 0xFF000000u | qrx_mos_rd8(m, src + (sy + y) * (sbpr ? sbpr : w) + sx + x) * 0x010101u);
        alpha = 0;
    } else {
        return 1;
    }
    if (!t)
        return 1;
    if (alpha) {                                        /* over what is there */
        uint32_t d = qrx_mos_alloc(m, w * h * 4u, 0);
        if (d) {
            if (dtype == 1)
                rp_to_argb(m, dst, dx, dy, d, w * 4u, w, h);
            else if (dtype == 0 && soft(dst)) {
                softbm_t *b = soft(dst);
                for (y = 0; y < h; y++)
                    for (x = 0; x < w; x++) {
                        int32_t tx = dx + (int32_t)x, ty = dy + (int32_t)y;
                        WR32(d + (y * w + x) * 4u, tx >= 0 && ty >= 0 && (uint32_t)tx < b->w && (uint32_t)ty < b->h ?
                             get_px(m->mem + b->mem + (uint32_t)ty * b->bpr + (uint32_t)tx * fmt_bpp(b->fmt), b->fmt) : 0);
                    }
            } else if (dtype == 6)
                for (y = 0; y < h; y++)
                    memcpy(m->mem + d + y * w * 4u, m->mem + dst + (dy + y) * (dbpr ? dbpr : w * 4u) + dx * 4u, w * 4u);
            for (i = 0; i < w * h; i++) {
                uint32_t sp = RD32(t + 4u * i), dp = RD32(d + 4u * i), a = sp >> 24, c, o = 0xFF000000u;
                for (c = 0; c < 24; c += 8)
                    o |= ((((sp >> c) & 0xFF) * a + ((dp >> c) & 0xFF) * (255u - a)) / 255u) << c;
                WR32(t + 4u * i, o);
            }
            qrx_mos_dealloc(m, d);
        }
    }
    if (dtype == 1 && scaled_by_rp(dst)) {
        scaled_blit(m, scaled_by_rp(dst), t, dx, dy, w, h);
    } else if (dtype == 1) {
        argb_to_rp(m, t, w * 4u, 0, 0, dst, dx, dy, w, h);
    } else if (dtype == 6) {
        for (y = 0; y < h; y++)
            memcpy(m->mem + dst + (dy + y) * (dbpr ? dbpr : w * 4u) + dx * 4u, m->mem + t + y * w * 4u, w * 4u);
    } else if (dtype == 0 && soft(dst)) {
        softbm_t *b = soft(dst);
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++) {
                int32_t tx = dx + (int32_t)x, ty = dy + (int32_t)y;
                if (tx >= 0 && ty >= 0 && (uint32_t)tx < b->w && (uint32_t)ty < b->h)
                    put_px(m->mem + b->mem + (uint32_t)ty * b->bpr + (uint32_t)tx * fmt_bpp(b->fmt), b->fmt,
                           RD32(t + (y * w + x) * 4u));
            }
    }
    qrx_mos_dealloc(m, t);
    *r = 1;
    return 1;
}

/* one pixel of a composite: c (ARGB) onto dp by op (COMPOSITE_Clear 0, Src 1, Src_Over_Dest 3;
 * the others as Src), with SrcAlpha (16.16) and COMPFLAG_SrcAlphaOverride */
static void comp_px(uint8_t *dp, uint32_t dfmt, uint32_t op, uint32_t c, uint32_t flags, uint32_t salpha)
{
    uint32_t a;
    if (op == 0) {
        put_px(dp, dfmt, 0);
        return;
    }
    a = (flags & 1u) ? 255u : c >> 24;
    if (salpha < 0x10000u)
        a = a * (salpha >> 8) >> 8;
    if (op == 1 && salpha >= 0x10000u && !(flags & 1u)) {     /* Src */
        put_px(dp, dfmt, c);
    } else if (op == 1 || op == 3) {                           /* Src_Over_Dest */
        uint32_t o = get_px(dp, dfmt), na = 255u - a, oa = o >> 24;
        uint32_t rr = (((c >> 16) & 255u) * a + ((o >> 16) & 255u) * na) / 255u;
        uint32_t gg = (((c >> 8) & 255u) * a + ((o >> 8) & 255u) * na) / 255u;
        uint32_t bb = ((c & 255u) * a + (o & 255u) * na) / 255u;
        uint32_t aa = a + oa * na / 255u;
        put_px(dp, dfmt, aa << 24 | rr << 16 | gg << 8 | bb);
    } else {
        put_px(dp, dfmt, c);
    }
}

static float rd_float(qrx_mos_t *m, uint32_t a)
{
    uint32_t v = RD32(a);
    float f;
    memcpy(&f, &v, sizeof(f));
    return f;
}

/* ARGB times ARGB, per component (COMPFLAG_Color1Modulate) */
static uint32_t modulate(uint32_t c, uint32_t k)
{
    uint32_t o = 0, sh;
    for (sh = 0; sh < 32; sh += 8)
        o |= ((((c >> sh) & 255u) * ((k >> sh) & 255u) + 127u) / 255u) << sh;
    return o;
}

static int g_composite(qrx_mos_t *m, uint32_t *r)
{
    uint32_t op = ARG(1), tags = ARG(4), g = 0;
    softbm_t *s = soft(ARG(2)), *d = soft(ARG(3));
    uint32_t sx = 0, sy = 0, sw = 0, sh = 0, flags = 0, salpha = 0x10000u, x, y;
    uint32_t scx = 0x10000u, scy = 0x10000u, va = 0, ia = 0, vf = 0, ntri = 0, col0 = 0xFFFFFFFFu, col1 = 0xFFFFFFFFu;
    int32_t dx = 0, dy = 0, dw = -1, dh = -1, ox = 0, oy = 0, fw, fh, cx0, cy0, cx1, cy1;
    if (!d || (!s && op != 0)) {
        *r = 1;                         /* COMPERR_Incompatible */
        return 1;
    }
    while (tags && g++ < 128) {
        uint32_t t = RD32(tags), v = RD32(tags + 4);
        if (t == 0)
            break;
        if (t == 2) { tags = v; continue; }
        switch (t) {
        case 0x80000000u: sx = v; break;
        case 0x80000001u: sy = v; break;
        case 0x80000002u: sw = v; break;
        case 0x80000003u: sh = v; break;
        case 0x80000004u: dx = (int32_t)v; break;
        case 0x80000005u: dy = (int32_t)v; break;
        case 0x80000006u: dw = (int32_t)v; break;
        case 0x80000007u: dh = (int32_t)v; break;
        case 0x80000008u: salpha = v; break;
        case 0x8000000Au: scx = v; break;
        case 0x8000000Bu: scy = v; break;
        case 0x80000012u: flags = v; break;
        case 0x80000014u: ox = (int32_t)v; break;
        case 0x80000015u: oy = (int32_t)v; break;
        case 0x8000001Eu: va = v; break;            /* VertexArray */
        case 0x8000001Fu: ia = v; break;            /* IndexArray */
        case 0x80000020u: vf = v; break;            /* VertexFormat */
        case 0x80000021u: ntri = v; break;          /* NumTriangles */
        case 0x80000028u: col0 = v; break;          /* Color0 */
        case 0x80000029u: col1 = v; break;          /* Color1 */
        default: break;
        }
        tags += 8;
    }
    if (s) {
        if (!sw || sx + sw > s->w) sw = sx < s->w ? s->w - sx : 0;
        if (!sh || sy + sh > s->h) sh = sy < s->h ? s->h - sy : 0;
    }
    /* DestX/Y/Width/Height only clip on the destination (none or 0: all of it) */
    cx0 = dx < 0 ? 0 : dx; cy0 = dy < 0 ? 0 : dy;
    cx1 = dw > 0 ? dx + dw : (int32_t)d->w;
    cy1 = dh > 0 ? dy + dh : (int32_t)d->h;
    if (cx1 > (int32_t)d->w) cx1 = (int32_t)d->w;
    if (cy1 > (int32_t)d->h) cy1 = (int32_t)d->h;
    if (va && ntri) {
        /* VERTEX ARRAY MODE (SDL's compositing renderer draws every texture so): triangles of
         * x,y on the destination with s,t,w on the source (STW0), three vertices each or by a
         * uint16 index array; nearest pixel, s/w and t/w (perspective) */
        uint32_t vsz = 8u + ((vf & 2u) ? 12u : 0u) + ((vf & 4u) ? 12u : 0u), tri;
        int tex = (vf & 2u) && s;
        if (getenv("QRX_OS4_GFXDEBUG"))
            fprintf(stderr, "[gfx] Composite op %u %08x -> %08x: %u triangles (format %u) clip (%d,%d)-(%d,%d) flags %08x\n",
                    op, ARG(2), ARG(3), ntri, vf, cx0, cy0, cx1, cy1, flags);
        if (ntri > 65536u || !qrx_mos_valid(m, va, vsz * 3u))
            ntri = 0;
        for (tri = 0; tri < ntri; tri++) {
            float vx[3], vy[3], vs[3], vt[3], vw[3], area;
            int32_t bx0, by0, bx1, by1, X, Y;
            int k, ok = 1;
            for (k = 0; k < 3; k++) {
                uint32_t idx = ia ? qrx_mos_rd16(m, ia + (tri * 3u + (uint32_t)k) * 2u) : tri * 3u + (uint32_t)k;
                uint32_t p = va + idx * vsz;
                if (!qrx_mos_valid(m, p, vsz)) { ok = 0; break; }
                vx[k] = rd_float(m, p);
                vy[k] = rd_float(m, p + 4);
                vs[k] = tex ? rd_float(m, p + 8) : 0.0f;
                vt[k] = tex ? rd_float(m, p + 12) : 0.0f;
                vw[k] = tex ? rd_float(m, p + 16) : 1.0f;
                if (vw[k] == 0.0f) vw[k] = 1.0f;
            }
            if (!ok)
                break;
            area = (vx[1] - vx[0]) * (vy[2] - vy[0]) - (vx[2] - vx[0]) * (vy[1] - vy[0]);
            if (area == 0.0f || area != area)
                continue;
            {
                float fx0 = vx[0], fy0 = vy[0], fx1 = vx[0], fy1 = vy[0];
                for (k = 1; k < 3; k++) {
                    if (vx[k] < fx0) fx0 = vx[k];
                    if (vx[k] > fx1) fx1 = vx[k];
                    if (vy[k] < fy0) fy0 = vy[k];
                    if (vy[k] > fy1) fy1 = vy[k];
                }
                if (fx1 < (float)cx0 || fy1 < (float)cy0 || fx0 > (float)cx1 || fy0 > (float)cy1)
                    continue;
                bx0 = fx0 < (float)cx0 ? cx0 : (int32_t)fx0;
                by0 = fy0 < (float)cy0 ? cy0 : (int32_t)fy0;
                bx1 = fx1 >= (float)cx1 ? cx1 - 1 : (int32_t)fx1;
                by1 = fy1 >= (float)cy1 ? cy1 - 1 : (int32_t)fy1;
            }
            for (Y = by0; Y <= by1; Y++) {
                uint8_t *drow = m->mem + d->mem + (uint32_t)Y * d->bpr;
                float py = (float)Y + 0.5f;
                for (X = bx0; X <= bx1; X++) {
                    float px = (float)X + 0.5f, b0, b1, b2;
                    uint32_t c;
                    /* barycentric; a pixel on an edge goes to one of the two triangles (its
                     * centre exactly on the diagonal of a quad: the first one, b >= 0 there) */
                    b0 = ((vx[1] - px) * (vy[2] - py) - (vx[2] - px) * (vy[1] - py)) / area;
                    b1 = ((vx[2] - px) * (vy[0] - py) - (vx[0] - px) * (vy[2] - py)) / area;
                    b2 = 1.0f - b0 - b1;
                    if (b0 < 0.0f || b1 < 0.0f || b2 < 0.0f)
                        continue;
                    if (b0 == 0.0f || b1 == 0.0f || b2 == 0.0f) {
                        /* (shared edge: only the triangle whose edge is a left or top one) */
                        if ((b0 == 0.0f && !(vy[1] < vy[2] || (vy[1] == vy[2] && vx[2] < vx[1]))) ||
                            (b1 == 0.0f && !(vy[2] < vy[0] || (vy[2] == vy[0] && vx[0] < vx[2]))) ||
                            (b2 == 0.0f && !(vy[0] < vy[1] || (vy[0] == vy[1] && vx[1] < vx[0]))))
                            if (area > 0.0f)
                                continue;
                    }
                    if (tex) {
                        float iw = b0 / vw[0] + b1 / vw[1] + b2 / vw[2];
                        float fs = (b0 * vs[0] / vw[0] + b1 * vs[1] / vw[1] + b2 * vs[2] / vw[2]) / iw;
                        float ft = (b0 * vt[0] / vw[0] + b1 * vt[1] / vw[1] + b2 * vt[2] / vw[2]) / iw;
                        int32_t S = (int32_t)fs, T = (int32_t)ft;
                        if (fs < 0.0f) S = 0;
                        if (ft < 0.0f) T = 0;
                        if (S >= (int32_t)s->w) S = (int32_t)s->w - 1;
                        if (T >= (int32_t)s->h) T = (int32_t)s->h - 1;
                        c = get_px(m->mem + s->mem + (uint32_t)T * s->bpr + (uint32_t)S * fmt_bpp(s->fmt), s->fmt);
                    } else {
                        c = col0;
                    }
                    if (flags & 0x100u)                 /* Color1Modulate */
                        c = modulate(c, col1);
                    comp_px(drow + (uint32_t)X * fmt_bpp(d->fmt), d->fmt, op, c, flags, salpha);
                }
            }
        }
        *r = 0;
        return 1;
    }
    /* the rectangle: the source rectangle scaled by ScaleX/Y (16.16) lands at OffsetX/Y (0,0 by
     * default), clipped as above. Read before as "DestX/Y place, DestWidth/Height the scaled
     * size", which was right only while the clip was the quad SDL drew by triangles. */
    if (!scx) scx = 0x10000u;
    if (!scy) scy = 0x10000u;
    fw = s ? (int32_t)(((uint64_t)sw * scx + 0x8000u) >> 16) : (int32_t)d->w;
    fh = s ? (int32_t)(((uint64_t)sh * scy + 0x8000u) >> 16) : (int32_t)d->h;
    if (!s) { ox = 0; oy = 0; }
    if (getenv("QRX_OS4_GFXDEBUG"))
        fprintf(stderr, "[gfx] Composite op %u %08x (%u,%u %ux%u) -> %08x at (%d,%d %dx%d) clip (%d,%d)-(%d,%d) alpha %08x flags %08x\n",
                op, ARG(2), sx, sy, sw, sh, ARG(3), ox, oy, fw, fh, cx0, cy0, cx1, cy1, salpha, flags);
    if (fw <= 0 || fh <= 0 || (s && (!sw || !sh))) {
        *r = 0;
        return 1;
    }
    for (y = 0; y < (uint32_t)fh; y++) {
        int32_t ty = oy + (int32_t)y;
        uint8_t *drow;
        if (ty < cy0 || ty >= cy1)
            continue;
        drow = m->mem + d->mem + (uint32_t)ty * d->bpr;
        for (x = 0; x < (uint32_t)fw; x++) {
            int32_t tx = ox + (int32_t)x;
            uint32_t c = 0;
            if (tx < cx0 || tx >= cx1)
                continue;
            if (s) {
                c = get_px(m->mem + s->mem + (sy + (uint32_t)((uint64_t)y * sh / (uint32_t)fh)) * s->bpr +
                           (sx + (uint32_t)((uint64_t)x * sw / (uint32_t)fw)) * fmt_bpp(s->fmt), s->fmt);
                if (flags & 0x100u)
                    c = modulate(c, col1);
            }
            comp_px(drow + (uint32_t)tx * fmt_bpp(d->fmt), d->fmt, op, c, flags, salpha);
        }
    }
    *r = 0;                             /* COMPERR_Success */
    return 1;
}

/* intuition 4.1 GetScreenAttr(screen, attr, data, size) and GetScreenAttrsA(screen, tags): from the
 * struct Screen (LeftEdge 8, TopEdge 10, Width 12, Height 14, Title 22, Font 40, ViewPort 44,
 * RastPort 84 with its BitMap); SDL and ptc programs ask for SA_DisplayID and SA_Depth */
static uint32_t screen_attr(qrx_mos_t *m, uint32_t sc, uint32_t t, int *known)
{
    uint32_t bm = qrx_mos_valid(m, sc, 200) ? RD32(sc + 84 + 4) : 0;
    softbm_t *b = bm ? soft(bm) : NULL;
    *known = 1;
    switch (t) {
    case 0x80000021u: return (uint32_t)(int32_t)(int16_t)RD16(sc + 8);      /* SA_Left */
    case 0x80000022u: return (uint32_t)(int32_t)(int16_t)RD16(sc + 10);     /* SA_Top */
    case 0x80000023u: return RD16(sc + 12);                                 /* SA_Width */
    case 0x80000024u: return RD16(sc + 14);                                 /* SA_Height */
    case 0x80000025u:                                                       /* SA_Depth */
        return b ? b->depth : bm && qrx_mos_valid(m, bm, 8) && qrx_mos_rd8(m, bm + 5) ? qrx_mos_rd8(m, bm + 5) : 32u;
    case 0x80000028u: return RD32(sc + 22);                                 /* SA_Title */
    case 0x8000002Bu: return RD32(sc + 40);                                 /* SA_Font */
    case 0x8000002Eu: return bm;                                            /* SA_BitMap */
    case 0x80000032u: {                                                     /* SA_DisplayID */
        uint32_t d[8] = { 0 }, a[6] = { 0 }, id;
        a[0] = sc + 44;
        id = b ? 0xFFFFFFFFu : qrx_os4_mos_call(m, "graphics.library", -792, d, a);   /* GetVPModeID */
        return id == 0xFFFFFFFFu || id == 0 ? 0x50001000u : id;
    }
    default:
        *known = 0;
        return 0;
    }
}

static int get_screen_attrs(qrx_mos_t *m, const char *name, uint32_t *r)
{
    uint32_t sc = ARG(1), g = 0, n = 0;
    int known;
    if (!strcmp(name, "GetScreenAttr")) {
        uint32_t v = screen_attr(m, sc, ARG(2), &known), p = ARG(3), size = ARG(4);
        *r = 0;
        if (!sc || !known)
            return 1;
        if (p && size >= 4) WR32(p, v);
        else if (p && size == 2) WR16(p, (uint16_t)v);
        else if (p && size == 1) qrx_mos_wr8(m, p, (uint8_t)v);
        *r = size ? size : 4;
        return 1;
    }
    {
        uint32_t tags = !strcmp(name, "GetScreenAttrs") ? qrx_os4_varargs(m) : ARG(2);
        while (sc && tags && g++ < 128) {
            uint32_t t = RD32(tags), p = RD32(tags + 4), v;
            if (t == 0)
                break;
            if (t == 2) { tags = p; continue; }
            if (t != 1 && t != 3 && t != 4) {
                v = screen_attr(m, sc, t, &known);
                if (known && p) { WR32(p, v); n++; }
            }
            tags += 8;
        }
    }
    *r = n;
    return 1;
}

void qrx_os4_argb_to_rp(qrx_mos_t *m, uint32_t argb, uint32_t mod, uint32_t rp, int32_t dx, int32_t dy,
                        uint32_t w, uint32_t h)
{
    argb_to_rp(m, argb, mod, 0, 0, rp, dx, dy, w, h);
}

/* An intuition function for QRXOS4's own classes, with the program's arguments (args): the
 * headless display's when it runs (host), else QRXMorphOS' (the AROS one in QRX OS One 64). */
int qrx_os4_intuition_call(qrx_mos_t *m, qrx_os4_t *o, const char *name, int32_t lvo, const uint32_t args[6],
                           uint32_t *r)
{
    static const struct { const char *n; uint8_t reg[6]; } regs[] = {
        { "OpenWindowTagList", { 8, 9, 255 } },      /* a0 newwin, a1 tags */
        { "CloseWindow", { 8, 255 } },
        { "LockPubScreen", { 8, 255 } },
        { "UnlockPubScreen", { 8, 9, 255 } },
        { "ModifyIDCMP", { 8, 0, 255 } },
        { "SetWindowTitles", { 8, 9, 10, 255 } },
        { "SetMenuStrip", { 8, 9, 255 } },
        { "ClearMenuStrip", { 8, 255 } },
        { "ActivateWindow", { 8, 255 } },
        { "WindowToFront", { 8, 255 } },
    };
    uint32_t save[6], i, k, d[8], a[6];
    int done;
    for (i = 0; i < 6; i++) {
        save[i] = m->ppc.cpu.gpr[4 + i];
        m->ppc.cpu.gpr[4 + i] = args[i];
    }
    done = 0;
#ifndef __AROS__
    if (!hl_file)
        hl_file = getenv("QRX_OS4_HEADLESS") ? getenv("QRX_OS4_HEADLESS") : "";
    if (hl_file[0])
        done = headless(m, name, r);
#endif
    for (i = 0; i < 6; i++)
        m->ppc.cpu.gpr[4 + i] = save[i];
    if (done)
        return 1;
    for (k = 0; k < sizeof(regs) / sizeof(regs[0]); k++)
        if (!strcmp(regs[k].n, name))
            break;
    if (k == sizeof(regs) / sizeof(regs[0]))
        return 0;
    for (i = 0; i < 8; i++)
        d[i] = 0xFFFFFFFFu;
    for (i = 0; i < 6; i++)
        a[i] = 0xFFFFFFFFu;
    for (i = 0; i < 6 && regs[k].reg[i] != 255; i++) {
        if (regs[k].reg[i] < 8)
            qrx_mos_setreg(m, QRX_MOS_EH_D(regs[k].reg[i]), args[i]);
        else
            qrx_mos_setreg(m, QRX_MOS_EH_A(regs[k].reg[i] - 8), args[i]);
    }
    (void)o;
    *r = mos_call(m, "intuition.library", lvo, d, a);
    return 1;
}

/* ARGB pen colours (RPTAG_APenColor / BPenColor) of RastPorts on QRXOS4's bitmaps, by RastPort */
static struct { uint32_t rp, c[2]; } rp_colors[32];

static void rp_color_set(uint32_t rp, int which, uint32_t c)
{
    unsigned i, f = 32;
    for (i = 0; i < 32; i++) {
        if (rp_colors[i].rp == rp) {
            rp_colors[i].c[which] = c;
            return;
        }
        if (!rp_colors[i].rp && f == 32)
            f = i;
    }
    if (c && f < 32) {
        rp_colors[f].rp = rp;
        rp_colors[f].c[0] = rp_colors[f].c[1] = 0;
        rp_colors[f].c[which] = c;
    }
}

/* the colour of the RastPort's APen (0) or BPen (1): its ARGB colour, else the pen through the
 * Workbench palette */
static uint32_t rp_color(qrx_mos_t *m, uint32_t rp, int which)
{
    static const uint32_t wb[4] = { 0xFFAAAAAAu, 0xFF000000u, 0xFFFFFFFFu, 0xFF6688BBu };
    unsigned i;
    uint8_t pen;
    for (i = 0; i < 32; i++)
        if (rp_colors[i].rp == rp && rp_colors[i].c[which])
            return rp_colors[i].c[which];
    pen = qrx_mos_rd8(m, rp + (which ? 26u : 25u));
    return pen < 4 ? wb[pen] : 0xFF808080u;
}

int qrx_os4_gfx_method(qrx_mos_t *m, qrx_os4_t *o, const char *lib, const char *name, uint32_t *r)
{
    (void)o;
    if (!strcmp(lib, "Picasso96API"))
        return p96(m, name, r);
    if (!strcmp(lib, "timezone") && (!strcmp(name, "GetTimezoneAttrsA") || !strcmp(name, "GetTimezoneAttrs"))) {
        /* (unused, tags): UTC, no daylight saving time */
        static uint32_t utc, rfc;
        uint32_t tags = !strcmp(name, "GetTimezoneAttrs") ? qrx_os4_varargs(m) : ARG(2), g = 0, n = 0;
        if (!utc) {
            utc = qrx_mos_perm_str(m, "UTC");
            rfc = qrx_mos_perm_str(m, "+0000");
        }
        while (tags && g++ < 64) {
            uint32_t t = RD32(tags), p = RD32(tags + 4);
            if (t == 0)
                break;
            if (t == 2) { tags = p; continue; }
            if (p && (t & 0x80000000u)) {
                uint32_t k = t - 0x80000000u;
                WR32(p, k == 1 || k == 10 || k == 18 ? utc : k == 13 ? rfc : 0);
                n++;
            }
            tags += 8;
        }
        *r = n;
        return 1;
    }
    if (!strcmp(lib, "datatypes"))
        return datatypes(m, o, name, r);
    if (!strcmp(lib, "layers")) {
        /* a layer on a bitmap of QRXOS4's own (AllocBitMap here): the system's layers.library does
         * not know such a bitmap (Aveterna's canvas: CreateUpfrontLayer gave NULL, "not enough
         * memory"). Here a struct Layer { front, back, ClipRect, rp at 12, bounds at 16 } and its
         * RastPort on that bitmap; drawing into it is the soft bitmap's (rp_to_argb...) */
        static uint32_t own_layers[32];
        if ((!strcmp(name, "CreateUpfrontLayer") || !strcmp(name, "CreateBehindLayer") ||
             !strcmp(name, "CreateUpfrontHookLayer") || !strcmp(name, "CreateBehindHookLayer")) &&
            soft(ARG(2))) {
            uint32_t layer = qrx_mos_alloc(m, 0xC0, MEMF_CLEAR), rp = qrx_mos_alloc(m, 0x68, MEMF_CLEAR), k;
            *r = 0;
            if (!layer || !rp) {
                if (layer) qrx_mos_dealloc(m, layer);
                if (rp) qrx_mos_dealloc(m, rp);
                return 1;
            }
            WR32(layer + 12, rp);
            WR16(layer + 16, (uint16_t)ARG(3));          /* bounds: MinX MinY MaxX MaxY */
            WR16(layer + 18, (uint16_t)ARG(4));
            WR16(layer + 20, (uint16_t)ARG(5));
            WR16(layer + 22, (uint16_t)ARG(6));
            WR16(layer + 30, (uint16_t)ARG(7));          /* Flags */
            /* InitRastPort's values; the layer at 0,0 draws in bitmap coordinates as the soft
             * bitmap's routines do */
            WR32(rp + 0, ARG(3) || ARG(4) ? layer : 0);
            WR32(rp + 4, ARG(2));
            qrx_mos_wr8(m, rp + 24, 0xFF);               /* Mask */
            qrx_mos_wr8(m, rp + 25, 0xFF);               /* FgPen */
            qrx_mos_wr8(m, rp + 27, 0xFF);               /* AOlPen */
            qrx_mos_wr8(m, rp + 28, 1);                  /* DrawMode JAM2 */
            WR16(rp + 34, 0xFFFF);                       /* LinePtrn */
            for (k = 0; k < 32 && own_layers[k]; k++)
                ;
            if (k < 32)
                own_layers[k] = layer;
            *r = layer;
            return 1;
        }
        if (!strcmp(name, "DeleteLayer")) {
            /* (dummy, layer) */
            unsigned k;
            for (k = 0; k < 32; k++)
                if (own_layers[k] && own_layers[k] == ARG(2)) {
                    qrx_mos_dealloc(m, RD32(ARG(2) + 12));
                    qrx_mos_dealloc(m, ARG(2));
                    own_layers[k] = 0;
                    *r = 1;
                    return 1;
                }
        }
        if (!strcmp(name, "DoHookClipRects")) {
            /* (hook, rp, rect): the hook is PowerPC code, so it is called here and not from the
             * system's layers.library; once for the rectangle (layer-relative, the whole layer
             * without one), with a copy of the RastPort without its Layer and the message
             * { Layer, Bounds in bitmap coordinates, OffsetX, OffsetY (layer-relative) } */
            uint32_t hook = ARG(1), rp = ARG(2), rect = ARG(3), layer = rp ? RD32(rp) : 0, bm, msg, rp2;
            int32_t ox = 0, oy = 0, x0 = 0, y0 = 0, x1, y1;
            softbm_t *b;
            *r = 0;
            if (!hook || !rp)
                return 1;
            bm = RD32(rp + 4);
            b = soft(bm);
            if (layer) {
                int32_t lx0 = (int16_t)RD16(layer + 16), ly0 = (int16_t)RD16(layer + 18);
                x1 = (int16_t)RD16(layer + 20) - lx0;
                y1 = (int16_t)RD16(layer + 22) - ly0;
                if (x1 <= 0 || y1 <= 0)                   /* QRXMorphOS' window layer is a token */
                    x1 = y1 = 0x7FFF;
                else if (!b)                              /* the screen's bitmap: the layer's place on it */
                    ox = lx0, oy = ly0;
            } else {
                x1 = b ? (int32_t)b->w - 1 : 0x7FFF;
                y1 = b ? (int32_t)b->h - 1 : 0x7FFF;
            }
            if (rect) {
                int32_t a = (int16_t)RD16(rect), c = (int16_t)RD16(rect + 2), d = (int16_t)RD16(rect + 4),
                        e = (int16_t)RD16(rect + 6);
                if (a > x0) x0 = a;
                if (c > y0) y0 = c;
                if (d < x1) x1 = d;
                if (e < y1) y1 = e;
            }
            if (x0 > x1 || y0 > y1)
                return 1;
            msg = qrx_mos_alloc(m, 24, MEMF_CLEAR);
            rp2 = qrx_mos_alloc(m, 100, 0);
            if (!msg || !rp2)
                return 1;
            memcpy(m->mem + rp2, m->mem + rp, 100);
            WR32(rp2, 0);
            WR32(msg, layer);
            if (!b) {
                /* a bitmap of the system's (QRX OS One: AROS' window): the hook draws into a
                 * chunky one in guest memory, which then goes to the window (SDL locks the
                 * bitmap and writes into its memory) */
                uint32_t w = (uint32_t)(x1 - x0 + 1), h = (uint32_t)(y1 - y0 + 1), tmp = w <= 4096 && h <= 4096 ?
                         new_bitmap(m, w, h, 32, RGBFB_A8R8G8B8, 1) : 0;
                softbm_t *t = tmp ? soft(tmp) : NULL;
                if (t) {
                    WR32(rp2 + 4, tmp);
                    WR16(msg + 4, 0); WR16(msg + 6, 0);
                    WR16(msg + 8, (uint16_t)(w - 1)); WR16(msg + 10, (uint16_t)(h - 1));
                    WR32(msg + 12, (uint32_t)x0);
                    WR32(msg + 16, (uint32_t)y0);
                    if (getenv("QRX_OS4_GFXDEBUG"))
                        fprintf(stderr, "[gfx] DoHookClipRects into a %ux%u bitmap, to the window at %d,%d\n", w, h,
                                x0, y0);
                    qrx_os4_call_hook(m, hook, rp2, msg);
                    argb_to_rp(m, t->mem, t->bpr, 0, 0, rp, x0, y0, w, h);
                    free_bitmap(m, tmp);
                }
                qrx_mos_dealloc(m, msg);
                qrx_mos_dealloc(m, rp2);
                return 1;
            }
            WR16(msg + 4, (uint16_t)(x0 + ox)); WR16(msg + 6, (uint16_t)(y0 + oy));
            WR16(msg + 8, (uint16_t)(x1 + ox)); WR16(msg + 10, (uint16_t)(y1 + oy));
            WR32(msg + 12, (uint32_t)x0);
            WR32(msg + 16, (uint32_t)y0);
            if (getenv("QRX_OS4_GFXDEBUG"))
                fprintf(stderr, "[gfx] DoHookClipRects hook entry %08x rp %08x bm %08x rect %d,%d-%d,%d offset %d,%d\n",
                        RD32(hook + 8), rp, bm, x0 + ox, y0 + oy, x1 + ox, y1 + oy, x0, y0);
            qrx_os4_call_hook(m, hook, rp2, msg);
            if (getenv("QRX_OS4_GFXDEBUG") && b) {
                uint32_t yy, xx, first = 0xFFFFFFFFu, last = 0, cnt = 0;
                for (yy = 0; yy < b->h; yy++)
                    for (xx = 0; xx < b->w; xx++)
                        if (get_px(m->mem + b->mem + yy * b->bpr + xx * fmt_bpp(b->fmt), b->fmt) & 0xFFFFFFu) {
                            if (first == 0xFFFFFFFFu) first = yy;
                            last = yy;
                            cnt++;
                        }
                fprintf(stderr, "[gfx] after the hook: %u coloured pixels, rows %d..%u\n", cnt, (int)first, last);
#ifndef __AROS__
                if (getenv("QRX_OS4_HEADLESS_SERIES"))
                    hl_dump();
#endif
            }
            qrx_mos_dealloc(m, msg);
            qrx_mos_dealloc(m, rp2);
            return 1;
        }
#ifndef __AROS__
        if (hl_file && hl_file[0] && (!strcmp(name, "LockLayer") || !strcmp(name, "UnlockLayer") ||
                                      !strcmp(name, "LockLayerInfo") || !strcmp(name, "UnlockLayerInfo") ||
                                      !strcmp(name, "LockLayerRom") || !strcmp(name, "UnlockLayerRom"))) {
            *r = 0;
            return 1;
        }
#endif
        return 0;
    }
    if (!strcmp(lib, "intuition")) {
        if ((!strcmp(name, "OpenWindowTagList") || !strcmp(name, "OpenWindowTags")) &&
            (os4_userport_open(m, name, r) || scaled_open(m, name, r)))
            return 1;
        if (!strcmp(name, "CloseWindow") && scaled_by_win(ARG(1)))
            scaled_by_win(ARG(1))->win = 0;          /* and the usual path closes it */
#ifndef __AROS__
        if (!hl_file)
            hl_file = getenv("QRX_OS4_HEADLESS") ? getenv("QRX_OS4_HEADLESS") : "";
        if (hl_file[0] && headless(m, name, r))
            return 1;
#endif
        if (!strcmp(name, "GetScreenAttr") || !strcmp(name, "GetScreenAttrsA") || !strcmp(name, "GetScreenAttrs"))
            return get_screen_attrs(m, name, r);
        if (!strcmp(name, "GetWindowAttr") || !strcmp(name, "GetWindowAttrs") || !strcmp(name, "GetWindowAttrsA"))
            return get_window_attrs(m, name, r);
        if (!strcmp(name, "HideWindow") || !strcmp(name, "ShowWindow")) {
            /* SDL opens its window hidden and shows it later; QRX's windows stay shown */
            *r = 1;
            return 1;
        }
        if (!strcmp(name, "IDoMethodA") || !strcmp(name, "DoGadgetMethodA"))
            return dt_method(m, ARG(1), !strcmp(name, "IDoMethodA") ? ARG(2) : ARG(4), r);
        if (!strcmp(name, "DisposeObject") && dtpic(ARG(1)))
            return datatypes(m, o, "DisposeDTObject", r);
        if (!strcmp(name, "GetAttr") && dtpic(ARG(2))) {
            *r = dt_get(m, dtpic(ARG(2)), ARG(1), ARG(3));
            return 1;
        }
        return 0;
    }
    if (!strcmp(lib, "cybergraphics")) {
        if ((!strcmp(name, "LockBitMapTagList") || !strcmp(name, "LockBitMapTags")) && soft(ARG(1))) {
            /* (bitmap, tags) on a bitmap of QRXOS4's: its memory is the guest's already, the lock is
             * the bitmap (LBMI_ tags 0x84001001.., cybergraphics.h). Aveterna's render thread locks
             * its canvas this way; the classic call did not know the bitmap and gave 0. */
            softbm_t *b = soft(ARG(1));
            uint32_t tags = !strcmp(name, "LockBitMapTags") ? qrx_os4_varargs(m) : ARG(2), g = 0, pf;
            switch (b->fmt) {
            case RGBFB_CLUT: pf = 0; break;
            case RGBFB_R5G6B5: pf = 5; break;
            case RGBFB_R5G6B5PC: pf = 7; break;
            case RGBFB_R8G8B8: pf = 9; break;
            case RGBFB_B8G8R8: pf = 10; break;
            case RGBFB_B8G8R8A8: pf = 12; break;
            case RGBFB_R8G8B8A8: pf = 13; break;
            default: pf = 11; break;
            }
            while (tags && g++ < 32) {
                uint32_t t = RD32(tags), p = RD32(tags + 4), v;
                if (t == 0)
                    break;
                if (t == 2) { tags = p; continue; }
                tags += 8;
                switch (t) {
                case 0x84001001u: v = b->w; break;                 /* LBMI_WIDTH */
                case 0x84001002u: v = b->h; break;                 /* LBMI_HEIGHT */
                case 0x84001003u: v = b->depth; break;             /* LBMI_DEPTH */
                case 0x84001004u: v = pf; break;                   /* LBMI_PIXFMT */
                case 0x84001005u: v = fmt_bpp(b->fmt); break;      /* LBMI_BYTESPERPIX */
                case 0x84001006u: v = b->bpr; break;               /* LBMI_BYTESPERROW */
                case 0x84001007u: v = b->mem; break;               /* LBMI_BASEADDRESS */
                default: continue;
                }
                if (p)
                    WR32(p, v);
            }
            *r = ARG(1);
            return 1;
        }
        if ((!strcmp(name, "UnLockBitMap") || !strcmp(name, "UnLockBitMapTagList") ||
             !strcmp(name, "UnLockBitMapTags")) && soft(ARG(1))) {
            *r = 0;
            return 1;
        }
        /* the same calls on a Picasso96 bitmap's RastPort; windows' go to QRXMorphOS */
        if (!strcmp(name, "WritePixelArray")) {
            /* (src, srcx, srcy, srcmod, rp, destx, desty, w, h, format) */
            uint32_t rp = ARG(5), f = ARG(10), w = ARG(8) & 0xFFFFu, h = ARG(9) & 0xFFFFu, t, x, y;
            if (!rp || !soft(RD32(rp + 4)))
                return 0;
            *r = 0;
            if (!w || !h)
                return 1;
            t = qrx_mos_alloc(m, w * h * 4u, 0);
            if (!t)
                return 1;
            for (y = 0; y < h; y++)
                for (x = 0; x < w; x++) {
                    uint32_t a = ARG(1) + (ARG(3) + y) * (ARG(4) & 0xFFFFu), c;
                    uint32_t sx = ARG(2) + x;
                    if (f == 0)          /* RECTFMT_RGB */
                        c = 0xFF000000u | (uint32_t)qrx_mos_rd8(m, a + sx * 3u) << 16 |
                            (uint32_t)qrx_mos_rd8(m, a + sx * 3u + 1u) << 8 | qrx_mos_rd8(m, a + sx * 3u + 2u);
                    else if (f == 1) {   /* RGBA */
                        uint32_t v = RD32(a + sx * 4u);
                        c = v >> 8 | v << 24;
                    } else if (f == 2)   /* ARGB */
                        c = RD32(a + sx * 4u);
                    else                 /* LUT8 / GREY8 */
                        c = 0xFF000000u | qrx_mos_rd8(m, a + sx) * 0x010101u;
                    WR32(t + (y * w + x) * 4u, c);
                }
            argb_to_rp(m, t, w * 4u, 0, 0, rp, (int16_t)ARG(6), (int16_t)ARG(7), w, h);
            qrx_mos_dealloc(m, t);
            *r = w * h;
            return 1;
        }
        if (!strcmp(name, "FillPixelArray")) {
            /* (rp, destx, desty, w, h, ARGB) */
            uint32_t rp = ARG(1), w = ARG(4) & 0xFFFFu, h = ARG(5) & 0xFFFFu, t, i;
            if (!rp || !soft(RD32(rp + 4)))
                return 0;
            *r = 0;
            if (!w || !h || (t = qrx_mos_alloc(m, w * h * 4u, 0)) == 0)
                return 1;
            for (i = 0; i < w * h; i++)
                WR32(t + 4u * i, ARG(6) | 0xFF000000u);
            argb_to_rp(m, t, w * 4u, 0, 0, rp, (int16_t)ARG(2), (int16_t)ARG(3), w, h);
            qrx_mos_dealloc(m, t);
            *r = w * h;
            return 1;
        }
        if (!strcmp(name, "WriteRGBPixel") || !strcmp(name, "ReadRGBPixel")) {
            uint32_t rp = ARG(1), t;
            if (!rp || !soft(RD32(rp + 4)))
                return 0;
            *r = 0;
            if ((t = qrx_mos_alloc(m, 4, MEMF_CLEAR)) == 0)
                return 1;
            if (!strcmp(name, "WriteRGBPixel")) {
                WR32(t, ARG(4) | 0xFF000000u);
                argb_to_rp(m, t, 4, 0, 0, rp, (int16_t)ARG(2), (int16_t)ARG(3), 1, 1);
            } else {
                rp_to_argb(m, rp, (int16_t)ARG(2), (int16_t)ARG(3), t, 4, 1, 1);
                *r = RD32(t);
            }
            qrx_mos_dealloc(m, t);
            return 1;
        }
        if (!strcmp(name, "GetCyberMapAttr") && soft(ARG(1))) {
            /* (bitmap, attribute): CYBRMATTR_XMOD 0x80000001 ... */
            /* (cybergraphics.h: XMOD 1, BPPIX 2, DISPADR 3, PIXFMT 4, WIDTH 5, HEIGHT 6, DEPTH 7,
             * ISCYBERGFX 8, ISLINEARMEM 9; they were one off, and ISCYBERGFX said 0: Aveterna found
             * its canvas "not a graphics card bitmap") */
            softbm_t *b = soft(ARG(1));
            uint32_t a = ARG(2), pf;
            switch (b->fmt) {           /* the RGBFB_ format as a PIXFMT_ one */
            case RGBFB_CLUT: pf = 0; break;          /* PIXFMT_LUT8 */
            case RGBFB_R5G5B5: pf = 1; break;        /* RGB15 */
            case RGBFB_R5G5B5PC: pf = 3; break;      /* RGB15PC */
            case RGBFB_B5G5R5PC: pf = 4; break;      /* BGR15PC */
            case RGBFB_R5G6B5: pf = 5; break;        /* RGB16 */
            case RGBFB_R5G6B5PC: pf = 7; break;      /* RGB16PC */
            case RGBFB_B5G6R5PC: pf = 8; break;      /* BGR16PC */
            case RGBFB_R8G8B8: pf = 9; break;        /* RGB24 */
            case RGBFB_B8G8R8: pf = 10; break;       /* BGR24 */
            case RGBFB_B8G8R8A8: pf = 12; break;     /* BGRA32 */
            case RGBFB_R8G8B8A8: pf = 13; break;     /* RGBA32 */
            default: pf = 11; break;                 /* ARGB32 */
            }
            *r = a == 0x80000001u ? b->bpr : a == 0x80000002u ? fmt_bpp(b->fmt) : a == 0x80000003u ? b->mem :
                 a == 0x80000004u ? pf : a == 0x80000005u ? b->w : a == 0x80000006u ? b->h :
                 a == 0x80000007u ? b->depth : a == 0x80000008u || a == 0x80000009u ? 1u : 0u;
            return 1;
        }
        return 0;
    }
    if (!strcmp(lib, "graphics")) {
        uint32_t rp1 = ARG(1);
#ifndef __AROS__
        {
            /* headless: the window to the file at most every second while the program draws
             * (it may never close it) */
            static time_t last;
            if (hl_win && time(NULL) != last) {
                last = time(NULL);
                hl_dump();
            }
        }
#endif
#ifndef __AROS__
        if (!strcmp(name, "FindDisplayInfo") || !strcmp(name, "NextDisplayInfo") ||
            !strcmp(name, "GetDisplayInfoData")) {
            /* headless: one display mode, 1024x768 in 32 bits (SDL2 asks for its dimensions). In
             * QRX OS One 64 the calls go to QRXMorphOS' graphics.library, on the native display
             * database (this made-up 0x50001000 was "not available" there, and Aveterna took the
             * Workbench for one without a graphics card). */
            if (!strcmp(name, "FindDisplayInfo")) {
                *r = 0x0DA10000u;
            } else if (!strcmp(name, "NextDisplayInfo")) {
                *r = ARG(1) == 0xFFFFFFFFu ? 0x50001000u : 0xFFFFFFFFu;
            } else {
                /* (handle, buf, size, tagID, displayID): QueryHeader { StructID, DisplayID, SkipID, Length } */
                uint32_t b = ARG(2), size = ARG(3), tag = ARG(4), n = size > 256 ? 256 : size;
                *r = 0;
                if (b && n >= 16 && qrx_mos_valid(m, b, n)) {
                    memset(m->mem + b, 0, n);
                    WR32(b, tag);
                    WR32(b + 4, 0x50001000u);
                    WR32(b + 8, 0x80000000u);
                    WR32(b + 12, n / 8u);
                    if (tag == 0x80001000u && n >= 66) {            /* DTAG_DIMS: DimensionInfo */
                        WR16(b + 16, 32);                            /* MaxDepth */
                        WR16(b + 18, 1); WR16(b + 20, 1); WR16(b + 22, 4096); WR16(b + 24, 4096);
                        for (unsigned k = 26; k + 8 <= 66; k += 8) { /* Nominal, MaxOScan, VideoOScan, TxtOScan, StdOScan */
                            WR16(b + k, 0); WR16(b + k + 2, 0); WR16(b + k + 4, 1023); WR16(b + k + 6, 767);
                        }
                    } else if (tag == 0x80003000u && n >= 48) {     /* DTAG_NAME */
                        memcpy(m->mem + b + 16, "QRX headless 1024x768", 22);
                    }
                    *r = n;
                }
            }
            return 1;
        }
#endif
        {
            /* a RastPort on a bitmap the program made itself around its own pixels */
            static const char *const rpfirst[] = {
                "Text", "RectFill", "SetRast", "WritePixel", "ReadPixel", "EraseRect", "SetAPen", "SetBPen",
                "SetDrMd", "SetOutlinePen", "Move", "SetFont", "SetSoftStyle", "AskSoftStyle", "SetRPAttrsA",
                "SetRPAttrs", "TextLength", NULL
            };
            unsigned k;
            uint32_t arp = 0;
            if (!strcmp(name, "BltTemplate"))
                arp = ARG(4);
            else if (!strcmp(name, "BltBitMapRastPort") || !strcmp(name, "BltMaskBitMapRastPort"))
                arp = ARG(4);
            else
                for (k = 0; rpfirst[k]; k++)
                    if (name[0] == rpfirst[k][0] && !strcmp(name, rpfirst[k])) {
                        arp = rp1;
                        break;
                    }
            if (arp && qrx_mos_valid(m, arp, 60))
                adopt_bitmap(m, qrx_mos_rd32(m, arp + 4));
        }
        if (!strcmp(name, "WritePixelArray"))
            return g_writepixelarray(m, r);
        if (!strcmp(name, "ReadPixelArray"))
            return g_readpixelarray(m, r);
        if (!strcmp(name, "CompositeTagList"))
            return g_composite(m, r);
        if (!strcmp(name, "BltBitMapTagList") || !strcmp(name, "BltBitMapTags")) {
            if (!strcmp(name, "BltBitMapTags")) {
                /* the varargs into the one argument */
                m->ppc.cpu.gpr[4] = qrx_os4_varargs(m);
            }
            return g_blttaglist(m, r);
        }
        if (!strcmp(name, "LockBitMapTagList") || !strcmp(name, "LockBitMapTags")) {
            /* (bitmap, tags: LBM_BaseAddress, BytesPerRow, PixelFormat): the bitmap is the lock */
            softbm_t *b = soft(ARG(1));
            uint32_t tags = !strcmp(name, "LockBitMapTags") ? qrx_os4_varargs(m) : ARG(2), g = 0;
            *r = 0;
            if (!b)
                return 1;
            while (tags && g++ < 32) {
                uint32_t t = RD32(tags), p = RD32(tags + 4);
                if (t == 0)
                    break;
                if (t == 2) { tags = p; continue; }
                if (p && t == 0x80000001u) WR32(p, b->mem);
                else if (p && t == 0x80000002u) WR32(p, b->bpr);
                else if (p && t == 0x80000003u) WR32(p, b->fmt);
                else if (p && t == 0x80000005u) WR32(p, 1);
                tags += 8;
            }
            *r = ARG(1);
            return 1;
        }
        if (!strcmp(name, "UnlockBitMap") && soft(ARG(1))) {
            *r = 0;
            return 1;
        }
        if (!strcmp(name, "RectFillColor")) {
            /* (rp, xMin, yMin, xMax, yMax, ARGB) */
            int32_t x0 = (int32_t)ARG(2), y0 = (int32_t)ARG(3), x1 = (int32_t)ARG(4), y1 = (int32_t)ARG(5);
            uint32_t w, h, t, i;
            *r = 0;
            if (!ARG(1) || x1 < x0 || y1 < y0)
                return 1;
            w = (uint32_t)(x1 - x0 + 1);
            h = (uint32_t)(y1 - y0 + 1);
            if (w > 8192 || h > 8192 || !(t = qrx_mos_alloc(m, w * h * 4u, 0)))
                return 1;
            for (i = 0; i < w * h; i++)
                WR32(t + 4u * i, ARG(6) | 0xFF000000u);
            argb_to_rp(m, t, w * 4u, 0, 0, ARG(1), x0, y0, w, h);
            qrx_mos_dealloc(m, t);
            return 1;
        }
        if ((!strcmp(name, "SetRPAttrsA") || !strcmp(name, "SetRPAttrs")) && rp1 && soft(RD32(rp1 + 4))) {
            /* (rp, tags) on a RastPort of a bitmap of QRXOS4's: pens, draw mode and the ARGB pen
             * colours of AmigaOS 4 (RPTAG_APenColor / BPenColor), kept for the drawing here */
            uint32_t tags = !strcmp(name, "SetRPAttrs") ? qrx_os4_varargs(m) : ARG(2), g = 0;
            while (tags && g++ < 64) {
                uint32_t t = RD32(tags), v = RD32(tags + 4);
                if (t == 0)
                    break;
                if (t == 2) { tags = v; continue; }
                if (t == 0x80000000u)               /* RPTAG_Font */
                    WR32(rp1 + 52, v);
                else if (t == 0x80000002u || t == 0x80000003u) {
                    qrx_mos_wr8(m, rp1 + (t == 0x80000002u ? 25u : 26u), (uint8_t)v);
                    rp_color_set(rp1, t == 0x80000002u ? 0 : 1, 0);
                } else if (t == 0x80000004u)
                    qrx_mos_wr8(m, rp1 + 28u, (uint8_t)v);
                else if (t == 0x80000009u || t == 0x8000000Au)
                    rp_color_set(rp1, t == 0x80000009u ? 0 : 1, v | 0xFF000000u);
                tags += 8;
            }
            *r = 0;
            return 1;
        }
        if (!strcmp(name, "BltTemplate") && ARG(4) && soft(RD32(ARG(4) + 4))) {
            /* (source, xSrc, srcMod, destRP, xDest, yDest, xSize, ySize): a one-bit template in the
             * RastPort's pens and draw mode (PuTTY's glyphs) */
            softbm_t *d = soft(RD32(ARG(4) + 4));
            uint32_t src = ARG(1), drp = ARG(4), mod = ARG(3) & 0xFFFFu;
            int32_t xs = (int16_t)ARG(2), dx = (int16_t)ARG(5), dy = (int16_t)ARG(6), w = (int16_t)ARG(7),
                    h = (int16_t)ARG(8), x, y;
            uint8_t md = qrx_mos_rd8(m, drp + 28);
            uint32_t fg = rp_color(m, drp, 0), bg = rp_color(m, drp, 1), bpp = fmt_bpp(d->fmt);
            *r = 0;
            if (!src || w <= 0 || h <= 0)
                return 1;
            for (y = 0; y < h; y++)
                for (x = 0; x < w; x++) {
                    uint32_t bit = (uint32_t)(xs + x), px;
                    int on, X = dx + x, Y = dy + y;
                    uint8_t *p;
                    if (X < 0 || Y < 0 || X >= (int32_t)d->w || Y >= (int32_t)d->h)
                        continue;
                    on = (qrx_mos_rd8(m, src + (uint32_t)y * mod + bit / 8u) >> (7u - (bit & 7u))) & 1;
                    if (md & 4u)            /* INVERSVID */
                        on = !on;
                    p = m->mem + d->mem + (uint32_t)Y * d->bpr + (uint32_t)X * bpp;
                    if (md & 2u) {          /* COMPLEMENT */
                        if (on)
                            put_px(p, d->fmt, get_px(p, d->fmt) ^ 0x00FFFFFFu);
                        continue;
                    }
                    if (on)
                        px = fg;
                    else if (md & 1u)       /* JAM2 */
                        px = bg;
                    else
                        continue;
                    put_px(p, d->fmt, px);
                }
            return 1;
        }
        if ((!strcmp(name, "SetAPen") || !strcmp(name, "SetBPen") || !strcmp(name, "SetDrMd") ||
             !strcmp(name, "SetOutlinePen")) && rp1 && soft(RD32(rp1 + 4))) {
            /* a RastPort on a bitmap of QRXOS4's (a layer of its own, Aveterna's canvas): the pens
             * and the draw mode are its fields, FgPen 25, BgPen 26, AOlPen 27, DrawMode 28, which the
             * drawing above reads; the system's graphics.library does not know that RastPort */
            unsigned off = !strcmp(name, "SetAPen") ? 25u : !strcmp(name, "SetBPen") ? 26u :
                           !strcmp(name, "SetOutlinePen") ? 27u : 28u;
            *r = qrx_mos_rd8(m, rp1 + off);
            qrx_mos_wr8(m, rp1 + off, (uint8_t)ARG(2));
            if (off == 25u || off == 26u)
                rp_color_set(rp1, off == 25u ? 0 : 1, 0);
            if (off != 27u)
                *r = 0;
            return 1;
        }
        if ((!strcmp(name, "Move") || !strcmp(name, "SetFont") || !strcmp(name, "SetSoftStyle") ||
             !strcmp(name, "AskSoftStyle")) && rp1 && soft(RD32(rp1 + 4))) {
            /* the pen position, font and style of a RastPort on a bitmap of QRXOS4's, which
             * QRXMorphOS' graphics does not know; Text() below draws with them */
            *r = 0;
            if (!strcmp(name, "Move")) {
                WR16(rp1 + 36, ARG(2));
                WR16(rp1 + 38, ARG(3));
            } else if (!strcmp(name, "SetFont"))
                WR32(rp1 + 52, ARG(2));
            else if (!strcmp(name, "SetSoftStyle")) {
                uint8_t st = (uint8_t)((qrx_mos_rd8(m, rp1 + 56) & ~ARG(3)) | (ARG(2) & ARG(3) & 7u));
                qrx_mos_wr8(m, rp1 + 56, st);
                *r = st;
            } else
                *r = 7;     /* AskSoftStyle: underlined, bold and italic can be made */
            return 1;
        }
        if (!strcmp(name, "TextLength") && rp1 && soft(RD32(rp1 + 4))) {
            /* (rp, string, count): measured as Text() below draws it */
            uint32_t str = ARG(2), n = ARG(3) & 0xFFFFu, i;
            uint8_t buf[1024];
            *r = 0;
            if (str && n && n <= sizeof(buf) && qrx_mos_valid(m, str, n)) {
                for (i = 0; i < n; i++)
                    buf[i] = qrx_mos_rd8(m, str + i);
                *r = qrx_os4_font_length(m, RD32(rp1 + 52), buf, n, qrx_mos_rd8(m, rp1 + 56));
            }
            return 1;
        }
        if (!strcmp(name, "Text") && rp1 && soft(RD32(rp1 + 4))) {
            /* (rp, string, count) on a bitmap of QRXOS4's (PuTTY's terminal lines): the host's
             * font behind the RastPort's, at the pen position, in its pens and draw mode */
            softbm_t *d = soft(RD32(rp1 + 4));
            uint32_t str = ARG(2), n = ARG(3), mw, mh, mb, bpp = fmt_bpp(d->fmt);
            uint8_t md = qrx_mos_rd8(m, rp1 + 28), *mk = NULL, buf[1024];
            uint32_t fg = rp_color(m, rp1, 0), bg = rp_color(m, rp1, 1), i;
            int32_t cx = (int16_t)RD16(rp1 + 36), cy = (int16_t)RD16(rp1 + 38), x, y;
            *r = 0;
            if (!str || !n || n > sizeof(buf) || !qrx_mos_valid(m, str, n))
                return 1;
            for (i = 0; i < n; i++)
                buf[i] = qrx_mos_rd8(m, str + i);
            if (!qrx_os4_font_text(m, RD32(rp1 + 52), buf, n, qrx_mos_rd8(m, rp1 + 56), &mk, &mw, &mh, &mb))
                return 1;
            for (y = 0; y < (int32_t)mh; y++)
                for (x = 0; x < (int32_t)mw; x++) {
                    int on = mk[(uint32_t)y * mw + (uint32_t)x], X = cx + x, Y = cy - (int32_t)mb + y;
                    uint8_t *p;
                    if (X < 0 || Y < 0 || X >= (int32_t)d->w || Y >= (int32_t)d->h)
                        continue;
                    if (md & 4u)
                        on = !on;
                    p = m->mem + d->mem + (uint32_t)Y * d->bpr + (uint32_t)X * bpp;
                    if (md & 2u) {
                        if (on)
                            put_px(p, d->fmt, get_px(p, d->fmt) ^ 0x00FFFFFFu);
                    } else if (on)
                        put_px(p, d->fmt, fg);
                    else if (md & 1u)
                        put_px(p, d->fmt, bg);
                }
            free(mk);
            WR16(rp1 + 36, (uint16_t)(cx + (int32_t)mw));
            return 1;
        }
        softbm_t *srp = (!strcmp(name, "RectFill") || !strcmp(name, "SetRast") || !strcmp(name, "WritePixel") ||
                         !strcmp(name, "ReadPixel") || !strcmp(name, "EraseRect")) && rp1 ? soft(RD32(rp1 + 4)) : NULL;
        if (srp) {
            /* pens on a Picasso96 bitmap: the Workbench palette */
            static const uint32_t wb[4] = { 0xFFAAAAAAu, 0xFF000000u, 0xFFFFFFFFu, 0xFF6688BBu };
            uint8_t pen = qrx_mos_rd8(m, rp1 + (!strcmp(name, "EraseRect") ? 26 : 25));
            uint32_t c = !strcmp(name, "SetRast") ? (ARG(2) < 4 ? wb[ARG(2)] : 0xFF808080u) : pen < 4 ? wb[pen] : 0xFF808080u;
            if (strcmp(name, "SetRast"))
                c = rp_color(m, rp1, !strcmp(name, "EraseRect"));
            int32_t x0 = 0, y0 = 0, x1 = (int32_t)srp->w - 1, y1 = (int32_t)srp->h - 1, x, y;
            *r = 0;
            if (!strcmp(name, "ReadPixel")) {
                *r = (uint32_t)-1;
                return 1;
            }
            if (!strcmp(name, "WritePixel")) {
                x0 = x1 = (int16_t)ARG(2);
                y0 = y1 = (int16_t)ARG(3);
            } else if (strcmp(name, "SetRast")) {
                x0 = (int16_t)ARG(2); y0 = (int16_t)ARG(3); x1 = (int16_t)ARG(4); y1 = (int16_t)ARG(5);
            }
            for (y = y0 < 0 ? 0 : y0; y <= y1 && y < (int32_t)srp->h; y++)
                for (x = x0 < 0 ? 0 : x0; x <= x1 && x < (int32_t)srp->w; x++)
                    put_px(m->mem + srp->mem + (uint32_t)y * srp->bpr + (uint32_t)x * fmt_bpp(srp->fmt), srp->fmt, c);
            return 1;
        }
        if (!strcmp(name, "BltBitMapRastPort") || !strcmp(name, "BltMaskBitMapRastPort")) {
            /* (src, xSrc, ySrc, destRP, xDest, yDest, xSize, ySize, minterm[, mask]) */
            softbm_t *s = soft(ARG(1));
            if (getenv("QRX_OS4_GFXDEBUG"))
                fprintf(stderr, "[gfx] %s %08x (%d,%d) -> rp %08x (%d,%d) %dx%d minterm %02x soft %d\n", name, ARG(1),
                        (int16_t)ARG(2), (int16_t)ARG(3), ARG(4), (int16_t)ARG(5), (int16_t)ARG(6), (int16_t)ARG(7),
                        (int16_t)ARG(8), ARG(9) & 0xFF, s != NULL);
            if (!s)
                return 0;
            blit_bm_rp(m, s, (int16_t)ARG(2), (int16_t)ARG(3), ARG(4), (int16_t)ARG(5), (int16_t)ARG(6),
                       (int16_t)ARG(7), (int16_t)ARG(8));
            *r = 0;
            return 1;
        }
        if (!strcmp(name, "BltBitMap")) {
            /* (src, xSrc, ySrc, dest, xDest, yDest, xSize, ySize, minterm, mask, temp) */
            softbm_t *s = soft(ARG(1)), *d = soft(ARG(4));
            int32_t sx = (int16_t)ARG(2), sy = (int16_t)ARG(3), dx = (int16_t)ARG(5), dy = (int16_t)ARG(6),
                    w = (int16_t)ARG(7), h = (int16_t)ARG(8), x, y;
            if (!s || !d)
                return 0;
            for (y = 0; y < h; y++)
                for (x = 0; x < w; x++) {
                    if (sx + x < 0 || sy + y < 0 || sx + x >= (int32_t)s->w || sy + y >= (int32_t)s->h ||
                        dx + x < 0 || dy + y < 0 || dx + x >= (int32_t)d->w || dy + y >= (int32_t)d->h)
                        continue;
                    put_px(m->mem + d->mem + (uint32_t)(dy + y) * d->bpr + (uint32_t)(dx + x) * fmt_bpp(d->fmt), d->fmt,
                           get_px(m->mem + s->mem + (uint32_t)(sy + y) * s->bpr + (uint32_t)(sx + x) * fmt_bpp(s->fmt), s->fmt));
                }
            *r = (uint32_t)(w * h);
            return 1;
        }
        if (!strcmp(name, "AllocBitMapTagList") || !strcmp(name, "AllocBitMapTags")) {
            /* (sizex, sizey, depth, tags): BMATags_Friend, PixelFormat, Clear */
            uint32_t tags = !strcmp(name, "AllocBitMapTags") ? qrx_os4_varargs(m) : ARG(4);
            softbm_t *f = soft(tags ? qrx_os4_tag_value(m, tags, 0x80000000u, 0) : 0);
            uint32_t fmt = tags ? qrx_os4_tag_value(m, tags, 0x80000002u, 0) : 0;
            if (!fmt || fmt > RGBFB_B5G5R5PC)
                fmt = f ? f->fmt : RGBFB_A8R8G8B8;
            *r = new_bitmap(m, ARG(1), ARG(2), ARG(3), fmt, tags ? qrx_os4_tag_value(m, tags, 0x80000003u, 0) != 0 : 0);
            return 1;
        }
        if (!strcmp(name, "AllocBitMap")) {
            /* (sizex, sizey, depth, flags, friend): chunky ARGB in guest memory, whatever depth
             * is asked for (QRXMorphOS has no bitmaps of its own to hand out) */
            softbm_t *f = soft(ARG(5));
            *r = new_bitmap(m, ARG(1), ARG(2), ARG(3), f ? f->fmt : RGBFB_A8R8G8B8, ARG(4) & 1u);
            return 1;
        }
        if (!strcmp(name, "InitBitMap")) {
            /* (bm, depth, width, height): the struct only, planes are the program's */
            uint32_t bm = ARG(1);
            if (bm) {
                WR16(bm, ((ARG(3) + 15u) >> 4) * 2u);
                WR16(bm + 2, ARG(4));
                WR8(bm + 4, 0);
                WR8(bm + 5, ARG(2));
            }
            *r = 0;
            return 1;
        }
        if (!strcmp(name, "WritePixelArray8")) {
            /* (rp, xstart, ystart, xstop, ystop, array, temprp): pens through the Workbench
             * palette (GetRGB32's) as ARGB */
            static const uint32_t wb[4] = { 0xFFAAAAAAu, 0xFF000000u, 0xFFFFFFFFu, 0xFF6688BBu };
            int32_t x0 = (int16_t)ARG(2), y0 = (int16_t)ARG(3), x1 = (int16_t)ARG(4), y1 = (int16_t)ARG(5);
            uint32_t w = (uint32_t)(x1 - x0 + 1), h = (uint32_t)(y1 - y0 + 1), arr = ARG(6), t, i;
            uint32_t mod = (w + 15u) & ~15u;
            *r = 0;
            if (x1 < x0 || y1 < y0 || w > 4096 || h > 4096 || !arr)
                return 1;
            t = qrx_mos_alloc(m, w * h * 4u, 0);
            if (!t)
                return 1;
            for (i = 0; i < w * h; i++) {
                uint8_t pen = qrx_mos_rd8(m, arr + (i / w) * mod + i % w);
                WR32(t + 4u * i, pen < 4 ? wb[pen] : 0xFF808080u);
            }
            argb_to_rp(m, t, w * 4u, 0, 0, ARG(1), x0, y0, w, h);
            qrx_mos_dealloc(m, t);
            *r = w * h;
            return 1;
        }
        if (!strcmp(name, "GetRGB32")) {
            /* (colormap, firstcolor, ncolors, table): the Workbench's four colours, then grey,
             * as left-justified 32-bit R, G, B */
            static const uint32_t wb[4] = { 0xAAAAAAu, 0x000000u, 0xFFFFFFu, 0x6688BBu };
            uint32_t i, first = ARG(2), n = ARG(3), t = ARG(4);
            for (i = 0; t && i < n && i < 256; i++) {
                uint32_t c = first + i < 4 ? wb[first + i] : 0x808080u;
                WR32(t + 12u * i, ((c >> 16) & 0xFFu) * 0x01010101u);
                WR32(t + 12u * i + 4u, ((c >> 8) & 0xFFu) * 0x01010101u);
                WR32(t + 12u * i + 8u, (c & 0xFFu) * 0x01010101u);
            }
            *r = 0;
            return 1;
        }
        if (!strcmp(name, "FreeBitMap") && soft(ARG(1))) {
            free_bitmap(m, ARG(1));
            *r = 0;
            return 1;
        }
        if (!strcmp(name, "GetBitMapAttr") && soft(ARG(1))) {
            /* BMA_HEIGHT 0, DEPTH 4, WIDTH 8, FLAGS 12, and graphics 54's ISRTG 16, BYTESPERPIXEL 17,
             * BITSPERPIXEL 18, PIXELFORMAT 19 (PIXF_ = RGBFB_ numbers), ACTUALWIDTH 20, BASEADDRESS 22,
             * BYTESPERROW 23 */
            softbm_t *s = soft(ARG(1));
            uint32_t a = ARG(2);
            *r = a == 0 ? s->h : a == 4 ? s->depth : a == 8 ? s->w : a == 12 ? 0x10u /* BMF_SPECIALFMT */ :
                 a == 16 ? (s->fmt != RGBFB_CLUT) : a == 17 ? fmt_bpp(s->fmt) : a == 18 ? fmt_bpp(s->fmt) * 8u :
                 a == 19 ? s->fmt : a == 20 ? s->bpr / fmt_bpp(s->fmt) : a == 22 ? s->mem : a == 23 ? s->bpr : 0u;
            return 1;
        }
        if (!strcmp(name, "GetBitMapAttr") && ARG(1) && ARG(2) >= 16 && ARG(2) <= 23) {
            /* graphics 54's attributes of a bitmap of the system's (a window's, a screen's), which
             * AROS' GetBitMapAttr does not know (0): from its width and depth. SDL's renderer took
             * BMA_ACTUALWIDTH for the width of its output, and Wesnoth's canvas was 0 wide. Its
             * memory is not the program's (BASEADDRESS 0); drawing into it goes through the calls. */
            uint32_t d[8] = { 0xFFFFFFFFu, 8u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu,
                              0xFFFFFFFFu };
            uint32_t ad[6] = { ARG(1), 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu };
            uint32_t w = mos_call(m, "graphics.library", -960, d, ad), depth, bpp;
            d[1] = 4u;
            depth = mos_call(m, "graphics.library", -960, d, ad);
            bpp = depth > 16 ? 4u : depth > 8 ? 2u : 1u;
            switch (ARG(2)) {
            case 16: *r = depth > 8; break;                                  /* BMA_ISRTG */
            case 17: *r = bpp; break;                                        /* BMA_BYTESPERPIXEL */
            case 18: *r = bpp * 8u; break;                                   /* BMA_BITSPERPIXEL */
            case 19: *r = bpp == 4 ? RGBFB_A8R8G8B8 : bpp == 2 ? RGBFB_R5G6B5 : RGBFB_CLUT; break;
            case 20: *r = w; break;                                          /* BMA_ACTUALWIDTH */
            case 23: *r = w * bpp; break;                                    /* BMA_BYTESPERROW */
            default: *r = 0; break;                                          /* USERPRIVATE, BASEADDRESS */
            }
            return 1;
        }
        return 0;
    }
    return 0;
}

void qrx_os4_gfx_cleanup(void)
{
    memset(bms, 0, sizeof(bms));
    memset(dts, 0, sizeof(dts));
}
