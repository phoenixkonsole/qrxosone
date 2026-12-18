/* ttengine.library (QRXMorphOS): TrueType text into RastPorts, with the own rasterizer of
 * qrx_ttf.c. Diapos (Papio-Office) draws all slide text through it.
 *
 * The library's functions take 68k registers (fd: TT_OpenFontA(taglist A0) -30,
 * TT_SetFont(rp A1, font A0) -36, TT_CloseFont(font A0) -42, TT_Text(rp A1, string A0,
 * count D0) -48, TT_SetAttrsA(rp A1, taglist A0) -54, TT_GetAttrsA(rp A1, taglist A0) -60,
 * TT_TextLength(rp A1, string A0, count D0) -66, TT_TextExtent(rp A1, string A0, count D0,
 * te A2) -72, TT_TextFit(rp A1, string A0, count D0, te A2, tec A3, dir D1, width D2,
 * height D3) -78, TT_GetPixmapA(font A1, string A2, count D0, taglist A0) -84,
 * TT_FreePixmap(pixmap A0) -90, TT_DoneRastPort(rp A1) -96, TT_AllocRequest -102,
 * TT_RequestA -108, TT_FreeRequest -114, TT_ObtainFamilyListA -120, TT_FreeFamilyList -126).
 * Tags are 0x6EDA0000 + n. Fonts come from their files (TT_FontFile, a DOS path); the text's
 * colour is the RastPort's foreground: its RGB colour (RPTAG_PenMode off) or its pen's colour in
 * the screen's colour map. Every glyph is blended into the RastPort with ReadPixelArray and
 * WritePixelArray in ARGB, so the layers clip it. QRX_MOS_TTLOG=1 logs the calls and tags. */
#include "qrx_mos.h"
#include "qrx_ttf.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __AROS__
#include <proto/exec.h>
#include <proto/graphics.h>
#include <proto/cybergraphics.h>
#include <proto/intuition.h>
#include <graphics/rpattr.h>
#include <graphics/gfxmacros.h>
#include <cybergraphx/cybergraphics.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#endif

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define WR32(a, v) qrx_mos_wr32(m, (a), (uint32_t)(v))

#define TT_TAG(n)          (0x6EDA0000u + (n))
#define TT_FontFile        TT_TAG(0)
#define TT_FontStyle       TT_TAG(1)        /* 0 regular, 1 italic */
#define TT_FamilyTable     TT_TAG(2)
#define TT_FontSize        TT_TAG(3)
#define TT_FontWeight      TT_TAG(4)        /* 400 normal, 700 bold */
#define TT_ColorMap        TT_TAG(5)
#define TT_Screen          TT_TAG(6)
#define TT_Window          TT_TAG(7)
#define TT_FontAscender    TT_TAG(8)
#define TT_FontDescender   TT_TAG(9)
#define TT_Antialias       TT_TAG(0x0F)
#define TT_Encoding        TT_TAG(0x10)
#define TT_FontMaxTop      TT_TAG(0x1E)
#define TT_FontMaxBottom   TT_TAG(0x1F)
#define TT_FontDesignHeight TT_TAG(0x20)
#define TT_FontRealAscender TT_TAG(0x21)
#define TT_FontRealDescender TT_TAG(0x22)
#define TT_FontAccentedAscender TT_TAG(0x23)
#define TT_Transparency    TT_TAG(0x24)
#define TT_ScaleX          TT_TAG(0x25)
#define TT_ScaleY          TT_TAG(0x26)
#define TT_SoftStyle       TT_TAG(0x27)     /* 1 underlined, 2 strikethrough */
#define TT_FontBaseline    TT_FontMaxTop
#define TT_FontHeight      TT_FontDesignHeight

#define MAX_FONTS 64
#define MAX_RPS 64

typedef struct {
    uint32_t guest;           /* the handle the program holds */
    qrx_ttf_t *ttf;
    int size;                 /* pixels per em */
    float shear, bold;        /* synthesized italic and bold when the file is neither */
    int users;
} ttfont_t;

typedef struct {
    uint32_t grp;             /* the guest RastPort */
    int font;                 /* index + 1 into fonts[] */
    int antialias;            /* 0 auto, 1 off, 2 on */
    uint32_t encoding;        /* IANA MIBenum: 4 ISO-8859-1, 106 UTF-8, 1013/1015 UTF-16BE, 1018 UTF-32BE */
    uint32_t screen, colormap, window;
    int transparency;         /* 0..255 */
    float scalex, scaley;
    uint32_t softstyle;
} ttrp_t;

