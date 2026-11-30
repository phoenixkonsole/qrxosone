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

#define MEMF_CLEAR (1u << 16)
#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define RD16(a) qrx_mos_rd16(m, (a))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define WR8(a, v) qrx_mos_wr8(m, (a), (uint8_t)(v))
#define ARG(n) qrx_os4_arg(m, (n))

uint8_t *qrx_os4_png_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h);
uint8_t *qrx_os4_jpeg_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h);

/* RGBFTYPE */
enum { RGBFB_NONE, RGBFB_CLUT, RGBFB_R8G8B8, RGBFB_B8G8R8, RGBFB_R5G6B5PC, RGBFB_R5G5B5PC,
       RGBFB_A8R8G8B8, RGBFB_A8B8G8R8, RGBFB_R8G8B8A8, RGBFB_B8G8R8A8, RGBFB_R5G6B5, RGBFB_R5G5B5,
       RGBFB_B5G6R5PC, RGBFB_B5G5R5PC };
enum { P96BMA_WIDTH, P96BMA_HEIGHT, P96BMA_DEPTH, P96BMA_MEMORY, P96BMA_BYTESPERROW,
       P96BMA_BYTESPERPIXEL, P96BMA_BITSPERPIXEL, P96BMA_RGBFORMAT, P96BMA_ISP96 };
#define TAG_USER 0x80000000u
#define DTA_Dummy (TAG_USER + 0x1000u)
#define DTA_NominalHoriz (DTA_Dummy + 125)
#define DTA_NominalVert (DTA_Dummy + 126)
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
} softbm_t;

typedef struct {
    uint32_t obj;       /* guest token, 0 free */
    uint32_t argb, w, h;
    uint32_t bmh;       /* guest struct BitMapHeader */
    uint32_t bm;        /* bitmap made of it, 0 none */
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
    t = to_argb(m, s->mem, s->bpr, s->fmt, (uint32_t)sx, (uint32_t)sy, (uint32_t)w, (uint32_t)h);
    if (!t)
        return;
    argb_to_rp(m, t, (uint32_t)w * 4u, 0, 0, rp, dx, dy, (uint32_t)w, (uint32_t)h);
    qrx_mos_dealloc(m, t);
}

/* ------------------------------------------------------------ Picasso96API */

