/*
 * QRXOS4: diskfont.library's outline fonts (OpenOutlineFont and the bullet calls on them).
 *
 * An AmigaOS 4 program asks for glyphs of an outline font through IDiskfont: OpenOutlineFont(name,
 * list, flags) gives a struct OutlineFont, whose olf_EEngine is handed to ESetInfo (device DPI,
 * point height, glyph code), EObtainInfo (OT_GlyphMap: a struct GlyphMap, one bit per pixel) and
 * EReleaseInfo. PuTTY draws its terminal so, with BltTemplate.
 *
 * Here the glyphs come from the host's font: the font of that name in that height when AROS has
 * it (OpenDiskFont scales a bitmap font, or an outline font of its own), else topaz. Each glyph is
 * drawn once with Text() into a one-plane bitmap and kept, as a GlyphMap in guest memory, for as
 * long as the font is open. Unicode code points beyond Latin-1 become their nearest Latin-1
 * character (the line drawing ones: - | +), else '?'.
 */
#include "qrx_os4.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __AROS__
#include <exec/types.h>
#include <graphics/gfx.h>
#include <graphics/rastport.h>
#include <graphics/text.h>
#include <proto/diskfont.h>
#include <proto/exec.h>
#include <proto/graphics.h>
#endif

#ifndef MEMF_CLEAR
#define MEMF_CLEAR (1u << 16)
#endif
#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define ARG(n) qrx_os4_arg(m, (n))

/* bullet tags (diskfont/diskfonttag.h, diskfont/oterrors.h) */
#define OT_DeviceDPI 0x80000001u
#define OT_PointHeight 0x80000008u
#define OT_GlyphCode 0x80000018u
#define OT_GlyphMap 0x80008020u
#define OTERR_Failure (-1)
#define OTERR_UnknownTag 5

#define OLF_SIZE 32u    /* OTagPath, OTagList, EngineName, Reserved, EEngine (3 pointers), UserData */
#define MAX_FONTS 8
#define NGLYPHS 256

typedef struct {
    uint32_t olf;                  /* the guest's struct OutlineFont, 0: free */
    char name[128];
    uint32_t dpi, point;           /* the last ESetInfo */
    uint32_t code;
    uint32_t size;                 /* the pixel height the glyphs were made for */
    uint32_t glyph[NGLYPHS];       /* GlyphMaps in guest memory, by Latin-1 character */
#ifdef __AROS__
    struct TextFont *tf;
#endif
} ofont_t;

static ofont_t fonts[MAX_FONTS];

static ofont_t *by_engine(qrx_mos_t *m, uint32_t ege)
{
    unsigned i;
    (void)m;
    for (i = 0; i < MAX_FONTS; i++)
        if (fonts[i].olf && fonts[i].olf + 16u == ege)
            return &fonts[i];
    return NULL;
}

static void drop_glyphs(qrx_mos_t *m, ofont_t *f)
{
    unsigned i;
    for (i = 0; i < NGLYPHS; i++)
        if (f->glyph[i]) {
            qrx_mos_dealloc(m, RD32(f->glyph[i] + 32u));
            qrx_mos_dealloc(m, f->glyph[i]);
            f->glyph[i] = 0;
        }
#ifdef __AROS__
    if (f->tf)
        CloseFont(f->tf);
    f->tf = NULL;
#endif
    f->size = 0;
}

static unsigned latin1(uint32_t c)
{
    if (c < 256u)
        return c;
    if (c == 0x2500u || c == 0x2501u || c == 0x2550u || c == 0x2014u || c == 0x2013u)
        return '-';
    if (c == 0x2502u || c == 0x2503u || c == 0x2551u)
        return '|';
    if (c >= 0x2500u && c < 0x2580u)
        return '+';
    if (c >= 0x2580u && c < 0x25A0u)
        return '#';
    if (c == 0x2018u || c == 0x2019u)
        return '\'';
    if (c == 0x201Cu || c == 0x201Du)
        return '"';
    if (c == 0x20ACu)
        return 0xA4u;
    return '?';
}