static ttfont_t fonts[MAX_FONTS];
static ttrp_t rps[MAX_RPS];

static int ttlog = -1;
static void tlog(qrx_mos_t *m, const char *fmt, ...)
{
    va_list ap;
    char buf[512];
    if (ttlog < 0)
        ttlog = qrx_mos_env_on("QRX_MOS_TTLOG");
    if (!ttlog)
        return;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    qrx_mos_log(m, "ttengine: %s", buf);
}

static ttrp_t *rp_state(uint32_t grp, int make)
{
    int i, free_i = -1;
    for (i = 0; i < MAX_RPS; i++) {
        if (rps[i].grp == grp)
            return &rps[i];
        if (!rps[i].grp && free_i < 0)
            free_i = i;
    }
    if (!make || free_i < 0)
        return NULL;
    memset(&rps[free_i], 0, sizeof(rps[free_i]));
    rps[free_i].grp = grp;
    rps[free_i].scalex = rps[free_i].scaley = 1.0f;
    return &rps[free_i];
}

static ttfont_t *font_of(uint32_t guest)
{
    int i;
    if (!guest)
        return NULL;
    for (i = 0; i < MAX_FONTS; i++)
        if (fonts[i].guest == guest && fonts[i].ttf)
            return &fonts[i];
    return NULL;
}

static ttfont_t *rp_font(uint32_t grp)
{
    ttrp_t *r = rp_state(grp, 0);
    return r && r->font > 0 && fonts[r->font - 1].ttf ? &fonts[r->font - 1] : NULL;
}

/* ---- text: the string's characters in the RastPort's encoding.  Counts are in characters,
 * also for UTF-8 (Composito draws each SMuFL symbol as one three-byte character, count 1) */
static uint32_t next_char(qrx_mos_t *m, uint32_t enc, uint32_t s, uint32_t *i, uint32_t n)
{
    uint32_t c;
    if (enc == 106) {                                  /* UTF-8 */
        int k, more;
        c = qrx_mos_rd8(m, s + (*i)++);
        if (c < 0x80)
            return c;
        more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        c &= more == 3 ? 7u : more == 2 ? 15u : 31u;
        (void)n;
        for (k = 0; k < more && qrx_mos_valid(m, s + *i, 1); k++) {
            uint32_t b = qrx_mos_rd8(m, s + *i);
            if ((b & 0xC0) != 0x80)
                break;
            (*i)++;
            c = c << 6 | (b & 63);
        }
        return c;
    }
    if (enc == 1013 || enc == 1015 || enc == 1000) {   /* UTF-16 (big endian, the count in chars) */
        c = (uint32_t)qrx_mos_rd16(m, s + 2 * (*i)++);
        return c;
    }
    if (enc == 1017 || enc == 1018 || enc == 1001) {   /* UTF-32 / UCS-4 */
        c = RD32(s + 4 * (*i)++);
        return c;
    }
    return qrx_mos_rd8(m, s + (*i)++);                 /* ISO-8859-1 */
}

static float px_scale(const ttfont_t *f)
{
    return (float)f->size / (float)qrx_ttf_units(f->ttf);
}

/* the width in pixels of count characters (advances, kerning) */
static int text_width(qrx_mos_t *m, const ttfont_t *f, const ttrp_t *r, uint32_t s, uint32_t count)
{
    uint32_t i = 0, k, enc = r ? r->encoding : 0;
    float sc = px_scale(f) * (r ? r->scalex : 1.0f), w = 0;
    int prev = -1;
    for (k = 0; k < count && qrx_mos_valid(m, s + i, 1); k++) {
        uint32_t c = next_char(m, enc, s, &i, count);
        int g = qrx_ttf_glyph(f->ttf, c);
        if (prev >= 0)
            w += (float)qrx_ttf_kern(f->ttf, prev, g) * sc;
        w += (float)qrx_ttf_advance(f->ttf, g) * sc;
        prev = g;
    }
    return (int)(w + 0.5f);
}