static int p96(qrx_mos_t *m, const char *name, uint32_t *r)
{
#define IS(x) (!strcmp(name, x))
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
        *r = 0;
        return 1;
    }
    if (IS("p96WritePixelArray")) {
        /* (RenderInfo, SrcX, SrcY, RastPort, DestX, DestY, SizeX, SizeY) */
        uint32_t ri = ARG(1), w = ARG(7), h = ARG(8), t;
        *r = 0;
        if (!ri || !w || !h || w > 8192 || h > 8192)
            return 1;
        t = to_argb(m, RD32(ri), RD16(ri + 4), RD32(ri + 8), ARG(2), ARG(3), w, h);
        if (t) {
            argb_to_rp(m, t, w * 4u, 0, 0, ARG(4), (int32_t)ARG(5), (int32_t)ARG(6), w, h);
            qrx_mos_dealloc(m, t);
        }
        return 1;
    }
    if (IS("p96ReadPixelArray")) {
        /* (RenderInfo, DestX, DestY, RastPort, SrcX, SrcY, SizeX, SizeY) */
        uint32_t ri = ARG(1), w = ARG(7), h = ARG(8), t, x, y, pix, bpr, f;
        *r = 0;
        if (!ri || !w || !h || w > 8192 || h > 8192)
            return 1;
        t = qrx_mos_alloc(m, w * h * 4u, MEMF_CLEAR);
        if (!t)
            return 1;
        rp_to_argb(m, ARG(4), (int32_t)ARG(5), (int32_t)ARG(6), t, w * 4u, w, h);
        pix = RD32(ri);
        bpr = RD16(ri + 4);
        f = RD32(ri + 8);
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++)
                put_px(m->mem + pix + (ARG(3) + y) * bpr + (ARG(2) + x) * fmt_bpp(f), f, RD32(t + (y * w + x) * 4u));
        qrx_mos_dealloc(m, t);
        return 1;
    }
    if (IS("p96RectFill")) {
        /* (RastPort, MinX, MinY, MaxX, MaxY, ARGB) */
        int32_t x0 = (int32_t)ARG(2), y0 = (int32_t)ARG(3), x1 = (int32_t)ARG(4), y1 = (int32_t)ARG(5);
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
            argb_to_rp(m, t, 4, 0, 0, ARG(1), (int32_t)ARG(2), (int32_t)ARG(3), 1, 1);
            qrx_mos_dealloc(m, t);
        }
        *r = 0;
        return 1;
    }
    if (IS("p96ReadPixel")) {
        uint32_t t = qrx_mos_alloc(m, 4, MEMF_CLEAR);
        *r = 0;
        if (t) {
            rp_to_argb(m, ARG(1), (int32_t)ARG(2), (int32_t)ARG(3), t, 4, 1, 1);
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
static uint32_t new_dtobject(qrx_mos_t *m, uint32_t name, uint32_t tags)
{
    size_t n = 0;
    uint8_t *data = NULL, *pix;
    uint32_t w, h, i, st = qrx_os4_tag_value(m, tags, DTA_SourceType, DTST_FILE);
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
    pix = qrx_os4_png_decode(data, n, &w, &h);
    if (!pix)
        pix = qrx_os4_jpeg_decode(data, n, &w, &h);
    free(data);
    if (!pix) {
        qrx_mos_log(m, "NewDTObject(\"%s\"): not a picture QRXOS4 can read (PNG and JPEG only)", nm);
        return 0;
    }
    for (i = 0; i < MAX_DT && !p; i++)
        if (!dts[i].obj)
            p = &dts[i];
    if (!p) {
        free(pix);
        return 0;
    }
    memset(p, 0, sizeof(*p));
    p->obj = qrx_mos_alloc(m, 64, MEMF_CLEAR);
    p->argb = qrx_mos_alloc(m, w * h * 4u, 0);
    p->bmh = qrx_mos_alloc(m, 20, MEMF_CLEAR);
    if (!p->obj || !p->argb || !p->bmh) {
        free(pix);
        memset(p, 0, sizeof(*p));
        return 0;
    }
    qrx_mos_put(m, p->argb, pix, w * h * 4u);
    free(pix);
    p->w = w;
    p->h = h;
    WR16(p->bmh, w);
    WR16(p->bmh + 2, h);
    WR8(p->bmh + 8, 24);       /* bmh_Depth */
    WR8(p->bmh + 14, 1);       /* x/y aspect */
    WR8(p->bmh + 15, 1);
    WR16(p->bmh + 16, w);
    WR16(p->bmh + 18, h);
    if (m->trace)
        qrx_mos_log(m, "NewDTObject(\"%s\") -> %08x (%ux%u)", nm, p->obj, w, h);
    return p->obj;
}

static uint32_t dt_get(qrx_mos_t *m, dtpic_t *p, uint32_t tag, uint32_t store)
{
    uint32_t v;
    if (tag == PDTA_BitMapHeader)
        v = p->bmh;
    else if (tag == PDTA_BitMap || tag == PDTA_DestBitMap) {
        if (!p->bm && (p->bm = new_bitmap(m, p->w, p->h, 24, RGBFB_A8R8G8B8, 0)) != 0) {
            softbm_t *s = soft(p->bm);
            uint32_t y;
            for (y = 0; y < p->h; y++)
                memcpy(m->mem + s->mem + y * s->bpr, m->mem + p->argb + y * p->w * 4u, p->w * 4u);
        }
        v = p->bm;
    } else if (tag == DTA_NominalHoriz)
        v = p->w;
    else if (tag == DTA_NominalVert)
        v = p->h;
    else if (tag == PDTA_NumColors)
        v = 0;
    else
        return 0;
    if (store)
        WR32(store, v);
    return 1;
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
        if (p->bm)
            free_bitmap(m, p->bm);
        qrx_mos_dealloc(m, p->argb);
        qrx_mos_dealloc(m, p->bmh);
        qrx_mos_dealloc(m, p->obj);
        memset(p, 0, sizeof(*p));
        return 1;
    }
    *r = id == DTM_PROCLAYOUT || id == DTM_FRAMEBOX ? 1u : 0u;
    return 1;
}

static int datatypes(qrx_mos_t *m, const char *name, uint32_t *r)
{
#define IS(x) (!strcmp(name, x))
    if (IS("NewDTObjectA")) {
        *r = new_dtobject(m, ARG(1), ARG(2));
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
    if (IS("SetDTAttrsA") || IS("RefreshDTObjectA")) {
        *r = 0;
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

int qrx_os4_gfx_method(qrx_mos_t *m, qrx_os4_t *o, const char *lib, const char *name, uint32_t *r)
{
    (void)o;
    if (!strcmp(lib, "Picasso96API"))
        return p96(m, name, r);
    if (!strcmp(lib, "datatypes"))
        return datatypes(m, name, r);
    if (!strcmp(lib, "intuition")) {
        if (!strcmp(name, "IDoMethodA") || !strcmp(name, "DoGadgetMethodA"))
            return dt_method(m, ARG(1), !strcmp(name, "IDoMethodA") ? ARG(2) : ARG(4), r);
        if (!strcmp(name, "DisposeObject") && dtpic(ARG(1)))
            return datatypes(m, "DisposeDTObject", r);
        if (!strcmp(name, "GetAttr") && dtpic(ARG(2))) {
            *r = dt_get(m, dtpic(ARG(2)), ARG(1), ARG(3));
            return 1;
        }
        return 0;
    }
    if (!strcmp(lib, "cybergraphics")) {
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
            softbm_t *b = soft(ARG(1));
            uint32_t a = ARG(2);
            *r = a == 0x80000001u ? b->bpr : a == 0x80000002u ? fmt_bpp(b->fmt) : a == 0x80000003u ? b->mem :
                 a == 0x80000004u ? b->w : a == 0x80000005u ? b->h : a == 0x80000006u ? b->depth :
                 a == 0x80000007u ? 1u : 0u;
            return 1;
        }
        return 0;
    }
    if (!strcmp(lib, "graphics")) {
        uint32_t rp1 = ARG(1);
        softbm_t *srp = (!strcmp(name, "RectFill") || !strcmp(name, "SetRast") || !strcmp(name, "WritePixel") ||
                         !strcmp(name, "ReadPixel") || !strcmp(name, "EraseRect")) && rp1 ? soft(RD32(rp1 + 4)) : NULL;
        if (srp) {
            /* pens on a Picasso96 bitmap: the Workbench palette */
            static const uint32_t wb[4] = { 0xFFAAAAAAu, 0xFF000000u, 0xFFFFFFFFu, 0xFF6688BBu };
            uint8_t pen = qrx_mos_rd8(m, rp1 + (!strcmp(name, "EraseRect") ? 26 : 25));
            uint32_t c = !strcmp(name, "SetRast") ? (ARG(2) < 4 ? wb[ARG(2)] : 0xFF808080u) : pen < 4 ? wb[pen] : 0xFF808080u;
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
            softbm_t *s = soft(ARG(1));
            uint32_t a = ARG(2);
            *r = a == 0 ? s->h : a == 4 ? s->depth : a == 8 ? s->w : a == 12 ? 0x10u /* BMF_SPECIALFMT */ : 0u;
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