#ifdef __AROS__
/* the glyph of character ch as a GlyphMap in guest memory, 0 when it cannot be made */
static uint32_t make_glyph(qrx_mos_t *m, ofont_t *f, unsigned ch)
{
    struct RastPort rp;
    struct BitMap *bm;
    UBYTE c = (UBYTE)ch;
    uint32_t w, h, mod, g, bits, x, y;
    if (!GfxBase)
        return 0;
    if (!f->tf) {
        struct TextAttr ta;
        char fn[140];
        size_t n = strlen(f->name);
        snprintf(fn, sizeof(fn), "%s%s", f->name, n > 5 && !strcmp(f->name + n - 5, ".font") ? "" : ".font");
        /* only fonts as designed: diskfont's scaling of a bitmap font (topaz 8 to PuTTY's 11)
         * crashed in QRX OS One 64; else the nearest one in memory, else topaz 8 */
        qrx_mos_log(m, "outline font %s/%u: opening the host's %s", f->name, f->size, fn);
        ta.ta_Name = (STRPTR)fn;
        ta.ta_YSize = (UWORD)f->size;
        ta.ta_Style = 0;
        ta.ta_Flags = FPF_DESIGNED;
        f->tf = DiskfontBase ? OpenDiskFont(&ta) : NULL;
        if (!f->tf) {
            ta.ta_Flags = 0;
            f->tf = OpenFont(&ta);
        }
        if (!f->tf) {
            ta.ta_Name = (STRPTR)"topaz.font";
            ta.ta_YSize = 8;
            f->tf = OpenFont(&ta);
        }
        if (!f->tf)
            return 0;
        qrx_mos_log(m, "outline font %s/%u: drawn with %s/%u", f->name, f->size,
                    f->tf->tf_Message.mn_Node.ln_Name ? (const char *)f->tf->tf_Message.mn_Node.ln_Name : "?",
                    f->tf->tf_YSize);
    }
    InitRastPort(&rp);
    SetFont(&rp, f->tf);
    w = (uint32_t)TextLength(&rp, (CONST_STRPTR)&c, 1);
    if (w == 0 || w > 256u)
        w = f->tf->tf_XSize ? f->tf->tf_XSize : 8u;
    h = f->tf->tf_YSize;
    bm = AllocBitMap(w, h, 1, BMF_CLEAR, NULL);
    if (!bm)
        return 0;
    rp.BitMap = bm;
    SetAPen(&rp, 1);
    SetDrMd(&rp, JAM1);
    Move(&rp, 0, f->tf->tf_Baseline);
    Text(&rp, (CONST_STRPTR)&c, 1);
    mod = ((w + 15u) / 16u) * 2u;
    g = qrx_mos_alloc(m, 36, MEMF_CLEAR);
    bits = qrx_mos_alloc(m, mod * h + 2u, MEMF_CLEAR);
    if (!g || !bits) {
        FreeBitMap(bm);
        return 0;
    }
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++)
            if (ReadPixel(&rp, (LONG)x, (LONG)y))
                m->mem[bits + y * mod + x / 8u] |= (uint8_t)(0x80u >> (x & 7u));
    FreeBitMap(bm);
    WR16(g + 0, mod);                       /* glm_BMModulo */
    WR16(g + 2, h);                         /* glm_BMRows */
    WR16(g + 4, 0);                         /* glm_BlackLeft */
    WR16(g + 6, 0);                         /* glm_BlackTop */
    WR16(g + 8, w);                         /* glm_BlackWidth */
    WR16(g + 10, h);                        /* glm_BlackHeight */
    WR32(g + 12, 0);                        /* glm_XOrigin */
    WR32(g + 16, (uint32_t)f->tf->tf_Baseline << 16);   /* glm_YOrigin */
    WR16(g + 20, 0);                        /* glm_X0, Y0: the origin in the bitmap */
    WR16(g + 22, f->tf->tf_Baseline);
    WR16(g + 24, w);                        /* glm_X1, Y1 */
    WR16(g + 26, f->tf->tf_Baseline);
    WR32(g + 28, w << 16);                  /* glm_Width (advance) */
    WR32(g + 32, bits);                     /* glm_BitMap */
    return g;
}
#else
static uint32_t make_glyph(qrx_mos_t *m, ofont_t *f, unsigned ch)
{
    (void)m;
    (void)f;
    (void)ch;
    return 0;   /* no font on the host build */
}
#endif