static void vmetrics_px(const ttfont_t *f, int *asc, int *desc)
{
    int a, d, g;
    float sc = px_scale(f);
    qrx_ttf_vmetrics(f->ttf, &a, &d, &g);
    *asc = (int)ceilf((float)a * sc);
    *desc = (int)ceilf((float)-d * sc);
}

#ifdef __AROS__
/* ---- colour: the RastPort's foreground as 0xRRGGBB */
static uint32_t fg_rgb(qrx_mos_t *m, struct RastPort *rp, const ttrp_t *r)
{
    IPTR pm = TRUE, c = 0;
    struct ColorMap *cm = NULL;
    ULONG rgb[3];
    struct TagItem t[3];
    /* the pen mode alone first: asking for RPTAG_FgColor of a pen-mode RastPort makes graphics
     * look the pen up in the bitmap's colour map, which an off-screen one has not (Diapos'
     * thumbnails faulted in color_get) */
    t[0].ti_Tag = RPTAG_PenMode; t[0].ti_Data = (IPTR)&pm;
    t[1].ti_Tag = TAG_DONE;
    GetRPAttrsA(rp, t);
    if (!pm) {
        t[0].ti_Tag = RPTAG_FgColor; t[0].ti_Data = (IPTR)&c;
        GetRPAttrsA(rp, t);
        return (uint32_t)c & 0xFFFFFFu;
    }
    if (r && r->screen) {
        struct Screen *scr = (struct Screen *)qrx_mos_gui_host_of(m, r->screen, 1);
        if (scr)
            cm = scr->ViewPort.ColorMap;
    }
    if (!cm && r && r->window) {
        struct Window *w = (struct Window *)qrx_mos_gui_host_of(m, r->window, 0);
        if (w && w->WScreen)
            cm = w->WScreen->ViewPort.ColorMap;
    }
    if (!cm && rp->Layer && rp->Layer->Window && ((struct Window *)rp->Layer->Window)->WScreen)
        cm = ((struct Window *)rp->Layer->Window)->WScreen->ViewPort.ColorMap;
    /* an off-screen RastPort: the pens are the default public screen's */
    if (!cm) {
        struct Screen *ps = LockPubScreen(NULL);
        if (ps) {
            cm = ps->ViewPort.ColorMap;
            UnlockPubScreen(NULL, ps);
        }
    }
    /* (FgPen is a BYTE: pens above 127 read negative; GetRGB32 does not check the pen against
     * the table, and a pen past it faulted in color_get) */
    if (!cm || (ULONG)(UBYTE)rp->FgPen >= (ULONG)cm->Count) {
        tlog(m, "Text pen %u without a colour", (unsigned)(UBYTE)rp->FgPen);
        return (UBYTE)rp->FgPen ? 0x000000u : 0xFFFFFFu;
    }
    GetRGB32(cm, (UBYTE)rp->FgPen, 1, rgb);
    return (rgb[0] >> 24) << 16 | (rgb[1] >> 24) << 8 | (rgb[2] >> 24);
}

/* ---- drawing: the string at the RastPort's pen position (cp_y the baseline) */
static void draw_text(qrx_mos_t *m, struct RastPort *rp, const ttfont_t *f, ttrp_t *r, uint32_t s,
                      uint32_t count)
{
    float sc = px_scale(f), sx = sc * r->scalex, pen = (float)rp->cp_x;
    int base = rp->cp_y, prev = -1, x0all = 0x7fffffff, x1all = -0x7fffffff;
    uint32_t i = 0, k, rgb = fg_rgb(m, rp, r);
    int opaque = 255 - (r->transparency & 255), aa = r->antialias != 1;
    int fr = (int)(rgb >> 16 & 255), fgc = (int)(rgb >> 8 & 255), fb = (int)(rgb & 255);
    /* a bitmap of up to 8 planes has pens, not colours: ReadPixelArray needs its colour map
     * (graphics' color_get faulted on Diapos' thumbnails without one) */
    int lut = !rp->BitMap || GetBitMapAttr(rp->BitMap, BMA_DEPTH) <= 8;
    if (!rp->BitMap)
        return;
    for (k = 0; k < count && qrx_mos_valid(m, s + i, 1); k++) {
        uint32_t c = next_char(m, r->encoding, s, &i, count);
        int g = qrx_ttf_glyph(f->ttf, c), w, h, gx, gy;
        uint8_t *cov;
        if (prev >= 0)
            pen += (float)qrx_ttf_kern(f->ttf, prev, g) * sx;
        cov = qrx_ttf_render(f->ttf, g, sc, f->shear, f->bold, &w, &h, &gx, &gy);
        if (cov) {
            int dx = (int)floorf(pen + 0.5f) + (int)((float)gx * r->scalex), dy = base + gy, k;
            uint32_t *px = (uint32_t *)malloc((size_t)w * (size_t)h * 4);
            if (r->scalex != 1.0f && px) {                /* (wider glyphs: nearest columns) */
                int nw = (int)((float)w * r->scalex + 0.5f), y, x;
                uint8_t *sc2 = nw > 0 ? (uint8_t *)malloc((size_t)nw * (size_t)h) : NULL;
                if (sc2) {
                    for (y = 0; y < h; y++)
                        for (x = 0; x < nw; x++)
                            sc2[y * nw + x] = cov[y * w + (int)((float)x / r->scalex)];
                    free(cov);
                    cov = sc2;
                    w = nw;
                    free(px);
                    px = (uint32_t *)malloc((size_t)w * (size_t)h * 4);
                }
            }
            if (px) {
                /* the part on the bitmap (left/top of 0 cut off) */
                int cx = dx < 0 ? -dx : 0, cy = dy < 0 ? -dy : 0, cw = w - cx, ch = h - cy;
                if (cw > 0 && ch > 0 && lut) {
                    /* a pen-mapped bitmap: the glyph as a one-bit template in the pen */
                    int tw = ((cw + 15) / 16) * 2, y, x;
                    uint8_t *tp = (uint8_t *)calloc((size_t)tw * (size_t)ch, 1);
                    if (tp) {
                        for (y = 0; y < ch; y++)
                            for (x = 0; x < cw; x++)
                                if (cov[(y + cy) * w + x + cx] * opaque / 255 >= 128)
                                    tp[y * tw + x / 8] |= (uint8_t)(0x80 >> (x & 7));
                        {
                            UBYTE dm = GetDrMd(rp);
                            SetDrMd(rp, JAM1);
                            BltTemplate((PLANEPTR)tp, 0, (WORD)tw, rp, (WORD)(dx + cx), (WORD)(dy + cy),
                                        (WORD)cw, (WORD)ch);
                            SetDrMd(rp, dm);
                        }
                        free(tp);
                    }
                } else if (cw > 0 && ch > 0) {
                    uint32_t *sub = px + (size_t)cy * (size_t)w + (size_t)cx;
                    ReadPixelArray(sub, 0, 0, (UWORD)(w * 4), rp, (UWORD)(dx + cx), (UWORD)(dy + cy), (UWORD)cw,
                                   (UWORD)ch, RECTFMT_ARGB);
                    for (k = 0; k < w * h; k++) {
                        int a = cov[k];
                        uint8_t *p = (uint8_t *)&px[k];     /* A, R, G, B in memory */
                        if (!aa)
                            a = a >= 128 ? 255 : 0;
                        a = a * opaque / 255;
                        if (!a)
                            continue;
                        p[1] = (uint8_t)(p[1] + ((fr - p[1]) * a + 127) / 255);
                        p[2] = (uint8_t)(p[2] + ((fgc - p[2]) * a + 127) / 255);
                        p[3] = (uint8_t)(p[3] + ((fb - p[3]) * a + 127) / 255);
                    }
                    WritePixelArray(sub, 0, 0, (UWORD)(w * 4), rp, (UWORD)(dx + cx), (UWORD)(dy + cy), (UWORD)cw,
                                    (UWORD)ch, RECTFMT_ARGB);
                }
                free(px);
            }
            if (dx < x0all) x0all = dx;
            if (dx + w > x1all) x1all = dx + w;
            free(cov);
        }
        pen += (float)qrx_ttf_advance(f->ttf, g) * sx;
        prev = g;
    }
    if (r->softstyle & 3) {                               /* underline, strikethrough */
        int x0 = rp->cp_x, x1 = (int)pen - 1, th = f->size / 14 > 0 ? f->size / 14 : 1, y;
        ULONG old = GetAPen(rp);
        IPTR pm = TRUE;
        struct TagItem t[2] = { { RPTAG_PenMode, (IPTR)&pm }, { TAG_DONE, 0 } };
        GetRPAttrsA(rp, t);
        if (x1 >= x0) {
            if (pm) {
                if (r->softstyle & 1)
                    RectFill(rp, x0, base + th, x1, base + 2 * th - 1);
                if (r->softstyle & 2) {
                    y = base - f->size * 3 / 10;
                    RectFill(rp, x0, y, x1, y + th - 1);
                }
            } else {
                if (r->softstyle & 1)
                    FillPixelArray(rp, (UWORD)x0, (UWORD)(base + th), (UWORD)(x1 - x0 + 1), (UWORD)th, rgb);
                if (r->softstyle & 2)
                    FillPixelArray(rp, (UWORD)x0, (UWORD)(base - f->size * 3 / 10), (UWORD)(x1 - x0 + 1),
                                   (UWORD)th, rgb);
            }
        }
        (void)old;
    }
    (void)x0all;
    (void)x1all;
    Move(rp, (WORD)(int)(pen + 0.5f), (WORD)base);
}
#endif