/* Text() into a bitmap of QRXOS4's: the n characters at s in the guest font gtf (the host's
 * font behind it, else topaz 8) as one byte per pixel in *mask (malloc'd, w * h), with the
 * baseline; the style bits are graphics' FSF_ ones. 0 when nothing can be drawn. */
#ifdef __AROS__
extern void *qrx_mos_gui_host_font(qrx_mos_t *m, uint32_t gtf);
int qrx_os4_font_text(qrx_mos_t *m, uint32_t gtf, const uint8_t *s, unsigned n, unsigned style,
                      uint8_t **mask, unsigned *w, unsigned *h, unsigned *base)
{
    static struct TextFont *topaz;
    struct TextFont *tf = (struct TextFont *)qrx_mos_gui_host_font(m, gtf);
    struct RastPort rp;
    struct BitMap *bm;
    unsigned x, y, bw, bh, pad;
    uint8_t *mk;
    if (!GfxBase || !n || n > 1024u)
        return 0;
    if (!tf) {
        if (!topaz) {
            struct TextAttr ta = { (STRPTR)"topaz.font", 8, 0, 0 };
            topaz = OpenFont(&ta);
        }
        tf = topaz;
    }
    if (!tf)
        return 0;
    InitRastPort(&rp);
    SetFont(&rp, tf);
    SetSoftStyle(&rp, style & 7u, 7u);
    bw = (unsigned)TextLength(&rp, (CONST_STRPTR)s, n);
    bh = tf->tf_YSize;
    if (!bw || bw > 8192u || !bh)
        return 0;
    /* Text() on a RastPort without a layer is not clipped: italic and bold reach past
     * TextLength, kerning before the start; a narrow bitmap let them write over the memory next
     * to it (Amelinium's headings broke a window's gadget list). A margin of the font's height on
     * both sides, drawn at pad, the mask read from there. */
    pad = bh + 16u;
    if (!(bm = AllocBitMap(bw + 2u * pad, bh, 1, BMF_CLEAR, NULL)))
        return 0;
    if (!(mk = (uint8_t *)calloc(bw, bh))) {
        FreeBitMap(bm);
        return 0;
    }
    rp.BitMap = bm;
    SetAPen(&rp, 1);
    SetDrMd(&rp, JAM1);
    Move(&rp, (WORD)pad, tf->tf_Baseline);
    Text(&rp, (CONST_STRPTR)s, n);
    for (y = 0; y < bh; y++)
        for (x = 0; x < bw; x++)
            mk[y * bw + x] = ReadPixel(&rp, (LONG)(x + pad), (LONG)y) != 0;
    FreeBitMap(bm);
    *mask = mk;
    *w = bw;
    *h = bh;
    *base = tf->tf_Baseline;
    return 1;
}

/* TextLength() of the same: the width Text() above draws */
unsigned qrx_os4_font_length(qrx_mos_t *m, uint32_t gtf, const uint8_t *s, unsigned n, unsigned style)
{
    struct TextFont *tf = (struct TextFont *)qrx_mos_gui_host_font(m, gtf);
    struct RastPort rp;
    if (!GfxBase || !n || n > 1024u)
        return 0;
    if (!tf) {
        struct TextAttr ta = { (STRPTR)"topaz.font", 8, 0, 0 };
        if (!(tf = OpenFont(&ta)))
            return 0;
        CloseFont(tf);              /* (topaz stays in memory, a ROM font) */
    }
    InitRastPort(&rp);
    SetFont(&rp, tf);
    SetSoftStyle(&rp, style & 7u, 7u);
    return (unsigned)TextLength(&rp, (CONST_STRPTR)s, n);
}
#else
unsigned qrx_os4_font_length(qrx_mos_t *m, uint32_t gtf, const uint8_t *s, unsigned n, unsigned style)
{
    (void)m; (void)gtf; (void)s; (void)style;
    return n * 8u;
}
int qrx_os4_font_text(qrx_mos_t *m, uint32_t gtf, const uint8_t *s, unsigned n, unsigned style,
                      uint8_t **mask, unsigned *w, unsigned *h, unsigned *base)
{
    (void)m; (void)gtf; (void)s; (void)n; (void)style; (void)mask; (void)w; (void)h; (void)base;
    return 0;   /* no font on the host build */
}
#endif