/* ---- the functions */
static int font_new(qrx_mos_t *m, const char *amiga, int size, int italic, int weight)
{
    char host[1024];
    int i, slot = -1;
    qrx_ttf_t *t;
    const char *lower;
    if (!qrx_mos_dos_host_path(m, amiga, host, sizeof(host)) && !qrx_mos_host_path(m, amiga, host, sizeof(host)))
        snprintf(host, sizeof(host), "%s", amiga);
    for (i = 0; i < MAX_FONTS; i++)
        if (!fonts[i].ttf) {
            slot = i;
            break;
        }
    if (slot < 0 || !(t = qrx_ttf_open_file(host))) {
        tlog(m, "OpenFont \"%s\" (%s): %s", amiga, host, slot < 0 ? "no slot" : "no TrueType font");
        return -1;
    }
    memset(&fonts[slot], 0, sizeof(fonts[slot]));
    fonts[slot].ttf = t;
    fonts[slot].size = size > 0 ? size : 14;
    /* asked for italic or bold from a file that is neither: slanted, emboldened */
    lower = strrchr(amiga, '/');
    lower = lower ? lower + 1 : amiga;
    {
        char nm[128];
        size_t k;
        for (k = 0; k < sizeof(nm) - 1 && lower[k]; k++)
            nm[k] = (char)((lower[k] >= 'A' && lower[k] <= 'Z') ? lower[k] + 32 : lower[k]);
        nm[k] = 0;
        if (italic && !strstr(nm, "italic") && !strstr(nm, "oblique") && !strstr(nm, "i.ttf"))
            fonts[slot].shear = 0.2f;
        if (weight >= 600 && !strstr(nm, "bold") && !strstr(nm, "bd.ttf") && !strstr(nm, "black"))
            fonts[slot].bold = (float)fonts[slot].size / 24.0f;
    }
    fonts[slot].guest = qrx_mos_alloc(m, 16, 1u << 16);
    if (!fonts[slot].guest) {
        qrx_ttf_close(t);
        fonts[slot].ttf = NULL;
        return -1;
    }
    tlog(m, "OpenFont \"%s\" size %d italic %d weight %d -> 0x%08x", amiga, fonts[slot].size, italic,
         weight, fonts[slot].guest);
    return slot;
}

static uint32_t tt_openfont(qrx_mos_t *m)
{
    uint32_t list = QRX_A(0), guard = 0, file = 0;
    int size = 14, italic = 0, weight = 400, slot;
    char path[512] = "";
    while (list && guard++ < 64 && qrx_mos_valid(m, list, 8)) {
        uint32_t t = RD32(list), d = RD32(list + 4);
        if (t == 0)
            break;
        if (t == 1) {           /* TAG_IGNORE */
        } else if (t == 2) {    /* TAG_MORE */
            list = d;
            continue;
        } else if (t == 3) {    /* TAG_SKIP */
            list += 8 * (d + 1);
            continue;
        }
        tlog(m, "OpenFont tag %08x = %08x", t, d);
        if (t == TT_FontFile)
            file = d;
        else if (t == TT_FontSize)
            size = (int)d;
        else if (t == TT_FontStyle)
            italic = d != 0;
        else if (t == TT_FontWeight)
            weight = (int)d;
        list += 8;
    }
    if (!file)
        return 0;
    qrx_mos_str(m, file, path, sizeof(path));
    slot = font_new(m, path, size, italic, weight);
    return slot < 0 ? 0 : fonts[slot].guest;
}

static uint32_t tt_closefont(qrx_mos_t *m)
{
    ttfont_t *f = font_of(QRX_A(0));
    int i;
    if (!f)
        return 0;
    for (i = 0; i < MAX_RPS; i++)
        if (rps[i].font == (int)(f - fonts) + 1)
            rps[i].font = 0;
    qrx_ttf_close(f->ttf);
    qrx_mos_dealloc(m, f->guest);
    memset(f, 0, sizeof(*f));
    return 0;
}

static uint32_t tt_setfont(qrx_mos_t *m)
{
    ttfont_t *f = font_of(QRX_A(0));
    ttrp_t *r = QRX_A(1) ? rp_state(QRX_A(1), 1) : NULL;
    tlog(m, "SetFont rp 0x%08x font 0x%08x%s", QRX_A(1), QRX_A(0), f ? "" : " (not ours)");
    if (!r)
        return 0;
    r->font = f ? (int)(f - fonts) + 1 : 0;
    return f != NULL;
}

static uint32_t tt_setattrs(qrx_mos_t *m)
{
    ttrp_t *r = QRX_A(1) ? rp_state(QRX_A(1), 1) : NULL;
    uint32_t list = QRX_A(0), guard = 0;
    if (!r)
        return 0;
    while (list && guard++ < 64 && qrx_mos_valid(m, list, 8)) {
        uint32_t t = RD32(list), d = RD32(list + 4);
        if (t == 0)
            break;
        if (t == 2) {
            list = d;
            continue;
        }
        tlog(m, "SetAttrs rp 0x%08x tag %08x = %08x", QRX_A(1), t, d);
        switch (t) {
        case TT_Antialias: r->antialias = (int)d; break;
        case TT_Encoding: r->encoding = d; break;
        case TT_Screen: r->screen = d; break;
        case TT_Window: r->window = d; break;
        case TT_ColorMap: r->colormap = d; break;
        case TT_Transparency: r->transparency = (int)d; break;
        case TT_ScaleX: r->scalex = d ? (float)d / 65536.0f : 1.0f; break;
        case TT_ScaleY: r->scaley = d ? (float)d / 65536.0f : 1.0f; break;
        case TT_SoftStyle: r->softstyle = d; break;
        default: break;
        }
        list += 8;
    }
    return 0;
}

static uint32_t tt_getattrs(qrx_mos_t *m)
{
    ttfont_t *f = rp_font(QRX_A(1));
    uint32_t list = QRX_A(0), guard = 0, n = 0;
    int asc = 0, desc = 0;
    if (f)
        vmetrics_px(f, &asc, &desc);
    while (list && guard++ < 64 && qrx_mos_valid(m, list, 8)) {
        uint32_t t = RD32(list), d = RD32(list + 4), v;
        int known = 1;
        if (t == 0)
            break;
        if (t == 2) {
            list = d;
            continue;
        }
        switch (t) {
        case TT_FontAscender: case TT_FontMaxTop: case TT_FontRealAscender: case TT_FontAccentedAscender:
            v = (uint32_t)asc; break;
        case TT_FontDescender: case TT_FontMaxBottom: case TT_FontRealDescender:
            v = (uint32_t)desc; break;
        case TT_FontDesignHeight:
            v = f ? (uint32_t)f->size : 0; break;
        case TT_FontSize:
            v = f ? (uint32_t)f->size : 0; break;
        default:
            known = 0;
            v = 0;
        }
        tlog(m, "GetAttrs rp 0x%08x tag %08x -> %d%s", QRX_A(1), t, (int)v, known ? "" : " (unknown)");
        if (known && d && qrx_mos_valid(m, d, 4)) {
            WR32(d, v);
            n++;
        }
        list += 8;
    }
    return n;
}