/* the tag list of ESetInfoA(ege, tags), or of ESetInfo(ege, tag, ...) */
static uint32_t tags_of(qrx_mos_t *m, const char *name)
{
    return name[strlen(name) - 1] == 'A' ? ARG(2) : qrx_os4_varargs(m);
}

int qrx_os4_font_method(qrx_mos_t *m, const char *name, uint32_t *r)
{
    if (!strcmp(name, "OpenOutlineFont")) {
        /* (name, list, flags) */
        uint32_t gname = ARG(1), olf;
        unsigned i;
        for (i = 0; i < MAX_FONTS && fonts[i].olf; i++)
            ;
        *r = 0;
        if (i == MAX_FONTS || !gname)
            return 1;
#ifndef __AROS__
        return 1;
#endif
        olf = qrx_mos_alloc(m, OLF_SIZE, MEMF_CLEAR);
        if (!olf)
            return 1;
        memset(&fonts[i], 0, sizeof(fonts[i]));
        qrx_mos_str(m, gname, fonts[i].name, sizeof(fonts[i].name));
        fonts[i].olf = olf;
        fonts[i].dpi = 72u | (72u << 16);
        fonts[i].point = 11u << 16;
        WR32(olf + 0, gname);
        WR32(olf + 8, qrx_mos_perm_str(m, "qrxos4"));
        WR32(olf + 16, olf);                /* ege_BulletBase: anything not NULL */
        WR32(olf + 20, olf);                /* ege_GlyphEngine */
        *r = olf;
        return 1;
    }
    if (!strcmp(name, "CloseOutlineFont")) {
        uint32_t olf = ARG(1);
        unsigned i;
        for (i = 0; i < MAX_FONTS; i++)
            if (olf && fonts[i].olf == olf) {
                drop_glyphs(m, &fonts[i]);
                qrx_mos_dealloc(m, olf);
                fonts[i].olf = 0;
            }
        *r = 0;
        return 1;
    }
    if (!strncmp(name, "ESetInfo", 8) || !strncmp(name, "EObtainInfo", 11) || !strncmp(name, "EReleaseInfo", 12)) {
        ofont_t *f = by_engine(m, ARG(1));
        uint32_t tags = tags_of(m, name), g = 0, err = 0;
        int set = name[1] == 'S', obtain = name[1] == 'O';
        if (!f) {
            *r = (uint32_t)OTERR_Failure;
            return 1;
        }
        while (tags && g++ < 64) {
            uint32_t t = RD32(tags), d = RD32(tags + 4);
            if (t == 0)
                break;
            if (t == 2) {   /* TAG_MORE */
                tags = d;
                continue;
            }
            if (t == 1 || t == 3) {   /* TAG_IGNORE, TAG_SKIP */
                tags += 8u * (t == 3 ? d + 1u : 1u);
                continue;
            }
            if (set) {
                if (t == OT_DeviceDPI)
                    f->dpi = d;
                else if (t == OT_PointHeight)
                    f->point = d;
                else if (t == OT_GlyphCode)
                    f->code = d;
            } else if (t == OT_GlyphMap) {
                if (obtain && d) {
                    uint32_t ydpi = f->dpi & 0xFFFFu ? f->dpi & 0xFFFFu : 72u;
                    uint32_t size = (uint32_t)(((uint64_t)f->point * ydpi / 72u + 0x8000u) >> 16);
                    unsigned ch = latin1(f->code);
                    if (size < 4u)
                        size = 4u;
                    if (size != f->size) {
                        drop_glyphs(m, f);
                        f->size = size;
                    }
                    if (!f->glyph[ch])
                        f->glyph[ch] = make_glyph(m, f, ch);
                    WR32(d, f->glyph[ch]);
                    if (!f->glyph[ch])
                        err = (uint32_t)OTERR_Failure;
                }
                /* EReleaseInfo: the glyph stays until the font is closed */
            } else if (obtain)
                err = OTERR_UnknownTag;
            tags += 8;
        }
        *r = err;
        return 1;
    }
    return 0;
}