static uint32_t tt_text(qrx_mos_t *m)
{
#ifndef __AROS__
    /* (the host build of the tests: no RastPorts, the pen moves on by the width) */
    ttfont_t *f = rp_font(QRX_A(1));
    ttrp_t *r = rp_state(QRX_A(1), 0);
    if (f && r && QRX_D(0))
        WR16(QRX_A(1) + 36, (uint16_t)(qrx_mos_rd16(m, QRX_A(1) + 36) +
                                       text_width(m, f, r, QRX_A(0), QRX_D(0))));
    return 0;
#else
    struct RastPort *rp = (struct RastPort *)qrx_mos_gui_host_rp(m, QRX_A(1));
    ttfont_t *f = rp_font(QRX_A(1));
    ttrp_t *r = rp_state(QRX_A(1), 0);
    if (!rp || !f || !r || !QRX_D(0))
        return 0;
    tlog(m, "Text rp 0x%08x count %u at %d,%d depth %d", QRX_A(1), QRX_D(0), rp->cp_x, rp->cp_y,
         rp->BitMap ? (int)GetBitMapAttr(rp->BitMap, BMA_DEPTH) : -1);
    draw_text(m, rp, f, r, QRX_A(0), QRX_D(0));
    tlog(m, "Text done, pen %d,%d", rp->cp_x, rp->cp_y);
    WR16(QRX_A(1) + 36, (uint16_t)rp->cp_x);
    WR16(QRX_A(1) + 38, (uint16_t)rp->cp_y);
    return 0;
#endif
}

static uint32_t tt_textlength(qrx_mos_t *m)
{
    ttfont_t *f = rp_font(QRX_A(1));
    tlog(m, "TextLength rp 0x%08x count %u font %s", QRX_A(1), QRX_D(0), f ? "yes" : "none");
    if (!f)
        return 0;
    return (uint32_t)text_width(m, f, rp_state(QRX_A(1), 0), QRX_A(0), QRX_D(0));
}

/* struct TextExtent: te_Width 0, te_Height 2, te_Extent (MinX 4, MinY 6, MaxX 8, MaxY 10) */
static void put_extent(qrx_mos_t *m, uint32_t te, const ttfont_t *f, int width)
{
    int asc, desc;
    if (!te || !qrx_mos_valid(m, te, 12))
        return;
    vmetrics_px(f, &asc, &desc);
    WR16(te, (uint16_t)width);
    WR16(te + 2, (uint16_t)(asc + desc));
    WR16(te + 4, 0);
    WR16(te + 6, (uint16_t)(-asc));
    WR16(te + 8, (uint16_t)(width > 0 ? width - 1 : 0));
    WR16(te + 10, (uint16_t)(desc > 0 ? desc - 1 : 0));
}

static uint32_t tt_textextent(qrx_mos_t *m)
{
    ttfont_t *f = rp_font(QRX_A(1));
    int w;
    if (!f)
        return 0;
    w = text_width(m, f, rp_state(QRX_A(1), 0), QRX_A(0), QRX_D(0));
    put_extent(m, QRX_A(2), f, w);
    return 0;
}

/* how many characters fit into width D2 (and height D3), in direction D1 (1 forward, -1 back) */
static uint32_t tt_textfit(qrx_mos_t *m)
{
    ttfont_t *f = rp_font(QRX_A(1));
    ttrp_t *r = rp_state(QRX_A(1), 0);
    uint32_t s = QRX_A(0), count = QRX_D(0), n, best = 0;
    int dir = (int32_t)QRX_D(1), maxw = (int)(uint16_t)QRX_D(2), asc, desc, w = 0;
    if (!f)
        return 0;
    vmetrics_px(f, &asc, &desc);
    if ((int)(uint16_t)QRX_D(3) < asc + desc)
        return 0;
    for (n = 1; n <= count; n++) {
        uint32_t start = dir < 0 ? s + count - n : s;
        int nw = text_width(m, f, r, start, n);
        if (nw > maxw)
            break;
        best = n;
        w = nw;
    }
    put_extent(m, QRX_A(2), f, w);
    return best;
}

/* struct TT_Pixmap: ttp_Size 0, ttp_Width 4, ttp_Height 8, ttp_Data 12 (8-bit coverage) */
static uint32_t tt_getpixmap(qrx_mos_t *m)
{
    ttfont_t *f = font_of(QRX_A(1));
    uint32_t s = QRX_A(2), count = QRX_D(0), i = 0, k, pm, data, enc = 0, list = QRX_A(0), guard = 0;
    int asc, desc, width, height, prev = -1;
    float sc, pen = 0;
    if (!f)
        return 0;
    while (list && guard++ < 64 && qrx_mos_valid(m, list, 8) && RD32(list)) {
        if (RD32(list) == TT_Encoding)
            enc = RD32(list + 4);
        list += 8;
    }
    {
        ttrp_t tmp;
        memset(&tmp, 0, sizeof(tmp));
        tmp.encoding = enc;
        tmp.scalex = 1.0f;
        width = text_width(m, f, &tmp, s, count) + 2;
    }
    vmetrics_px(f, &asc, &desc);
    height = asc + desc;
    if (width <= 0 || height <= 0)
        return 0;
    pm = qrx_mos_alloc(m, 16, 1u << 16);
    data = qrx_mos_alloc(m, (uint32_t)(width * height), 1u << 16);
    if (!pm || !data) {
        if (pm) qrx_mos_dealloc(m, pm);
        if (data) qrx_mos_dealloc(m, data);
        return 0;
    }
    sc = px_scale(f);
    for (k = 0; k < count && qrx_mos_valid(m, s + i, 1); k++) {
        uint32_t c = next_char(m, enc, s, &i, count);
        int g = qrx_ttf_glyph(f->ttf, c), w, h, gx, gy, x, y;
        uint8_t *cov;
        if (prev >= 0)
            pen += (float)qrx_ttf_kern(f->ttf, prev, g) * sc;
        cov = qrx_ttf_render(f->ttf, g, sc, f->shear, f->bold, &w, &h, &gx, &gy);
        if (cov) {
            for (y = 0; y < h; y++)
                for (x = 0; x < w; x++) {
                    int X = (int)(pen + 0.5f) + gx + x, Y = asc + gy + y;
                    if (X >= 0 && X < width && Y >= 0 && Y < height) {
                        uint32_t a = data + (uint32_t)(Y * width + X);
                        int v = qrx_mos_rd8(m, a) + cov[y * w + x];
                        qrx_mos_wr8(m, a, (uint8_t)(v > 255 ? 255 : v));
                    }
                }
            free(cov);
        }
        pen += (float)qrx_ttf_advance(f->ttf, g) * sc;
        prev = g;
    }
    WR32(pm, 16);
    WR32(pm + 4, (uint32_t)width);
    WR32(pm + 8, (uint32_t)height);
    WR32(pm + 12, data);
    return pm;
}

static uint32_t tt_freepixmap(qrx_mos_t *m)
{
    uint32_t pm = QRX_A(0);
    if (pm && qrx_mos_alloc_size(m, pm) == 16) {
        if (RD32(pm + 12))
            qrx_mos_dealloc(m, RD32(pm + 12));
        qrx_mos_dealloc(m, pm);
    }
    return 0;
}

static uint32_t tt_donerastport(qrx_mos_t *m)
{
    ttrp_t *r = rp_state(QRX_A(1), 0);
    if (r)
        memset(r, 0, sizeof(*r));
    return 0;
}

static uint32_t tt_zero(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

static const qrx_mos_func_t tt_funcs[] = {
    { -30, "TT_OpenFontA", tt_openfont, 0 },
    { -36, "TT_SetFont", tt_setfont, 0 },
    { -42, "TT_CloseFont", tt_closefont, 0 },
    { -48, "TT_Text", tt_text, 0 },
    { -54, "TT_SetAttrsA", tt_setattrs, 0 },
    { -60, "TT_GetAttrsA", tt_getattrs, 0 },
    { -66, "TT_TextLength", tt_textlength, 0 },
    { -72, "TT_TextExtent", tt_textextent, 0 },
    { -78, "TT_TextFit", tt_textfit, 0 },
    { -84, "TT_GetPixmapA", tt_getpixmap, 0 },
    { -90, "TT_FreePixmap", tt_freepixmap, 0 },
    { -96, "TT_DoneRastPort", tt_donerastport, 0 },
    { -102, "TT_AllocRequest", tt_zero, 0 },
    { -108, "TT_RequestA", tt_zero, 0 },
    { -114, "TT_FreeRequest", tt_zero, 0 },
    { -120, "TT_ObtainFamilyListA", tt_zero, 0 },
    { -126, "TT_FreeFamilyList", tt_zero, 0 },
    { -200, "", 0, 0 },
};
const qrx_mos_libdef_t qrx_mos_ttengine_lib = {
    "ttengine.library", 11, 0, 256, tt_funcs, sizeof(tt_funcs) / sizeof(tt_funcs[0])
};
