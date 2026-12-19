/*
 * QRXOS4: ReAction, the GUI classes of AmigaOS 4 (window.class, layout.gadget, button.gadget,
 * string.gadget, listbrowser.gadget, chooser.gadget, clicktab.gadget, label.image, ...).
 *
 * The classes are BOOPSI classes of qrx_os4_boopsi.c (public, under gadgetclass, imageclass or
 * rootclass); their state is kept here, by object. A window object opens an intuition window
 * (the AROS one in QRX OS One 64, the headless one on the host) of the size its layout needs,
 * draws all its gadgets into a chunky picture in guest memory with the font of qrx_os4_font.h
 * and writes it into the window (WritePixelArray); WM_HANDLEINPUT turns the window's IDCMP
 * messages into the WMHI_ results: gadget-up of buttons, check boxes, choosers (each click the
 * next label), list browsers, click tabs, scrollers; string gadgets edit with the keyboard.
 * requester.class answers with its first button (there is no one to ask in a test).
 */
#include "qrx_os4.h"
#include "qrx_os4_font.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MEMF_CLEAR (1u << 16)
#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define RD16(a) qrx_mos_rd16(m, (a))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define RD8(a) qrx_mos_rd8(m, (a))
#define ARG(n) qrx_os4_arg(m, (n))

#define TU 0x80000000u
#define OM_NEW 0x101u
#define OM_DISPOSE 0x102u
#define OM_SET 0x103u
#define OM_GET 0x104u
#define OM_UPDATE 0x108u
#define GA_Dummy (TU + 0x30000u)
#define GA_Left (GA_Dummy + 1)
#define GA_Top (GA_Dummy + 3)
#define GA_Width (GA_Dummy + 5)
#define GA_Height (GA_Dummy + 7)
#define GA_Text (GA_Dummy + 9)
#define GA_Image (GA_Dummy + 10)
#define GA_Disabled (GA_Dummy + 14)
#define GA_ID (GA_Dummy + 16)
#define GA_UserData (GA_Dummy + 17)
#define GA_Selected (GA_Dummy + 19)
#define GA_ReadOnly (GA_Dummy + 41)
#define RD (TU + 0x5000000u)
#define WINDOW_Dummy (RD + 0x25000u)
#define LAYOUT_Dummy (RD + 0x7000u)
#define CHILD_Dummy (LAYOUT_Dummy + 0x100u)
#define PAGE_Dummy (LAYOUT_Dummy + 0x200u)
#define BUTTON_Dummy (TU + 0x04000000u)
#define CHECKBOX_Dummy (RD + 0x11000u)
#define CHOOSER_Dummy (RD + 0x1000u)
#define CLICKTAB_Dummy (RD + 0x27000u)
#define LABEL_Dummy (RD + 0x6000u)
#define INTEGER_Dummy (RD + 0x2000u)
#define SCROLLER_Dummy (RD + 0x5000u)
#define FUELGAUGE_Dummy (RD + 0x12000u)
#define GETFILE_Dummy (RD + 0x60000u)
#define SPACE_Dummy (RD + 0x9000u)
#define SLIDER_Dummy (RD + 0x28000u)
#define RADIOBUTTON_Dummy (RD + 0x14000u)
#define LISTBROWSER_Dummy (RD + 0x3000u)
#define REQ_Dummy (RD + 0x45000u)
#define STRINGA_Dummy (TU + 0x32000u)
#define TEXTEDITOR_Dummy (RD + 0x26000u)
#define GM_TEXTEDITOR_ARexxCmd 0x45023u
#define GM_TEXTEDITOR_ClearText 0x45024u
#define GM_TEXTEDITOR_ExportText 0x45025u
#define GM_TEXTEDITOR_InsertText 0x45026u
#define GM_TEXTEDITOR_BlockInfo 0x45030u
#define GM_TEXTEDITOR_AddChangeListener 0x45031u
#define CNA_Dummy (TU + 0x5001500u)
#define LBNA_Dummy (TU + 0x5003500u)
#define TNA_Dummy (TU + 0x5003000u)

#define WM_HANDLEINPUT 0x570001u
#define WM_OPEN 0x570002u
#define WM_CLOSE 0x570003u
#define WM_ICONIFY 0x570005u
#define WM_RETHINK 0x570006u
#define RM_OPENREQ 0x650001u
#define WMHI_CLOSEWINDOW (1u << 16)
#define WMHI_GADGETUP (2u << 16)
#define WMHI_INACTIVE (3u << 16)
#define WMHI_ACTIVE (4u << 16)
#define WMHI_NEWSIZE (5u << 16)
#define WMHI_MENUPICK (6u << 16)
#define WMHI_RAWKEY (11u << 16)
#define WMHI_VANILLAKEY (12u << 16)

enum {
    R_WINDOW, R_LAYOUT, R_PAGE, R_BUTTON, R_LABEL, R_STRING, R_INTEGER, R_CHECKBOX, R_CHOOSER,
    R_LISTBROWSER, R_CLICKTAB, R_SPACE, R_SCROLLER, R_SLIDER, R_FUELGAUGE, R_GETFILE, R_RADIO,
    R_TEXTEDITOR, R_BITMAP, R_GLYPH, R_BEVEL, R_REQUESTER, R_OTHERGADGET, R_OTHERIMAGE, R_MENU,
    R_FOREIGN,                     /* a gadget or image of the program's own class (MakeClass) */
    R_SPEEDBAR,
    R_COUNT
};
static const char *const kind_name[R_COUNT] = {
    "window", "layout", "page", "button", "label", "string", "integer", "checkbox", "chooser",
    "listbrowser", "clicktab", "space", "scroller", "slider", "fuelgauge", "getfile", "radio",
    "texteditor", "bitmap", "glyph", "bevel", "requester", "othergadget", "otherimage", "menu", "foreign", "speedbar"
};

static const struct { const char *id; int super; int kind; const char *lib; } rclasses[] = {
    { "window.class", 0, R_WINDOW, "window" },
    { "layout.gadget", 1, R_LAYOUT, "layout" },
    { "page.gadget", 1, R_PAGE, "" },
    { "button.gadget", 1, R_BUTTON, "button" },
    { "label.image", 2, R_LABEL, "label" },
    { "string.gadget", 1, R_STRING, "string" },
    { "integer.gadget", 1, R_INTEGER, "integer" },
    { "checkbox.gadget", 1, R_CHECKBOX, "checkbox" },
    { "chooser.gadget", 1, R_CHOOSER, "chooser" },
    { "listbrowser.gadget", 1, R_LISTBROWSER, "listbrowser" },
    { "clicktab.gadget", 1, R_CLICKTAB, "clicktab" },
    { "space.gadget", 1, R_SPACE, "space" },
    { "scroller.gadget", 1, R_SCROLLER, "scroller" },
    { "slider.gadget", 1, R_SLIDER, "slider" },
    { "gradientslider.gadget", 1, R_SLIDER, "gradientslider" },
    { "fuelgauge.gadget", 1, R_FUELGAUGE, "fuelgauge" },
    { "getfile.gadget", 1, R_GETFILE, "getfile" },
    { "radiobutton.gadget", 1, R_RADIO, "radiobutton" },
    { "texteditor.gadget", 1, R_TEXTEDITOR, "texteditor" },
    { "bitmap.image", 2, R_BITMAP, "bitmap" },
    { "glyph.image", 2, R_GLYPH, "glyph" },
    { "bevel.image", 2, R_BEVEL, "bevel" },
    { "requester.class", 0, R_REQUESTER, "requester" },
    { "getfont.gadget", 1, R_GETFILE, "getfont" },
    { "getscreenmode.gadget", 1, R_GETFILE, "getscreenmode" },
    { "getcolor.gadget", 1, R_OTHERGADGET, "getcolor" },
    { "palette.gadget", 1, R_OTHERGADGET, "palette" },
    { "speedbar.gadget", 1, R_SPEEDBAR, "speedbar" },
    { "virtual.gadget", 1, R_OTHERGADGET, "virtual" },
    { "partition.gadget", 1, R_OTHERGADGET, "partition" },
    { "datebrowser.gadget", 1, R_OTHERGADGET, "datebrowser" },
    { "colorwheel.gadget", 1, R_OTHERGADGET, "colorwheel" },
    { "sketchboard.gadget", 1, R_OTHERGADGET, "sketchboard" },
    { "filler.image", 2, R_OTHERIMAGE, "filler" },
    { "drawlist.image", 2, R_OTHERIMAGE, "drawlist" },
    { "penmap.image", 2, R_OTHERIMAGE, "penmap" },
    { "menuclass", 0, R_MENU, "" },
    { "arexx.class", 0, R_MENU, "arexx" },          /* no ARexx here: a port nobody writes to */                /* AmigaOS 4.1's BOOPSI menus: kept, not shown */
};
#define NRCLASSES (sizeof(rclasses) / sizeof(rclasses[0]))

#define MAX_CHILD 96
#define MAX_TEXT 1024

typedef struct robj {
    uint32_t obj;
    int kind;
    uint32_t id, userdata;
    uint32_t text;                 /* guest string (GA_Text, LABEL_Text, CHOOSER_Title...) */
    uint32_t image;                /* GA_Image: a label.image whose text a button shows */
    int disabled, selected, readonly;
    /* layout and page */
    int orient, bevel, inner, outer, even;
    uint32_t label;                /* LAYOUT_Label */
    uint32_t child[MAX_CHILD], clabel[MAX_CHILD];
    int cwx[MAX_CHILD], cwy[MAX_CHILD], cminw[MAX_CHILD], cminh[MAX_CHILD], cmaxw[MAX_CHILD], cmaxh[MAX_CHILD];
    int nchild, page;
    /* placed rectangle, window inner coordinates */
    int x, y, w, h;
    /* string and integer */
    char buf[MAX_TEXT];
    uint32_t gbuf;                 /* the text for STRINGA_TextVal, in guest memory */
    int maxchars, cursor;
    int32_t number, nmin, nmax;
    /* chooser, clicktab, listbrowser, radio: an exec List of nodes or a string array */
    uint32_t list, array;
    int active;
    uint32_t colinfo, pagegroup;
    int top, showsel, titles, relevent;
    uint32_t last_click_ms;
    /* scroller, slider, fuelgauge */
    int32_t stop, stotal, svisible, level, lmin, lmax;
    int spacew, spaceh;
    int appdraw;                   /* space: the program asked for its box and draws there itself */
    int rawonly;                   /* window: the program's WA_IDCMP has RAWKEY, not VANILLAKEY */
    uint32_t menuparent;           /* menuclass: the object it was added to (MA_Parent) */
    /* window */
    uint32_t layout, title, wtags, win, menustrip, appport, sharedport;
    uint32_t wa[32][2]; int nwa;   /* the program's WA_ tags (border gadgets, title...) */
    int pos, open, wl, wt, ww, wh, wx0, wy0;
    uint32_t canvas, cw, ch;
    struct robj *focus, *pressed;
    uint32_t parentwin;            /* for gadgets: the window object they are in */
    /* requester */
    uint32_t body, gadgets, varargs;   /* requester: REQ_BodyText, REQ_GadgetText, REQ_VarArgs */
    /* R_FOREIGN: an image (else a gadget), the box its GM_LAYOUT saw; windows: their GadgetInfo,
     * the input event for GM_HANDLEINPUT and the foreign gadget that has the input */
    int fimage, fx, fy, fw, fh;
    uint32_t gi, ie, fg;
    /* space.gadget: SPACE_RenderHook, the IBox SPACE_AreaBox hands out, the click's place in it */
    uint32_t shook, sbox;
    int smx, smy;
    uint32_t ihook, ihookbits;     /* windows: WINDOW_IDCMPHook and the IDCMP classes it wants */
    int dumped_w, dumped_h;        /* (QRX_REACTION_TREE) */
    int full_next;                 /* windows: the next render is a whole refresh (open, size, refresh) */
    int sdirty;                    /* a space with a render hook: cleared and its hook called this time */
    const uint8_t *pix;            /* bitmap.image: its picture (A,R,G,B bytes, shared cache) */
    int pw, ph;
} robj_t;

#define MAX_ROBJ 4096
static robj_t *robjs[MAX_ROBJ];

static robj_t *R(uint32_t obj)
{
    unsigned i;
    for (i = 0; obj && i < MAX_ROBJ; i++)
        if (robjs[i] && robjs[i]->obj == obj)
            return robjs[i];
    return NULL;
}

static robj_t *r_new(uint32_t obj, int kind)
{
    unsigned i;
    for (i = 0; i < MAX_ROBJ; i++)
        if (!robjs[i]) {
            robj_t *r = (robj_t *)calloc(1, sizeof(robj_t));
            if (!r)
                return NULL;
            r->obj = obj;
            r->kind = kind;
            r->orient = 0;
            r->inner = 4;
            r->outer = 4;
            r->nmax = 0x7FFFFFFF;
            r->nmin = (int32_t)0x80000000;
            r->active = 0;
            r->showsel = 1;
            r->lmax = 100;
            r->maxchars = MAX_TEXT - 1;
            robjs[i] = r;
            return r;
        }
    return NULL;
}

static void r_free(robj_t *r)
{
    unsigned i;
    for (i = 0; i < MAX_ROBJ; i++)
        if (robjs[i] == r)
            robjs[i] = NULL;
    free(r);
}

static void req_format(qrx_mos_t *m, char *b, size_t size, uint32_t args);
static void gstr(qrx_mos_t *m, uint32_t g, char *out, size_t n)
{
    if (!g || g == 0xFFFFFFFFu || !qrx_mos_valid(m, g, 1)) {
        out[0] = 0;
        return;
    }
    qrx_mos_str(m, g, out, n);
}

/* -------------------------------------------------------------------- the picture */

#define C_BG 0xFFC9CBCEu
#define C_SHINE 0xFFF4F5F6u
#define C_SHADOW 0xFF7C7F84u
#define C_DARK 0xFF55585Du
#define C_TEXT 0xFF101214u
#define C_DIS 0xFF8A8D91u
#define C_FIELD 0xFFFFFFFFu
#define C_SEL 0xFF3B6FB6u
#define C_SELTEXT 0xFFFFFFFFu
#define C_FILL 0xFF4A86D0u

typedef struct {
    qrx_mos_t *m;
    uint32_t px, w, h;             /* guest ARGB */
    int cx0, cy0, cx1, cy1;        /* clip, inclusive-exclusive */
} cv_t;

static void pset(cv_t *c, int x, int y, uint32_t col)
{
    qrx_mos_t *m = c->m;
    if (x < c->cx0 || y < c->cy0 || x >= c->cx1 || y >= c->cy1)
        return;
    WR32(c->px + ((uint32_t)y * c->w + (uint32_t)x) * 4u, col);
}

static uint32_t mix(uint32_t a, uint32_t b, unsigned t)          /* t 0..255 towards b */
{
    uint32_t o = 0xFF000000u, k;
    for (k = 0; k < 24; k += 8)
        o |= ((((a >> k) & 0xFF) * (255u - t) + ((b >> k) & 0xFF) * t) / 255u) << k;
    return o;
}

static void fill(cv_t *c, int x, int y, int w, int h, uint32_t col)
{
    qrx_mos_t *m = c->m;
    int x0 = x < c->cx0 ? c->cx0 : x, y0 = y < c->cy0 ? c->cy0 : y;
    int x1 = x + w > c->cx1 ? c->cx1 : x + w, y1 = y + h > c->cy1 ? c->cy1 : y + h, i, j;
    for (j = y0; j < y1; j++) {
        uint32_t row = c->px + (uint32_t)j * c->w * 4u;
        for (i = x0; i < x1; i++)
            WR32(row + (uint32_t)i * 4u, col);
    }
}

static void vgrad(cv_t *c, int x, int y, int w, int h, uint32_t top, uint32_t bot)
{
    int j;
    for (j = 0; j < h; j++)
        fill(c, x, y + j, w, 1, mix(top, bot, h > 1 ? (unsigned)(j * 255 / (h - 1)) : 0));
}

static void frame(cv_t *c, int x, int y, int w, int h, uint32_t tl, uint32_t br)
{
    fill(c, x, y, w, 1, tl);
    fill(c, x, y, 1, h, tl);
    fill(c, x, y + h - 1, w, 1, br);
    fill(c, x + w - 1, y, 1, h, br);
}

static int glyph_of(unsigned char ch)
{
    return ch < 32 ? 0 : ch - 32;
}

static int plain_text; /* 1 while drawing list entries: '_' is an ordinary letter there */

static int text_w(const char *s)
{
    int w = 0;
    for (; *s; s++)
        if (*s != '_' || plain_text)
            w += qrx_font_g[glyph_of((unsigned char)*s)].adv;
    return w;
}

/* draws s with its top at y; '_' underlines the next letter (ReAction's key marks) */
static int text(cv_t *c, int x, int y, const char *s, uint32_t col)
{
    qrx_mos_t *m = c->m;
    int under = 0;
    for (; *s; s++) {
        int g, i, j;
        if (*s == '_' && !under && !plain_text) {
            under = 1;
            continue;
        }
        g = glyph_of((unsigned char)*s);
        for (j = 0; j < QRX_FONT_H; j++)
            for (i = 0; i < qrx_font_g[g].w; i++) {
                unsigned a = qrx_font_px[qrx_font_g[g].off + (unsigned)(j * qrx_font_g[g].w + i)];
                int px = x + qrx_font_g[g].x + i, py = y + j;
                if (a && px >= c->cx0 && py >= c->cy0 && px < c->cx1 && py < c->cy1) {
                    uint32_t at = c->px + ((uint32_t)py * c->w + (uint32_t)px) * 4u;
                    WR32(at, mix(RD32(at), col, a));
                }
            }
        if (under) {
            fill(c, x, y + QRX_FONT_ASCENT + 1, qrx_font_g[g].adv, 1, col);
            under = 0;
        }
        x += qrx_font_g[g].adv;
    }
    return x;
}

static void text_in(cv_t *c, int x, int y, int w, int h, const char *s, uint32_t col, int center)
{
    int tw = text_w(s), sx0 = c->cx0, sx1 = c->cx1;
    int tx = center ? x + (w - tw) / 2 : x;
    if (c->cx0 < x) c->cx0 = x;
    if (c->cx1 > x + w) c->cx1 = x + w;
    text(c, tx, y + (h - QRX_FONT_H) / 2, s, col);
    c->cx0 = sx0;
    c->cx1 = sx1;
}

static void bevel_out(cv_t *c, int x, int y, int w, int h)
{
    frame(c, x, y, w, h, C_SHINE, C_SHADOW);
}

static void bevel_in(cv_t *c, int x, int y, int w, int h)
{
    frame(c, x, y, w, h, C_SHADOW, C_SHINE);
}

/* bitmap.image's BITMAP_SourceFile: PNG, JPEG or ILBM read once, kept by name */
uint8_t *qrx_os4_png_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h);
uint8_t *qrx_os4_jpeg_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h);
uint8_t *qrx_os4_ilbm_decode(const uint8_t *d, size_t n, uint32_t *w, uint32_t *h);

static const uint8_t *load_picture(qrx_mos_t *m, uint32_t gname, int *pw, int *ph)
{
    static struct { char name[256]; uint8_t *pix; uint32_t w, h; } cache[128];
    static int ncache;
    char name[256], host[1024];
    uint8_t *d = NULL, *pix = NULL;
    uint32_t w = 0, h = 0;
    long n;
    FILE *f;
    int k;
    *pw = *ph = 0;
    if (!gname)
        return NULL;
    gstr(m, gname, name, sizeof(name));
    for (k = 0; k < ncache; k++)
        if (!strcmp(cache[k].name, name)) {
            *pw = (int)cache[k].w;
            *ph = (int)cache[k].h;
            return cache[k].pix;
        }
    if (qrx_mos_host_path(m, name, host, sizeof(host)) && (f = fopen(host, "rb")) != NULL) {
        if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) > 8 && n < (64L << 20) && fseek(f, 0, SEEK_SET) == 0 &&
            (d = malloc((size_t)n)) != NULL && fread(d, 1, (size_t)n, f) == (size_t)n) {
            if (d[0] == 0x89 && d[1] == 'P')
                pix = qrx_os4_png_decode(d, (size_t)n, &w, &h);
            else if (d[0] == 0xFF && d[1] == 0xD8)
                pix = qrx_os4_jpeg_decode(d, (size_t)n, &w, &h);
            else if (!memcmp(d, "FORM", 4))
                pix = qrx_os4_ilbm_decode(d, (size_t)n, &w, &h);
        }
        free(d);
        fclose(f);
    }
    if (getenv("QRX_REACTION_LOG"))
        qrx_mos_log(m, "ReAction: bitmap.image %s: %s", name, pix ? "loaded" : "not loaded");
    if (pix && (w > 4096 || h > 4096)) {
        free(pix);
        pix = NULL;
    }
    if (ncache < 128) {                     /* (a miss is kept too: not looked for again) */
        snprintf(cache[ncache].name, sizeof(cache[ncache].name), "%s", name);
        cache[ncache].pix = pix;
        cache[ncache].w = pix ? w : 0;
        cache[ncache].h = pix ? h : 0;
        ncache++;
    }
    if (!pix)
        return NULL;
    *pw = (int)w;
    *ph = (int)h;
    return pix;
}

static void blit_argb(cv_t *c, int x, int y, const uint8_t *pix, int w, int h, int ghost)
{
    qrx_mos_t *m = c->m;
    int i, j;
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++) {
            const uint8_t *p = pix + ((size_t)j * (size_t)w + (size_t)i) * 4u;
            uint32_t col = (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3], a = p[0], bg;
            int px = x + i, py = y + j;
            if (!a || px < c->cx0 || py < c->cy0 || px >= c->cx1 || py >= c->cy1)
                continue;
            if (ghost)
                a /= 3;
            bg = RD32(c->px + ((uint32_t)py * c->w + (uint32_t)px) * 4u);
            pset(c, px, py, a == 255 ? (0xFF000000u | col) : mix(bg, col, a));
        }
}

static void button_face(cv_t *c, int x, int y, int w, int h, int pressed)
{
    if (w < 3 || h < 3)
        return;
    vgrad(c, x + 1, y + 1, w - 2, h - 2, pressed ? 0xFFB4B7BBu : 0xFFF1F2F3u, pressed ? 0xFFD6D8DAu : 0xFFC3C6CAu);
    frame(c, x, y, w, h, 0xFF8E9196u, 0xFF6D7075u);
    fill(c, x, y, 1, 1, C_BG);
    fill(c, x + w - 1, y, 1, 1, C_BG);
    fill(c, x, y + h - 1, 1, 1, C_BG);
    fill(c, x + w - 1, y + h - 1, 1, 1, C_BG);
}

/* -------------------------------------------------------------------- sizes and places */

#define LINE_H (QRX_FONT_H + 2)


static void label_text(qrx_mos_t *m, robj_t *r, char *out, size_t n)
{
    if (r && !r->text && r->image && R(r->image) && R(r->image) != r) {
        gstr(m, R(r->image)->text, out, n);
        return;
    }
    gstr(m, r ? r->text : 0, out, n);
}

static int label_lines(const char *s, int *maxw)
{
    int lines = 1, w = 0;
    char tmp[MAX_TEXT];
    const char *p = s;
    *maxw = 0;
    while (*p) {
        const char *e = strchr(p, '\n');
        size_t l = e ? (size_t)(e - p) : strlen(p);
        if (l >= sizeof(tmp))
            l = sizeof(tmp) - 1;
        memcpy(tmp, p, l);
        tmp[l] = 0;
        w = text_w(tmp);
        if (w > *maxw)
            *maxw = w;
        if (!e)
            break;
        p = e + 1;
        lines++;
    }
    return lines;
}

static uint32_t list_first(qrx_mos_t *m, uint32_t list)
{
    uint32_t n;
    if (!list || list == 0xFFFFFFFFu || !qrx_mos_valid(m, list, 12))
        return 0;
    n = RD32(list);
    return n && RD32(n) ? n : 0;
}

static uint32_t list_next(qrx_mos_t *m, uint32_t n)
{
    uint32_t s = RD32(n);
    return s && RD32(s) ? s : 0;
}

static int list_count(qrx_mos_t *m, uint32_t list)
{
    int k = 0;
    uint32_t n;
    for (n = list_first(m, list); n && k < 100000; n = list_next(m, n))
        k++;
    return k;
}

/* the nodes of choosers, click tabs and radio buttons: struct Node, the text at 16 */
#define NODE_TEXT 16u
#define NODE_FLAGS 20u
#define NODE_NUM 24u
#define NODE_USER 28u
#define SBN_IMAGE 32u                  /* speedbar nodes: SBNA_Image */
#define SBN_STATE 36u                  /* 1 disabled, 2 spacer, 4 separator */
#define SBNA_UserData 0x80010005u
#define SBNA_Image 0x80010009u
#define SBNA_Disabled 0x8001000Fu
#define SBNA_Text 0x80010010u
#define SBNA_Spacer 0x80010011u
#define SBNA_Separator 0x80010012u
#define RBNA_UserData 0x80020001u
#define RBNA_Label 0x80020002u
#define RBNA_Disabled 0x80020004u
#define SPEEDBAR_Buttons 0x85013001u
#define BITMAP_SourceFile 0x85019001u
/* list browser nodes: struct Node, columns at 16, flags 20, user data 24, then per column
 * { text, flags } from 32 */
#define LBN_COLS 16u
#define LBN_FLAGS 20u
#define LBN_USER 24u
#define LBN_COL0 32u
#define CI_SIZE 10u /* struct ColumnInfo, packed as in the OS4 SDK */
#define LBNF_SELECTED 1u

/* a speedbar button's width (its picture's, else its text's) and the bar's height */
static int sb_button_w(qrx_mos_t *m, uint32_t nd, int *ih)
{
    robj_t *im = R(RD32(nd + SBN_IMAGE));
    char t[MAX_TEXT];
    int w = 0;
    *ih = 0;
    if (RD32(nd + SBN_STATE) & 6u)
        return 8;
    if (im && im->pix) {
        w = im->pw;
        *ih = im->ph;
    }
    t[0] = 0;
    if (RD32(nd + NODE_TEXT))
        gstr(m, RD32(nd + NODE_TEXT), t, sizeof(t));
    if (t[0]) {
        int tw = text_w(t);
        if (tw > w) w = tw;
        *ih += LINE_H;
    }
    if (!*ih) *ih = LINE_H;
    return (w < 16 ? 16 : w) + 10;
}

static void item_text(qrx_mos_t *m, robj_t *r, int i, char *out, size_t n)
{
    uint32_t nd;
    int k = 0;
    out[0] = 0;
    if (r->array) {
        uint32_t p = r->array;
        for (k = 0; k < i && RD32(p); k++)
            p += 4;
        gstr(m, RD32(p), out, n);
        return;
    }
    for (nd = list_first(m, r->list); nd; nd = list_next(m, nd), k++)
        if (k == i) {
            gstr(m, RD32(nd + NODE_TEXT), out, n);
            return;
        }
}

static int item_count(qrx_mos_t *m, robj_t *r)
{
    int k = 0;
    if (r->array) {
        uint32_t p = r->array;
        while (RD32(p) && k < 1000) {
            p += 4;
            k++;
        }
        return k;
    }
    return list_count(m, r->list);
}

static void min_size(qrx_mos_t *m, robj_t *r, int *mw, int *mh);
static void foreign_min(qrx_mos_t *m, robj_t *r, int *mw, int *mh);

static void child_min(qrx_mos_t *m, robj_t *l, int i, int *mw, int *mh)
{
    robj_t *c = R(l->child[i]);
    if (c)
        min_size(m, c, mw, mh);
    else {
        *mw = 20;
        *mh = LINE_H;
    }
    if (l->cminw[i] > *mw) *mw = l->cminw[i];
    if (l->cminh[i] > *mh) *mh = l->cminh[i];
}

static int clabel_w(qrx_mos_t *m, robj_t *l, int i)
{
    char t[MAX_TEXT];
    robj_t *lab = R(l->clabel[i]);
    int w;
    if (!lab)
        return 0;
    label_text(m, lab, t, sizeof(t));
    label_lines(t, &w);
    return w + 6;
}

static int frame_top(robj_t *r)
{
    return r->label ? LINE_H + 2 : (r->bevel && r->bevel != 4 ? 6 : 0);
}

static void min_size(qrx_mos_t *m, robj_t *r, int *mw, int *mh)
{
    char t[MAX_TEXT];
    int w = 0, h = 0, i;
    switch (r->kind) {
    case R_LAYOUT: {
        int lw = 0, n = 0, sumw = 0, sumh = 0, maxw = 0, maxh = 0, fr = (r->bevel && r->bevel != 4) || r->label ? 6 : 0;
        for (i = 0; i < r->nchild; i++) {
            int cw, chh, l = clabel_w(m, r, i);
            child_min(m, r, i, &cw, &chh);
            if (r->orient == 0) {          /* horizontal: each label before its child */
                sumw += cw + l;
                if (chh > maxh) maxh = chh;
            } else {                       /* vertical: one column of labels */
                if (l > lw) lw = l;
                if (cw > maxw) maxw = cw;
                sumh += chh;
            }
            n++;
        }
        if (r->orient == 0) {
            w = sumw + (n > 1 ? (n - 1) * r->inner : 0);
            h = maxh;
        } else {
            w = lw + maxw;
            h = sumh + (n > 1 ? (n - 1) * r->inner : 0);
        }
        w += 2 * r->outer + 2 * fr;
        h += 2 * r->outer + fr + frame_top(r);
        if (r->label) {
            char lt[MAX_TEXT];
            gstr(m, r->label, lt, sizeof(lt));
            if (text_w(lt) + 24 > w)
                w = text_w(lt) + 24;
        }
        break;
    }
    case R_PAGE:
        for (i = 0; i < r->nchild; i++) {
            int cw, chh;
            child_min(m, r, i, &cw, &chh);
            if (cw > w) w = cw;
            if (chh > h) h = chh;
        }
        break;
    case R_BUTTON:
        label_text(m, r, t, sizeof(t));
        w = text_w(t) + 20;
        if (w < 30) w = 30;
        h = LINE_H + 8;
        break;
    case R_LABEL: {
        int lines;
        label_text(m, r, t, sizeof(t));
        lines = label_lines(t, &w);
        h = lines * LINE_H;
        break;
    }
    case R_STRING: case R_INTEGER: case R_GETFILE:
        w = 80 + (r->kind == R_GETFILE ? 24 : 0);
        h = LINE_H + 8;
        break;
    case R_CHECKBOX:
        label_text(m, r, t, sizeof(t));
        w = 20 + text_w(t) + 4;
        h = LINE_H + 4;
        break;
    case R_CHOOSER: {
        int k, n = item_count(m, r);
        w = 40;
        for (k = 0; k < n && k < 200; k++) {
            int tw;
            item_text(m, r, k, t, sizeof(t));
            tw = text_w(t) + 36;
            if (tw > w) w = tw;
        }
        h = LINE_H + 8;
        break;
    }
    case R_RADIO: {
        int k, n = item_count(m, r);
        for (k = 0; k < n && k < 64; k++) {
            int tw;
            item_text(m, r, k, t, sizeof(t));
            tw = text_w(t) + 24;
            if (tw > w) w = tw;
        }
        h = n * LINE_H + 4;
        break;
    }
    case R_LISTBROWSER: case R_TEXTEDITOR:
        w = 120;
        h = 4 * LINE_H + (r->titles ? LINE_H + 4 : 0) + 4;
        break;
    case R_CLICKTAB: {
        int k, n = item_count(m, r);
        for (k = 0; k < n && k < 64; k++) {
            item_text(m, r, k, t, sizeof(t));
            w += text_w(t) + 20;
        }
        h = LINE_H + 8;
        if (r->pagegroup && R(r->pagegroup)) {
            int pw, ph;
            min_size(m, R(r->pagegroup), &pw, &ph);
            if (pw + 8 > w) w = pw + 8;
            h += ph + 8;
        }
        break;
    }
    case R_SPACE:
        w = r->spacew;
        h = r->spaceh;
        break;
    case R_SCROLLER: case R_SLIDER:
        w = r->orient ? 16 : 48;
        h = r->orient ? 48 : 16;
        break;
    case R_FUELGAUGE:
        w = 60;
        h = LINE_H + 4;
        break;
    case R_BITMAP: case R_GLYPH: case R_BEVEL: case R_OTHERIMAGE:
        w = r->pix ? r->pw : 16;
        h = r->pix ? r->ph : 16;
        break;
    case R_SPEEDBAR: {
        uint32_t nd;
        int ih;
        h = LINE_H;
        for (nd = list_first(m, r->list); nd; nd = list_next(m, nd)) {
            w += sb_button_w(m, nd, &ih);
            if (ih > h) h = ih;
        }
        w += 4;
        h += 10;
        break;
    }
    case R_FOREIGN:
        foreign_min(m, r, &w, &h);
        break;
    default:
        w = 40;
        h = LINE_H + 8;
        break;
    }
    *mw = w;
    *mh = h;
}

static void place(qrx_mos_t *m, robj_t *r, int x, int y, int w, int h);

static void place_children(qrx_mos_t *m, robj_t *r)
{
    int i, n = r->nchild, fr = (r->bevel && r->bevel != 4) || r->label ? 6 : 0;
    int x = r->x + r->outer + fr, y = r->y + r->outer + frame_top(r);
    int w = r->w - 2 * (r->outer + fr), h = r->h - 2 * r->outer - fr - frame_top(r);
    int mins[MAX_CHILD], minc[MAX_CHILD], labw[MAX_CHILD], total = 0, weights = 0, lw = 0, pos, extra;
    if (r->kind == R_PAGE) {
        for (i = 0; i < n; i++) {
            robj_t *c = R(r->child[i]);
            if (c)
                place(m, c, r->x, r->y, r->w, r->h);
        }
        return;
    }
    for (i = 0; i < n; i++) {
        int cw, chh;
        child_min(m, r, i, &cw, &chh);
        labw[i] = clabel_w(m, r, i);
        if (r->orient == 1 && labw[i] > lw) lw = labw[i];
        mins[i] = r->orient == 0 ? cw + labw[i] : chh;
        minc[i] = r->orient == 0 ? chh : cw;
        total += mins[i];
        weights += r->orient == 0 ? r->cwx[i] : r->cwy[i];
    }
    if (r->even && n) {
        int mx = 0;
        for (i = 0; i < n; i++) if (mins[i] > mx) mx = mins[i];
        total = 0;
        for (i = 0; i < n; i++) { mins[i] = mx; total += mx; }
    }
    extra = (r->orient == 0 ? w : h) - total - (n > 1 ? (n - 1) * r->inner : 0);
    if (extra < 0) extra = 0;
    pos = r->orient == 0 ? x : y;
    for (i = 0; i < n; i++) {
        robj_t *c = R(r->child[i]);
        int wt = r->orient == 0 ? r->cwx[i] : r->cwy[i];
        int size = mins[i] + (weights ? extra * wt / weights : (i == 0 ? 0 : 0));
        int maxs = r->orient == 0 ? r->cmaxw[i] : r->cmaxh[i];
        if (maxs > 0 && size > maxs) size = maxs;
        if (r->orient == 0) {
            int cross = h, cy = y;
            if (r->cwy[i] == 0 && minc[i] < h) {          /* not weighted across: its own height, centred */
                cross = minc[i];
                cy = y + (h - cross) / 2;
            }
            if (c) {
                if (R(r->clabel[i])) {
                    robj_t *lab = R(r->clabel[i]);
                    lab->x = pos; lab->y = cy; lab->w = labw[i]; lab->h = cross;
                }
                place(m, c, pos + labw[i], cy, size - labw[i], cross);
            }
        } else {
            int cross = w - lw, cx = x + lw;
            if (r->cwx[i] == 0 && minc[i] < cross) cross = minc[i];
            if (c) {
                if (R(r->clabel[i])) {
                    robj_t *lab = R(r->clabel[i]);
                    lab->x = x; lab->y = pos; lab->w = lw; lab->h = size;
                }
                place(m, c, cx, pos, cross, size);
            }
        }
        pos += size + r->inner;
    }
}

static void place(qrx_mos_t *m, robj_t *r, int x, int y, int w, int h)
{
    r->x = x;
    r->y = y;
    r->w = w;
    r->h = h;
    if (r->kind == R_LAYOUT || r->kind == R_PAGE)
        place_children(m, r);
    if (r->kind == R_CLICKTAB && r->pagegroup && R(r->pagegroup))
        place(m, R(r->pagegroup), x + 4, y + LINE_H + 12, w - 8, h - LINE_H - 16);
}

/* -------------------------------------------------------------------- drawing */

static void draw(qrx_mos_t *m, cv_t *c, robj_t *r);

static void draw_list(qrx_mos_t *m, cv_t *c, robj_t *r)
{
    int rows, k = 0, y, cols = 1, i, colx[16], colw[16], tot = 0;
    uint32_t nd;
    char t[MAX_TEXT];
    bevel_in(c, r->x, r->y, r->w, r->h);
    fill(c, r->x + 1, r->y + 1, r->w - 2, r->h - 2, C_FIELD);
    if (r->colinfo) {
        for (cols = 0; cols < 16 && (int16_t)RD16(r->colinfo + CI_SIZE * (uint32_t)cols) != -1; cols++)
            tot += (int16_t)RD16(r->colinfo + CI_SIZE * (uint32_t)cols) > 0 ? (int16_t)RD16(r->colinfo + CI_SIZE * (uint32_t)cols) : 1;
        if (!cols) cols = 1;
    }
    {
        int x = r->x + 3, avail = r->w - 6 - 14;
        for (i = 0; i < cols; i++) {
            int wt = r->colinfo ? (int16_t)RD16(r->colinfo + CI_SIZE * (uint32_t)i) : 1;
            if (wt <= 0) wt = 1;
            colx[i] = x;
            colw[i] = tot ? avail * wt / tot : avail / cols;
            x += colw[i];
        }
    }
    y = r->y + 2;
    if (r->titles && r->colinfo) {
        vgrad(c, r->x + 1, y, r->w - 2, LINE_H + 2, 0xFFEDEEEFu, 0xFFCDD0D3u);
        for (i = 0; i < cols; i++) {
            gstr(m, RD32(r->colinfo + CI_SIZE * (uint32_t)i + 2u), t, sizeof(t));
            text_in(c, colx[i] + 2, y, colw[i] - 4, LINE_H + 2, t, C_TEXT, 0);
            if (i) fill(c, colx[i] - 2, y + 2, 1, LINE_H - 2, C_SHADOW);
        }
        y += LINE_H + 3;
    }
    rows = (r->y + r->h - 2 - y) / LINE_H;
    for (nd = list_first(m, r->list); nd && k < r->top; nd = list_next(m, nd))
        k++;
    for (; nd && k < r->top + rows; nd = list_next(m, nd), k++) {
        int sel = (RD32(nd + LBN_FLAGS) & LBNF_SELECTED) || (r->showsel && k == r->active);
        int ncol = (int)RD32(nd + LBN_COLS);
        if (sel)
            fill(c, r->x + 1, y, r->w - 16, LINE_H, C_SEL);
        for (i = 0; i < cols && i < ncol && i < 16; i++) {
            gstr(m, RD32(nd + LBN_COL0 + 8u * (uint32_t)i), t, sizeof(t));
            plain_text = 1;
            text_in(c, colx[i] + 2, y, colw[i] - 4, LINE_H, t, sel ? C_SELTEXT : C_TEXT, 0);
            plain_text = 0;
        }
        y += LINE_H;
    }
    /* the scroller */
    {
        int n = list_count(m, r->list), sx = r->x + r->w - 14, sy = r->y + 1, sh = r->h - 2;
        fill(c, sx, sy, 13, sh, 0xFFDDDFE1u);
        if (n > rows && n) {
            int kh = sh * rows / n, ky = sy + sh * r->top / n;
            if (kh < 10) kh = 10;
            button_face(c, sx + 1, ky, 12, kh, 0);
        }
    }
}

static void draw(qrx_mos_t *m, cv_t *c, robj_t *r)
{
    char t[MAX_TEXT];
    int i;
    uint32_t tc = r->disabled ? C_DIS : C_TEXT;
    switch (r->kind) {
    case R_LAYOUT:
        if (r->label) {
            int ty = r->y + LINE_H / 2 + 1;
            frame(c, r->x + 1, ty, r->w - 2, r->h - (ty - r->y) - 1, C_SHADOW, C_SHINE);
            frame(c, r->x + 2, ty + 1, r->w - 4, r->h - (ty - r->y) - 3, C_SHINE, C_SHADOW);
            gstr(m, r->label, t, sizeof(t));
            fill(c, r->x + 10, r->y, text_w(t) + 8, LINE_H, C_BG);
            text(c, r->x + 14, r->y, t, C_TEXT);
        } else if (r->bevel && r->bevel != 4) {
            bevel_in(c, r->x + 1, r->y + 1, r->w - 2, r->h - 2);
            bevel_out(c, r->x + 2, r->y + 2, r->w - 4, r->h - 4);
        }
        for (i = 0; i < r->nchild; i++) {
            robj_t *ch = R(r->child[i]), *lab = R(r->clabel[i]);
            if (lab) {
                char lt[MAX_TEXT];
                int lw;
                label_text(m, lab, lt, sizeof(lt));
                label_lines(lt, &lw);
                text_in(c, lab->x + lab->w - lw - 6, lab->y, lw + 2, lab->h, lt, C_TEXT, 0);
            }
            if (ch)
                draw(m, c, ch);
        }
        break;
    case R_PAGE: {
        robj_t *ch = r->page >= 0 && r->page < r->nchild ? R(r->child[r->page]) : NULL;
        if (ch)
            draw(m, c, ch);
        break;
    }
    case R_BUTTON:
        label_text(m, r, t, sizeof(t));
        button_face(c, r->x, r->y, r->w, r->h, r->selected || (r->parentwin && R(r->parentwin) && R(r->parentwin)->pressed == r));
        if (R(r->image) && R(r->image)->pix) {             /* GA_Image: a bitmap.image */
            robj_t *im = R(r->image);
            blit_argb(c, r->x + (r->w - im->pw) / 2, r->y + (r->h - im->ph) / 2, im->pix, im->pw, im->ph, r->disabled);
            break;
        }
        text_in(c, r->x + 4, r->y, r->w - 8, r->h, t, tc, 1);
        break;
    case R_BITMAP:
        if (r->pix)
            blit_argb(c, r->x + (r->w - r->pw) / 2, r->y + (r->h - r->ph) / 2, r->pix, r->pw, r->ph, 0);
        break;
    case R_SPEEDBAR: {
        uint32_t nd;
        int x = r->x + 2, k = 0;
        robj_t *win = r->parentwin ? R(r->parentwin) : NULL;
        for (nd = list_first(m, r->list); nd; nd = list_next(m, nd), k++) {
            int ih, bw = sb_button_w(m, nd, &ih), st = (int)RD32(nd + SBN_STATE);
            robj_t *im = R(RD32(nd + SBN_IMAGE));
            if (st & 4)
                fill(c, x + 3, r->y + 3, 1, r->h - 6, C_SHADOW), fill(c, x + 4, r->y + 3, 1, r->h - 6, C_SHINE);
            if (!(st & 6)) {
                int pressed = win && win->pressed == r && r->active == k, yy = r->y + 3;
                if (pressed)
                    button_face(c, x, r->y + 2, bw - 2, r->h - 4, 1);
                if (im && im->pix) {
                    blit_argb(c, x + (bw - 2 - im->pw) / 2, yy, im->pix, im->pw, im->ph, (st & 1) || r->disabled);
                    yy += im->ph;
                }
                t[0] = 0;
                if (RD32(nd + NODE_TEXT))
                    gstr(m, RD32(nd + NODE_TEXT), t, sizeof(t));
                if (t[0])
                    text_in(c, x, im && im->pix ? yy : r->y, bw - 2, im && im->pix ? LINE_H + 2 : r->h, t,
                            (st & 1) || r->disabled ? C_SHADOW : tc, 1);
            }
            x += bw;
        }
        break;
    }
    case R_LABEL: {
        int yy = r->y;
        char *p = t, *e;
        label_text(m, r, t, sizeof(t));
        for (;;) {
            e = strchr(p, '\n');
            if (e) *e = 0;
            text(c, r->x, yy, p, C_TEXT);
            yy += LINE_H;
            if (!e) break;
            p = e + 1;
        }
        break;
    }
    case R_STRING: case R_INTEGER: case R_GETFILE: {
        int fw = r->w - (r->kind == R_GETFILE ? 24 : 0);
        robj_t *win = r->parentwin ? R(r->parentwin) : NULL;
        bevel_in(c, r->x, r->y, fw, r->h);
        fill(c, r->x + 1, r->y + 1, fw - 2, r->h - 2, r->readonly ? C_BG : C_FIELD);
        if (r->kind == R_INTEGER)
            snprintf(t, sizeof(t), "%d", (int)r->number);
        else
            snprintf(t, sizeof(t), "%s", r->buf);
        text_in(c, r->x + 4, r->y, fw - 8, r->h, t, tc, 0);
        if (win && win->focus == r) {
            char pre[MAX_TEXT];
            snprintf(pre, sizeof(pre), "%.*s", r->cursor, t);
            fill(c, r->x + 4 + text_w(pre), r->y + 3, 1, r->h - 6, C_TEXT);
        }
        if (r->kind == R_GETFILE) {
            button_face(c, r->x + fw + 2, r->y, 22, r->h, 0);
            fill(c, r->x + fw + 8, r->y + r->h / 2 - 3, 10, 7, 0xFFE1B44Cu);
            frame(c, r->x + fw + 8, r->y + r->h / 2 - 3, 10, 7, 0xFF8A6A1Eu, 0xFF8A6A1Eu);
        }
        break;
    }
    case R_CHECKBOX: {
        int by = r->y + (r->h - 14) / 2;
        bevel_in(c, r->x, by, 14, 14);
        fill(c, r->x + 1, by + 1, 12, 12, C_FIELD);
        if (r->selected) {
            int k;
            for (k = 0; k < 4; k++) fill(c, r->x + 3 + k, by + 6 + k, 2, 2, C_TEXT);
            for (k = 0; k < 6; k++) fill(c, r->x + 6 + k, by + 8 - k, 2, 2, C_TEXT);
        }
        label_text(m, r, t, sizeof(t));
        text_in(c, r->x + 20, r->y, r->w - 20, r->h, t, tc, 0);
        break;
    }
    case R_CHOOSER:
        button_face(c, r->x, r->y, r->w, r->h, 0);
        item_text(m, r, r->active, t, sizeof(t));
        if (!t[0])
            gstr(m, r->text, t, sizeof(t));
        text_in(c, r->x + 6, r->y, r->w - 30, r->h, t, tc, 0);
        fill(c, r->x + r->w - 22, r->y + 4, 1, r->h - 8, C_SHADOW);
        for (i = 0; i < 4; i++)
            fill(c, r->x + r->w - 15 + i, r->y + r->h / 2 - 2 + i, 8 - 2 * i, 1, C_TEXT);
        break;
    case R_RADIO: {
        int k, n = item_count(m, r);
        for (k = 0; k < n && k < 64; k++) {
            int yy = r->y + 2 + k * LINE_H;
            bevel_in(c, r->x, yy + 2, 13, 13);
            fill(c, r->x + 1, yy + 3, 11, 11, C_FIELD);
            if (k == r->active)
                fill(c, r->x + 4, yy + 6, 5, 5, C_TEXT);
            item_text(m, r, k, t, sizeof(t));
            text(c, r->x + 19, yy, t, tc);
        }
        break;
    }
    case R_LISTBROWSER:
        draw_list(m, c, r);
        break;
    case R_TEXTEDITOR: {
        /* the lines of the text, the last ones that fit; the cursor while it has the input */
        robj_t *pw = r->parentwin ? R(r->parentwin) : NULL;
        int rows = (r->h - 4) / LINE_H, nl = 1, k, first, line = 0, cl = 0, cc = 0;
        const char *p = r->buf, *ls = r->buf;
        if (rows < 1) rows = 1;
        for (k = 0; r->buf[k]; k++) {
            if (k == r->cursor) { cl = nl - 1; cc = (int)(&r->buf[k] - ls); }
            if (r->buf[k] == '\n') { nl++; ls = &r->buf[k + 1]; }
        }
        if (r->cursor >= k) { cl = nl - 1; cc = (int)(&r->buf[k] - ls); }
        first = cl >= rows ? cl - rows + 1 : 0;
        bevel_in(c, r->x, r->y, r->w, r->h);
        fill(c, r->x + 1, r->y + 1, r->w - 2, r->h - 2, C_FIELD);
        for (ls = p = r->buf;; p++) {
            if (*p == '\n' || !*p) {
                if (line >= first && line < first + rows) {
                    char t2[MAX_TEXT];
                    int n = (int)(p - ls);
                    memcpy(t2, ls, (size_t)n);
                    t2[n] = 0;
                    text_in(c, r->x + 4, r->y + 2 + (line - first) * LINE_H, r->w - 8, LINE_H, t2, C_TEXT, 0);
                    if (line == cl && pw && pw->fg == r->obj) {
                        t2[cc < n ? cc : n] = 0;
                        fill(c, r->x + 4 + text_w(t2), r->y + 3 + (line - first) * LINE_H, 1, LINE_H - 2, C_TEXT);
                    }
                }
                line++;
                if (!*p) break;
                ls = p + 1;
            }
        }
        break;
    }
    case R_CLICKTAB: {
        int k, n = item_count(m, r), x = r->x + 2;
        for (k = 0; k < n && k < 64; k++) {
            int tw;
            item_text(m, r, k, t, sizeof(t));
            tw = text_w(t) + 20;
            if (k == r->active) {
                vgrad(c, x, r->y, tw, LINE_H + 8, 0xFFF4F5F6u, C_BG);
                frame(c, x, r->y, tw, LINE_H + 9, C_SHINE, C_SHADOW);
                fill(c, x + 1, r->y + LINE_H + 8, tw - 2, 1, C_BG);
            } else {
                vgrad(c, x, r->y + 3, tw, LINE_H + 5, 0xFFDADCDFu, 0xFFB9BCC0u);
                frame(c, x, r->y + 3, tw, LINE_H + 5, C_SHINE, C_SHADOW);
            }
            text_in(c, x, r->y + (k == r->active ? 0 : 2), tw, LINE_H + 8, t, C_TEXT, 1);
            x += tw;
        }
        if (r->pagegroup && R(r->pagegroup)) {
            frame(c, r->x, r->y + LINE_H + 8, r->w, r->h - LINE_H - 8, C_SHINE, C_SHADOW);
            draw(m, c, R(r->pagegroup));
        }
        break;
    }
    case R_SCROLLER: case R_SLIDER: {
        int total = r->kind == R_SLIDER ? r->lmax - r->lmin + 1 : r->stotal;
        int vis = r->kind == R_SLIDER ? 1 : r->svisible, top = r->kind == R_SLIDER ? r->level - r->lmin : r->stop;
        bevel_in(c, r->x, r->y, r->w, r->h);
        fill(c, r->x + 1, r->y + 1, r->w - 2, r->h - 2, 0xFFDDDFE1u);
        if (total > 0) {
            if (r->orient) {
                int kh = (r->h - 2) * (vis > 0 ? vis : 1) / total, ky;
                if (kh < 10) kh = 10;
                ky = r->y + 1 + (r->h - 2 - kh) * top / (total - vis > 0 ? total - vis : 1);
                button_face(c, r->x + 1, ky, r->w - 2, kh, 0);
            } else {
                int kw = (r->w - 2) * (vis > 0 ? vis : 1) / total, kx;
                if (kw < 10) kw = 10;
                kx = r->x + 1 + (r->w - 2 - kw) * top / (total - vis > 0 ? total - vis : 1);
                button_face(c, kx, r->y + 1, kw, r->h - 2, 0);
            }
        }
        break;
    }
    case R_FUELGAUGE: {
        int span = r->lmax - r->lmin, fw;
        bevel_in(c, r->x, r->y, r->w, r->h);
        fill(c, r->x + 1, r->y + 1, r->w - 2, r->h - 2, C_FIELD);
        fw = span > 0 ? (r->w - 2) * (r->level - r->lmin) / span : 0;
        if (fw > 0)
            vgrad(c, r->x + 1, r->y + 1, fw, r->h - 2, 0xFF7FB2EEu, C_FILL);
        snprintf(t, sizeof(t), "%d%%", span > 0 ? (int)((r->level - r->lmin) * 100 / span) : 0);
        text_in(c, r->x, r->y, r->w, r->h, t, C_TEXT, 1);
        break;
    }
    case R_OTHERGADGET:
        bevel_in(c, r->x, r->y, r->w, r->h);
        break;
    default:
        break;
    }
}

/* -------------------------------------------------------------------- windows */

static void set_parent(robj_t *r, uint32_t win)
{
    int i;
    r->parentwin = win;
    for (i = 0; i < r->nchild; i++) {
        robj_t *c = R(r->child[i]);
        if (c)
            set_parent(c, win);
    }
    if (r->kind == R_CLICKTAB && R(r->pagegroup))
        set_parent(R(r->pagegroup), win);
}

static void win_inner(qrx_mos_t *m, robj_t *w, int *bl, int *bt, int *iw, int *ih)
{
    uint32_t win = w->win;
    *bl = RD8(win + 54);
    *bt = RD8(win + 55);
    *iw = (int)RD16(win + 8) - *bl - RD8(win + 56);
    *ih = (int)RD16(win + 10) - *bt - RD8(win + 57);
    if (*iw < 1) *iw = 1;
    if (*ih < 1) *ih = 1;
}

static void foreign_render(qrx_mos_t *m, robj_t *w, robj_t *r, int bl, int bt);

/* QRX_REACTION_TREE=1: the window's objects with their places, once per window size */
static void dump_tree(qrx_mos_t *m, robj_t *r, int depth)
{
    int i;
    if (!r || depth > 24)
        return;
    qrx_mos_log(m, "ReAction tree: %*s%s %08x at %d,%d %dx%d", depth * 2, "",
                r->kind < (int)(sizeof(kind_name) / sizeof(kind_name[0])) ? kind_name[r->kind] : "?", r->obj,
                r->x, r->y, r->w, r->h);
    if (r->kind == R_LAYOUT || r->kind == R_PAGE)
        for (i = 0; i < r->nchild; i++)
            dump_tree(m, R(r->child[i]), depth + 1);
}

/* the spaces the program draws itself (SPACE_RenderHook) that are on show */
static void hooked_spaces(robj_t *r, robj_t **out, int *n)
{
    int i;
    if (!r || *n >= 16)
        return;
    if (r->kind == R_SPACE && (r->shook || r->appdraw)) {
        out[(*n)++] = r;
        return;
    }
    if (r->kind == R_PAGE) {
        if (r->page >= 0 && r->page < r->nchild)
            hooked_spaces(R(r->child[r->page]), out, n);
        return;
    }
    if (r->kind == R_CLICKTAB && R(r->pagegroup))
        hooked_spaces(R(r->pagegroup), out, n);
    if (r->kind == R_LAYOUT)
        for (i = 0; i < r->nchild; i++)
            hooked_spaces(R(r->child[i]), out, n);
}

static void argb_to_rp_part(qrx_mos_t *m, robj_t *w, int x, int y, int pw, int ph, int bl, int bt, uint32_t rp)
{
    if (pw > 0 && ph > 0)
        qrx_os4_argb_to_rp(m, w->canvas + ((uint32_t)y * w->cw + (uint32_t)x) * 4u, w->cw * 4u, rp, bl + x, bt + y,
                           (uint32_t)pw, (uint32_t)ph);
}

/* the canvas to the window but for the boxes in ex (what the program drew there stays): the
 * canvas cut along the boxes' edges, each piece outside them copied */
static void blit_except(qrx_mos_t *m, robj_t *w, int bl, int bt, robj_t **ex, int nex)
{
    int xs[34], ys[34], nx = 0, ny = 0, i, j, k;
    uint32_t rp = RD32(w->win + 50);
    if (!nex) {
        qrx_os4_argb_to_rp(m, w->canvas, w->cw * 4u, rp, bl, bt, w->cw, w->ch);
        return;
    }
    xs[nx++] = 0; xs[nx++] = (int)w->cw;
    ys[ny++] = 0; ys[ny++] = (int)w->ch;
    for (k = 0; k < nex; k++) {
        int v[4] = { ex[k]->x, ex[k]->x + ex[k]->w, ex[k]->y, ex[k]->y + ex[k]->h };
        for (i = 0; i < 2; i++)
            if (v[i] > 0 && v[i] < (int)w->cw) xs[nx++] = v[i];
        for (i = 2; i < 4; i++)
            if (v[i] > 0 && v[i] < (int)w->ch) ys[ny++] = v[i];
    }
    for (i = 1; i < nx; i++)                      /* sorted, small */
        for (j = i; j > 0 && xs[j - 1] > xs[j]; j--) { int t = xs[j]; xs[j] = xs[j - 1]; xs[j - 1] = t; }
    for (i = 1; i < ny; i++)
        for (j = i; j > 0 && ys[j - 1] > ys[j]; j--) { int t = ys[j]; ys[j] = ys[j - 1]; ys[j - 1] = t; }
    for (j = 0; j + 1 < ny; j++) {
        int y0 = ys[j], y1 = ys[j + 1], x0 = -1;
        if (y1 <= y0)
            continue;
        for (i = 0; i + 1 < nx; i++) {
            int a = xs[i], b = xs[i + 1], in = 0;
            if (b <= a)
                continue;
            for (k = 0; k < nex && !in; k++)
                in = a >= ex[k]->x && b <= ex[k]->x + ex[k]->w && y0 >= ex[k]->y && y1 <= ex[k]->y + ex[k]->h;
            if (!in && x0 < 0)
                x0 = a;                                /* a run of pieces in this band */
            if ((in || i + 2 == nx) && x0 >= 0) {
                int x1 = in ? a : b;
                argb_to_rp_part(m, w, x0, y0, x1 - x0, y1 - y0, bl, bt, rp);
                x0 = -1;
            }
        }
    }
}

/* lays the window's gadgets out to its size and draws them all */
static void win_render(qrx_mos_t *m, robj_t *w)
{
    int bl, bt, iw, ih, full, nsp = 0, nex = 0, i;
    robj_t *sp[16], *ex[16];
    cv_t c;
    robj_t *lay = R(w->layout);
    if (!w->win || !w->open)
        return;
    win_inner(m, w, &bl, &bt, &iw, &ih);
    full = w->full_next;
    w->full_next = 0;
    if (!w->canvas || w->cw != (uint32_t)iw || w->ch != (uint32_t)ih) {
        full = 1;
        if (w->canvas)
            qrx_mos_dealloc(m, w->canvas);
        w->canvas = qrx_mos_alloc(m, (uint32_t)iw * (uint32_t)ih * 4u, 0);
        w->cw = (uint32_t)iw;
        w->ch = (uint32_t)ih;
        if (!w->canvas)
            return;
    }
    c.m = m;
    c.px = w->canvas;
    c.w = w->cw;
    c.h = w->ch;
    c.cx0 = c.cy0 = 0;
    c.cx1 = iw;
    c.cy1 = ih;
    fill(&c, 0, 0, iw, ih, C_BG);
    if (lay) {
        place(m, lay, 0, 0, iw, ih);
        draw(m, &c, lay);
        if (getenv("QRX_REACTION_TREE") && (w->dumped_w != iw || w->dumped_h != ih)) {
            w->dumped_w = iw;
            w->dumped_h = ih;
            dump_tree(m, lay, 0);
        }
    }
    /* the spaces the program draws itself: cleared (and their hooks called) on a whole refresh or
     * when their box moved, else left as the program drew them, as Intuition refreshes only the
     * gadgets that changed */
    hooked_spaces(lay, sp, &nsp);
    for (i = 0; i < nsp; i++) {
        robj_t *r = sp[i];
        r->sdirty = full || r->fx != r->x || r->fy != r->y || r->fw != r->w || r->fh != r->h;
        r->fx = r->x; r->fy = r->y; r->fw = r->w; r->fh = r->h;
        if (!r->sdirty || !r->shook)
            ex[nex++] = r;      /* a space without a hook (PuTTY's terminal, SPACE_AreaBox) is
                                 * the program's alone: it redraws it on WMHI_NEWSIZE itself */
    }
    blit_except(m, w, bl, bt, ex, nex);
    if (lay)
        foreign_render(m, w, lay, bl, bt);
}

static uint32_t win_open(qrx_mos_t *m, qrx_os4_t *o, robj_t *w)
{
    uint32_t tags, a[6] = { 0 }, scr = 0, r = 0, t = 0;
    int mw = 200, mh = 100, n = 0, sw = 1024, sh = 768, k;
    robj_t *lay = R(w->layout);
    if (w->open && w->win)
        return w->win;
    if (lay) {
        set_parent(lay, w->obj);
        min_size(m, lay, &mw, &mh);
    }
    if (getenv("QRX_REACTION_LOG"))
        qrx_mos_log(m, "ReAction: window %08x: layout needs %dx%d, the program asks %dx%d at %d,%d", w->obj, mw, mh,
                    w->ww, w->wh, w->wl, w->wt);
    if (w->ww > mw) mw = w->ww;
    if (w->wh > mh) mh = w->wh;
    if (qrx_os4_intuition_call(m, o, "LockPubScreen", -510, a, &scr) && scr) {
        sw = RD16(scr + 12);
        sh = RD16(scr + 14);
        a[0] = 0;
        a[1] = scr;
        qrx_os4_intuition_call(m, o, "UnlockPubScreen", -516, a, &t);
    }
    tags = qrx_mos_alloc(m, 8u * 64u, MEMF_CLEAR);
    if (!tags)
        return 0;
#define TAG(tg, v) do { WR32(tags + 8u * (uint32_t)n, (tg)); WR32(tags + 8u * (uint32_t)n + 4u, (v)); n++; } while (0)
    /* the program's window tags first (WA_...), then ours */
    for (k = 0; k < w->nwa && n < 40; k++) {
        uint32_t tg = w->wa[k][0], v = w->wa[k][1];
        if (tg != TU + 0x66u && tg != TU + 0x67u && tg != TU + 0x76u && tg != TU + 0x77u &&
            tg != TU + 0x64u && tg != TU + 0x65u && tg != TU + 0x6Au)
            TAG(tg, v);
    }
    {
        int bw = 8, bh = 22, ww = mw + bw, wh = mh + bh, l = w->wl, tp = w->wt;
        if (w->pos || (!l && !tp)) {
            l = (sw - ww) / 2;
            tp = (sh - wh) / 2;
        }
        if (l < 0) l = 0;
        if (tp < 0) tp = 0;
        TAG(TU + 0x64u, (uint32_t)l);
        TAG(TU + 0x65u, (uint32_t)tp);
        TAG(TU + 0x76u, (uint32_t)mw);                   /* WA_InnerWidth */
        TAG(TU + 0x77u, (uint32_t)mh);                   /* WA_InnerHeight */
        /* as window.class: no smaller than the layout needs, as large as the screen (the program's
         * own WA_Min/Max..., earlier in the list, come first) */
        if (lay) {
            int lw = 0, lh = 0;
            min_size(m, lay, &lw, &lh);
            TAG(TU + 0x72u, (uint32_t)(lw + bw));            /* WA_MinWidth */
            TAG(TU + 0x73u, (uint32_t)(lh + bh));            /* WA_MinHeight */
        }
        TAG(TU + 0x74u, 0xFFFFu);                            /* WA_MaxWidth */
        TAG(TU + 0x75u, 0xFFFFu);                            /* WA_MaxHeight */
    }
    /* IDCMP: close, mouse buttons and moves, keys, menus, sizes, refresh, activation. A program
     * whose own WA_IDCMP asks for RAWKEY and not VANILLAKEY (PuTTY's terminal) gets every key
     * as WMHI_RAWKEY, as window.class gives it; the string gadgets here read raw keys too. */
    {
        uint32_t want = 0x200u | 0x8u | 0x10u | 0x400u | 0x200000u | 0x100u | 0x2u | 0x4u | 0x40000u | 0x80000u;
        for (k = 0; k < w->nwa; k++)
            if (w->wa[k][0] == TU + 0x6Au && (w->wa[k][1] & 0x400u) && !(w->wa[k][1] & 0x200000u)) {
                want &= ~0x200000u;
                w->rawonly = 1;
            }
        TAG(TU + 0x6Au, want);
    }
    TAG(0, 0);
#undef TAG
    a[0] = 0;
    a[1] = tags;
    qrx_os4_intuition_call(m, o, "OpenWindowTagList", -606, a, &r);
    qrx_mos_dealloc(m, tags);
    if (!r) {
        qrx_mos_log(m, "ReAction: the window did not open");
        return 0;
    }
    w->win = r;
    w->open = 1;
    /* WINDOW_SharedPort: the window's messages go to the program's port (several windows, one
     * Wait); WM_HANDLEINPUT takes only its own (IDCMPWindow) from there */
    if (w->sharedport)
        qrx_mos_gui_window_port(m, r, w->sharedport);
    if (w->menustrip && !R(w->menustrip)) {
        uint32_t ms[6] = { r, w->menustrip, 0, 0, 0, 0 };
        qrx_os4_intuition_call(m, o, "SetMenuStrip", -264, ms, &t);
    }
    w->full_next = 1;
    win_render(m, w);
    return r;
}

static void win_close(qrx_mos_t *m, qrx_os4_t *o, robj_t *w)
{
    uint32_t a[6] = { 0 }, t;
    if (!w->open || !w->win)
        return;
    if (w->menustrip && !R(w->menustrip)) {
        a[0] = w->win;
        qrx_os4_intuition_call(m, o, "ClearMenuStrip", -54, a, &t);
    }
    a[0] = w->win;
    qrx_os4_intuition_call(m, o, "CloseWindow", -72, a, &t);
    w->win = 0;
    w->open = 0;
    w->focus = w->pressed = NULL;
    w->fg = 0;
}

static robj_t *hit(qrx_mos_t *m, robj_t *r, int x, int y)
{
    int i;
    if (!r || x < r->x || y < r->y || x >= r->x + r->w || y >= r->y + r->h)
        return NULL;
    if (r->kind == R_LAYOUT) {
        for (i = 0; i < r->nchild; i++) {
            robj_t *h = hit(m, R(r->child[i]), x, y);
            if (h)
                return h;
        }
        return NULL;
    }
    if (r->kind == R_PAGE)
        return r->page >= 0 && r->page < r->nchild ? hit(m, R(r->child[r->page]), x, y) : NULL;
    if (r->kind == R_CLICKTAB && R(r->pagegroup) && y >= r->y + LINE_H + 8)
        return hit(m, R(r->pagegroup), x, y);
    if (r->kind == R_LABEL || r->kind == R_SPACE || r->kind == R_BITMAP || r->kind == R_GLYPH ||
        r->kind == R_BEVEL || r->kind == R_OTHERIMAGE || r->kind == R_FUELGAUGE || (r->kind == R_FOREIGN && r->fimage))
        return NULL;
    return r->disabled ? NULL : r;
}

/* ------------------------------------------------- the program's own gadget and image classes
 *
 * A layout child of a class the program made itself (MakeClass on gadgetclass or imageclass:
 * AmiMatters' message pane, its compose box, its glyph buttons...) is no ReAction object of ours.
 * It gets its size from GM_DOMAIN (an image from its struct Image), its box in its struct
 * Gadget, GM_LAYOUT when that changes, and draws itself with GM_RENDER (IM_DRAW) into the
 * window's RastPort after the picture of the other gadgets. A click on it is GM_HITTEST and
 * GM_GOACTIVE; while it is active, the window's mouse and key messages go to it as
 * GM_HANDLEINPUT, and GMR_VERIFY is a WMHI_GADGETUP with its GadgetID. */

#define GM_HITTEST 0u
#define GM_RENDER 1u
#define GM_GOACTIVE 2u
#define GM_HANDLEINPUT 3u
#define GM_GOINACTIVE 4u
#define GM_LAYOUT 6u
#define GM_DOMAIN 7u
#define GMR_GADGETHIT 4u
#define GMR_NOREUSE 2u
#define GMR_REUSE 4u
#define GMR_VERIFY 8u
#define IM_DRAW_ 0x202u

static qrx_os4_t *ro_os4;          /* (set at each entry from the BOOPSI side) */
static uint32_t pre_gi;            /* a GadgetInfo before the window is open: the screen's */

static uint32_t fmsg(qrx_mos_t *m, uint32_t id, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e)
{
    uint32_t p = qrx_mos_alloc(m, 32, MEMF_CLEAR);
    if (p) {
        WR32(p, id);
        WR32(p + 4, a);
        WR32(p + 8, b);
        WR32(p + 12, c);
        WR32(p + 16, d);
        WR32(p + 20, e);
    }
    return p;
}

static uint32_t fdo(qrx_mos_t *m, robj_t *f, uint32_t msg)
{
    uint32_t r;
    if (!msg)
        return 0;
    r = ro_os4 ? qrx_os4_boopsi_do(m, ro_os4, f->obj, msg) : 0;
    qrx_mos_dealloc(m, msg);
    return r;
}

/* struct GadgetInfo (intuition/cghooks.h): Screen 0, Window 4, Requester 8, RastPort 12, Layer 16, Domain 20 (IBox),
 * Pens 28 (Detail, Block), DrInfo 30 */
static uint32_t drawinfo_of(qrx_mos_t *m, uint32_t scr)
{
    uint32_t a[6] = { scr, 0, 0, 0, 0, 0 }, r = 0;
    if (scr && ro_os4)
        qrx_os4_intuition_call(m, ro_os4, "GetScreenDrawInfo", -690, a, &r);
    return r;
}

static uint32_t win_gi(qrx_mos_t *m, robj_t *w)
{
    uint32_t win = w->win, scr;
    if (!win)
        return 0;
    if (!w->gi) {
        w->gi = qrx_mos_alloc(m, 64, MEMF_CLEAR);
        if (!w->gi)
            return 0;
        WR32(w->gi + 30, drawinfo_of(m, RD32(win + 46)));
    }
    scr = RD32(win + 46);
    WR32(w->gi + 4, win);
    WR32(w->gi + 0, scr);
    WR32(w->gi + 12, RD32(win + 50));
    WR32(w->gi + 16, RD32(win + 124));
    WR16(w->gi + 20, 0);
    WR16(w->gi + 22, 0);
    WR16(w->gi + 24, RD16(win + 8));
    WR16(w->gi + 26, RD16(win + 10));
    qrx_mos_wr8(m, w->gi + 28, RD8(win + 98));
    qrx_mos_wr8(m, w->gi + 29, RD8(win + 99));
    return w->gi;
}

uint32_t qrx_os4_reaction_gi(qrx_mos_t *m, qrx_os4_t *o, uint32_t win)
{
    unsigned i;
    ro_os4 = o;
    for (i = 0; win && i < MAX_ROBJ; i++)
        if (robjs[i] && robjs[i]->kind == R_WINDOW && robjs[i]->win == win && robjs[i]->open)
            return win_gi(m, robjs[i]);
    return 0;
}

/* the gadget's window's GadgetInfo, or the public screen's before the window is open */
static uint32_t gi_of(qrx_mos_t *m, robj_t *f)
{
    robj_t *w = f->parentwin ? R(f->parentwin) : NULL;
    if (w && w->open && w->win)
        return win_gi(m, w);
    if (!pre_gi && ro_os4) {
        uint32_t a[6] = { 0 }, scr = 0, t = 0;
        if (qrx_os4_intuition_call(m, ro_os4, "LockPubScreen", -510, a, &scr) && scr) {
            pre_gi = qrx_mos_alloc(m, 64, MEMF_CLEAR);
            if (pre_gi) {
                WR32(pre_gi + 0, scr);
                WR32(pre_gi + 12, scr + 84);        /* Screen.RastPort: for measuring text */
                WR16(pre_gi + 24, RD16(scr + 12));
                WR16(pre_gi + 26, RD16(scr + 14));
                qrx_mos_wr8(m, pre_gi + 29, 1);
                WR32(pre_gi + 30, drawinfo_of(m, scr));
            }
            a[1] = scr;
            qrx_os4_intuition_call(m, ro_os4, "UnlockPubScreen", -516, a, &t);
        }
    }
    return pre_gi;
}

static void foreign_adopt(qrx_mos_t *m, uint32_t obj)
{
    int base;
    robj_t *f;
    if (!obj || R(obj))
        return;
    base = qrx_os4_boopsi_base(m, obj);
    if (base != 1 && base != 2)
        return;
    f = r_new(obj, R_FOREIGN);
    if (f) {
        f->fimage = base == 2;
        f->id = f->fimage ? 0 : RD16(obj + 38);
    }
}

static void foreign_min(qrx_mos_t *m, robj_t *r, int *mw, int *mh)
{
    int w = 0, h = 0;
    if (r->fimage) {                                /* struct Image: Width 4, Height 6 */
        w = (int16_t)RD16(r->obj + 4);
        h = (int16_t)RD16(r->obj + 6);
    } else {
        /* GM_DOMAIN { id, GInfo, RPort, Which (GDOMAIN_MINIMUM), Domain (IBox at 16), Attrs } */
        uint32_t gi = gi_of(m, r), msg = fmsg(m, GM_DOMAIN, gi, gi ? RD32(gi + 12) : 0, 0, 0, 0);
        if (msg && ro_os4 && qrx_os4_boopsi_do(m, ro_os4, r->obj, msg)) {
            w = (int16_t)RD16(msg + 20);
            h = (int16_t)RD16(msg + 22);
        }
        if (msg)
            qrx_mos_dealloc(m, msg);
        if (w <= 0) w = (int16_t)RD16(r->obj + 8);
        if (h <= 0) h = (int16_t)RD16(r->obj + 10);
    }
    *mw = w > 0 ? w : r->fimage ? 16 : 20;
    *mh = h > 0 ? h : r->fimage ? 16 : LINE_H;
}

static void foreign_draw_image(qrx_mos_t *m, uint32_t img, uint32_t gi, int x, int y, int w, int h, uint32_t state)
{
    robj_t f;
    uint32_t msg;
    memset(&f, 0, sizeof(f));
    f.obj = img;
    if (w > 0) WR16(img + 4, w);
    if (h > 0) WR16(img + 6, h);
    WR16(img + 0, 0);
    WR16(img + 2, 0);
    /* IM_DRAW { id, RPort, Offset x<<16|y, State, DrInfo } */
    msg = fmsg(m, IM_DRAW_, RD32(gi + 12), ((uint32_t)x & 0xFFFFu) << 16 | ((uint32_t)y & 0xFFFFu), state, RD32(gi + 30), 0);
    fdo(m, &f, msg);
}

static void foreign_render(qrx_mos_t *m, robj_t *w, robj_t *r, int bl, int bt)
{
    int i;
    uint32_t gi;
    if (!r)
        return;
    if (r->kind == R_PAGE) {
        if (r->page >= 0 && r->page < r->nchild)
            foreign_render(m, w, R(r->child[r->page]), bl, bt);
        return;
    }
    if (r->kind == R_LAYOUT) {
        for (i = 0; i < r->nchild; i++)
            foreign_render(m, w, R(r->child[i]), bl, bt);
        return;
    }
    if (r->kind == R_CLICKTAB && R(r->pagegroup)) {
        foreign_render(m, w, R(r->pagegroup), bl, bt);
        return;
    }
    gi = win_gi(m, w);
    if (!gi)
        return;
    if (r->kind == R_BUTTON && r->image && !R(r->image) && qrx_os4_boopsi_base(m, r->image) == 2) {
        /* a button with a picture of the program's image class: in its middle */
        int iw = (int16_t)RD16(r->image + 4), ih = (int16_t)RD16(r->image + 6);
        if (iw <= 0 || iw > r->w - 4) iw = r->w - 4;
        if (ih <= 0 || ih > r->h - 4) ih = r->h - 4;
        foreign_draw_image(m, r->image, gi, bl + r->x + (r->w - iw) / 2, bt + r->y + (r->h - ih) / 2, iw, ih,
                           r->disabled ? 3u : 0u);
        return;
    }
    if (r->kind == R_SPACE && r->shook && r->w > 0 && r->h > 0) {
        if (!r->sdirty)
            return;
        /* the program draws into the space itself: its render hook (A0 hook, A2 object,
         * A1 struct gpRender { GM_RENDER, GInfo, RPort, GREDRAW_REDRAW }) */
        qrx_os4_call_hook(m, r->shook, r->obj, fmsg(m, GM_RENDER, gi, RD32(gi + 12), 2u, 0, 0));
        return;
    }
    if (r->kind != R_FOREIGN || r->w <= 0 || r->h <= 0)
        return;
    if (r->fimage) {
        foreign_draw_image(m, r->obj, gi, bl + r->x, bt + r->y, r->w, r->h, 0);
        return;
    }
    /* struct Gadget: LeftEdge 4, TopEdge 6, Width 8, Height 10, Flags 12 (the box is absolute here) */
    WR16(r->obj + 4, bl + r->x);
    WR16(r->obj + 6, bt + r->y);
    WR16(r->obj + 8, r->w);
    WR16(r->obj + 10, r->h);
    WR16(r->obj + 12, RD16(r->obj + 12) & ~0x78u);
    if (r->fx != bl + r->x || r->fy != bt + r->y || r->fw != r->w || r->fh != r->h) {
        int initial = !r->fw;
        r->fx = bl + r->x;
        r->fy = bt + r->y;
        r->fw = r->w;
        r->fh = r->h;
        fdo(m, r, fmsg(m, GM_LAYOUT, gi, (uint32_t)initial, 0, 0, 0));      /* { id, GInfo, Initial } */
    }
    fdo(m, r, fmsg(m, GM_RENDER, gi, RD32(gi + 12), 2u, 0, 0));          /* { id, GInfo, RPort, GREDRAW_REDRAW } */
}

/* while a gadget of the program's class has the input, the keys come as RAWKEY (the window
 * asks for IDCMP_VANILLAKEY otherwise, which has no key codes) */
static void fg_keys(qrx_mos_t *m, uint32_t win, int vanilla)
{
    uint32_t a[6] = { win, 0, 0, 0, 0, 0 }, t = 0, fl;
    if (!win || !ro_os4)
        return;
    fl = RD32(win + 82);
    a[1] = vanilla ? fl | 0x200000u : fl & ~0x200000u;
    if (a[1] != fl)
        qrx_os4_intuition_call(m, ro_os4, "ModifyIDCMP", -150, a, &t);
}

/* the window's input event for the active gadget: InputEvent { Next 0, Class 4, SubClass 5,
 * Code 6, Qualifier 8, X 10, Y 12, TimeStamp 14 } */
static uint32_t fg_event(qrx_mos_t *m, robj_t *w, uint32_t cls, uint32_t code, uint32_t qual)
{
    if (!w->ie)
        w->ie = qrx_mos_alloc(m, 48, MEMF_CLEAR);
    if (!w->ie)
        return 0;
    qrx_mos_put(m, w->ie, "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0", 24);
    qrx_mos_wr8(m, w->ie + 4, cls == 0x400u ? 1u : 2u);       /* IECLASS_RAWKEY, IECLASS_RAWMOUSE */
    WR16(w->ie + 6, cls == 0x10u ? 0xFFu : code);             /* a move: IECODE_NOBUTTON */
    WR16(w->ie + 8, qual);
    return w->ie;
}

/* GM_GOACTIVE / GM_HANDLEINPUT { id, GInfo, IEvent, Termination, Mouse X 16, Y 18 } and what
 * came of it: 0 while the gadget stays active */
static uint32_t fg_send(qrx_mos_t *m, robj_t *w, robj_t *f, uint32_t method, uint32_t cls, uint32_t code,
                        uint32_t qual, int x, int y, uint16_t *rcode)
{
    uint32_t gi = win_gi(m, w), ie = fg_event(m, w, cls, code, qual), term = ie ? ie + 32u : 0, msg, res;
    if (term)
        WR32(term, 0);
    msg = fmsg(m, method, gi, ie, term, ((uint32_t)(x - f->x) & 0xFFFFu) << 16 | ((uint32_t)(y - f->y) & 0xFFFFu), 0);
    res = fdo(m, f, msg);
    if (!(res & (GMR_NOREUSE | GMR_REUSE | GMR_VERIFY)))
        return 0;                               /* GMR_MEACTIVE */
    fdo(m, f, fmsg(m, GM_GOINACTIVE, gi, 0, 0, 0, 0));
    if (w->fg == f->obj) {
        w->fg = 0;
        fg_keys(m, w->win, !w->rawonly);
    }
    if (res & GMR_VERIFY) {
        *rcode = term ? (uint16_t)RD32(term) : 0;
        return WMHI_GADGETUP | (RD16(f->obj + 38) & 0xFFFFu);
    }
    return 0;
}

/* a click on a gadget of the program's class: GM_HITTEST { id, GInfo, Mouse X 8, Y 10 }, GM_GOACTIVE */
static uint32_t fg_click(qrx_mos_t *m, robj_t *w, robj_t *f, uint32_t code, uint32_t qual, int x, int y,
                         uint16_t *rcode)
{
    uint32_t gi = win_gi(m, w), res;
    res = fdo(m, f, fmsg(m, GM_HITTEST, gi, ((uint32_t)(x - f->x) & 0xFFFFu) << 16 | ((uint32_t)(y - f->y) & 0xFFFFu),
                         0, 0, 0));
    if (!(res & GMR_GADGETHIT))
        return 0;
    w->fg = f->obj;
    fg_keys(m, w->win, 0);                      /* keys as RAWKEY while it has the input */
    return fg_send(m, w, f, GM_GOACTIVE, 0x8u, code, qual, x, y, rcode);
}

static void find_strings(robj_t *r, robj_t **out, int *n)
{
    int i;
    if (!r || *n >= 64)
        return;
    if (r->kind == R_STRING || r->kind == R_INTEGER)
        out[(*n)++] = r;
    if (r->kind == R_PAGE) {
        if (r->page >= 0 && r->page < r->nchild)
            find_strings(R(r->child[r->page]), out, n);
        return;
    }
    for (i = 0; i < r->nchild; i++)
        find_strings(R(r->child[i]), out, n);
    if (r->kind == R_CLICKTAB)
        find_strings(R(r->pagegroup), out, n);
}

static void sync_buf(qrx_mos_t *m, robj_t *r)
{
    size_t l = strlen(r->buf);
    if (!r->gbuf)
        r->gbuf = qrx_mos_alloc(m, MAX_TEXT, MEMF_CLEAR);
    if (r->gbuf)
        qrx_mos_put(m, r->gbuf, r->buf, (uint32_t)l + 1u);
    if (r->kind == R_INTEGER)
        r->number = (int32_t)strtol(r->buf, NULL, 10);
}

static char rawkey_char(uint32_t code, uint32_t qual)
{
    static const char lo[0x41] = "`1234567890-=\\\0" "0qwertyuiop[]\0" "123asdfghjkl;'\0\0" "456\0zxcvbnm,./\0" ".789 ";
    static const char up[0x41] = "~!@#$%^&*()_+|\0" "0QWERTYUIOP{}\0" "123ASDFGHJKL:\"\0\0" "456\0ZXCVBNM<>?\0" ".789 ";
    if (code >= 0x41)
        return 0;
    return (qual & 3u) ? up[code] : lo[code];
}

/* one IDCMP message of the window: a WMHI_ result or WMHI_LASTMSG for none */
static uint32_t win_msg(qrx_mos_t *m, qrx_os4_t *o, robj_t *w, uint32_t cls, uint32_t code, uint32_t qual, int mx,
                        int my, uint16_t *rcode)
{
    int bl, bt, iw, ih, x, y;
    robj_t *g;
    win_inner(m, w, &bl, &bt, &iw, &ih);
    x = mx - bl;
    y = my - bt;
    ro_os4 = o;
    if (w->fg && (cls == 0x8u || cls == 0x10u || cls == 0x400u || cls == 0x400000u)) {
        /* a gadget of the program's class has the input: mouse, keys and ticks are its */
        robj_t *f = R(w->fg);
        if (!f)
            w->fg = 0;
        else if (cls == 0x8u && code == 0x68u && hit(m, R(w->layout), x, y) != f) {
            fdo(m, f, fmsg(m, GM_GOINACTIVE, win_gi(m, w), 1, 0, 0, 0));      /* a click elsewhere: abort */
            w->fg = 0;
            fg_keys(m, w->win, !w->rawonly);
        } else
            return fg_send(m, w, f, GM_HANDLEINPUT, cls, code, qual, x, y, rcode);
    }
    switch (cls) {
    case 0x200u:                                    /* IDCMP_CLOSEWINDOW */
        return WMHI_CLOSEWINDOW;
    case 0x2u:                                      /* IDCMP_NEWSIZE */
        w->full_next = 1;
        win_render(m, w);
        return WMHI_NEWSIZE;
    case 0x4u:                                      /* IDCMP_REFRESHWINDOW */
        w->full_next = 1;
        win_render(m, w);
        return 0;
    case 0x40000u:
        return WMHI_ACTIVE;
    case 0x80000u:
        return WMHI_INACTIVE;
    case 0x100u:                                    /* IDCMP_MENUPICK */
        if (code == 0xFFFFu)
            return 0;
        *rcode = (uint16_t)code;
        return WMHI_MENUPICK | (code & 0xFFFFu);
    case 0x8u:                                      /* IDCMP_MOUSEBUTTONS */
        if (code == 0x68u) {                        /* SELECTDOWN */
            g = hit(m, R(w->layout), x, y);
            w->pressed = g;
            if (g && g->kind == R_SPACE) {
                g->smx = x - g->x;
                g->smy = y - g->y;
            }
            if (!g) {
                w->focus = NULL;
                win_render(m, w);
                return 0;
            }
            if (g->kind == R_FOREIGN || (g->kind == R_TEXTEDITOR && !g->readonly)) {
                /* (texteditor.gadget: through its class, AmiRocket's composer is a subclass) */
                w->pressed = NULL;
                w->focus = NULL;
                return fg_click(m, w, g, code, qual, x, y, rcode);
            }
            if (g->kind == R_STRING || g->kind == R_INTEGER) {
                /* a click only activates it: its GADGETUP comes with Return or Tab, as Intuition's
                 * (AmiRocket logs in on the password field's GADGETUP) */
                w->pressed = NULL;
                w->focus = g;
                g->cursor = (int)strlen(g->buf);
                win_render(m, w);
                return 0;
            }
            w->focus = NULL;
            if (g->kind == R_LISTBROWSER) {
                int titles = g->titles ? LINE_H + 3 : 0, row = (y - g->y - 2 - titles) / LINE_H + g->top;
                int n = list_count(m, g->list);
                uint32_t now = (uint32_t)qrx_mos_now_ms(), nd;
                int k = 0;
                if (x >= g->x + g->w - 14) {        /* the scroller: a page up or down */
                    int rows = (g->h - 4 - titles) / LINE_H;
                    g->top += y < g->y + g->h / 2 ? -rows : rows;
                    if (g->top > n - rows) g->top = n - rows;
                    if (g->top < 0) g->top = 0;
                    win_render(m, w);
                    return 0;
                }
                if (row < 0 || row >= n)
                    return 0;
                g->relevent = row == g->active && now - g->last_click_ms < 500u ? 16 : 1;   /* LBRE_DOUBLECLICK */
                g->last_click_ms = now;
                g->active = row;
                for (nd = list_first(m, g->list); nd; nd = list_next(m, nd), k++)
                    WR32(nd + LBN_FLAGS, k == row ? (RD32(nd + LBN_FLAGS) | LBNF_SELECTED) : (RD32(nd + LBN_FLAGS) & ~LBNF_SELECTED));
                win_render(m, w);
                *rcode = (uint16_t)row;
                return WMHI_GADGETUP | (g->id & 0xFFFFu);
            }
            if (g->kind == R_CLICKTAB) {
                int k, n = item_count(m, g), tx = g->x + 2;
                char t[MAX_TEXT];
                if (y >= g->y + LINE_H + 8)
                    return 0;
                for (k = 0; k < n; k++) {
                    int tw;
                    item_text(m, g, k, t, sizeof(t));
                    tw = text_w(t) + 20;
                    if (x >= tx && x < tx + tw) {
                        g->active = k;
                        if (R(g->pagegroup))
                            R(g->pagegroup)->page = k;
                        win_render(m, w);
                        *rcode = (uint16_t)k;
                        return WMHI_GADGETUP | (g->id & 0xFFFFu);
                    }
                    tx += tw;
                }
                return 0;
            }
            if (g->kind == R_SPEEDBAR) {            /* the button under the pointer, sent at SELECTUP */
                uint32_t nd;
                int k = 0, tx = g->x + 2, ih;
                g->active = -1;
                for (nd = list_first(m, g->list); nd; nd = list_next(m, nd), k++) {
                    int bw = sb_button_w(m, nd, &ih);
                    if (x >= tx && x < tx + bw) {
                        if (!(RD32(nd + SBN_STATE) & 7u))
                            g->active = k;
                        break;
                    }
                    tx += bw;
                }
                win_render(m, w);
                return 0;
            }
            if (g->kind == R_RADIO) {
                int k = (y - g->y - 2) / LINE_H, n = item_count(m, g);
                if (k >= 0 && k < n) {
                    g->active = k;
                    win_render(m, w);
                    *rcode = (uint16_t)k;
                    return WMHI_GADGETUP | (g->id & 0xFFFFu);
                }
                return 0;
            }
            win_render(m, w);                       /* pressed look */
            return 0;
        }
        if (code == 0xE8u) {                        /* SELECTUP */
            g = w->pressed;
            w->pressed = NULL;
            if (!g)
                return 0;
            if (hit(m, R(w->layout), x, y) != g) {
                win_render(m, w);
                return 0;
            }
            if (g->kind == R_CHECKBOX)
                g->selected = !g->selected;
            if (g->kind == R_SPEEDBAR) {
                uint32_t nd;
                int k = 0;
                for (nd = list_first(m, g->list); nd && k < g->active; nd = list_next(m, nd))
                    k++;
                win_render(m, w);
                if (g->active < 0 || !nd)
                    return 0;
                g->active = -1;
                *rcode = (uint16_t)RD32(nd + NODE_NUM);
                return WMHI_GADGETUP | (g->id & 0xFFFFu);
            }
            if (g->kind == R_CHOOSER) {
                int n = item_count(m, g);
                g->active = n ? (g->active + 1) % n : 0;
                *rcode = (uint16_t)g->active;
            }
            if (g->kind == R_BUTTON && g->selected >= 0)
                *rcode = 0;
            if (g->kind == R_SCROLLER || g->kind == R_SLIDER) {
                int pos = g->orient ? y - g->y : x - g->x, span = g->orient ? g->h : g->w;
                if (g->kind == R_SLIDER)
                    g->level = g->lmin + (g->lmax - g->lmin) * pos / (span ? span : 1);
                else
                    g->stop = g->stotal * pos / (span ? span : 1);
            }
            if (g->kind == R_CHECKBOX)
                *rcode = (uint16_t)g->selected;
            win_render(m, w);
            if (g->kind == R_LISTBROWSER || g->kind == R_CLICKTAB || g->kind == R_RADIO)
                return 0;
            return WMHI_GADGETUP | (g->id & 0xFFFFu);
        }
        return 0;
    case 0x400u: case 0x200000u: {                  /* IDCMP_RAWKEY, IDCMP_VANILLAKEY */
        robj_t *f = w->focus;
        char ch = cls == 0x200000u ? (char)code : 0;
        if (cls == 0x400u && (code & 0x80u))
            return 0;
        if (!f) {
            *rcode = (uint16_t)code;
            return (cls == 0x400u ? WMHI_RAWKEY : WMHI_VANILLAKEY) | (code & 0xFFu);
        }
        if (cls == 0x200000u && (code == 13u || code == 9u || code == 8u || code == 127u)) {
            /* the editing keys as VANILLAKEY: as their RAWKEY */
            code = code == 13u ? 0x44u : code == 9u ? 0x42u : code == 8u ? 0x41u : 0x46u;
            cls = 0x400u;
            ch = 0;
        }
        if (cls == 0x400u) {
            size_t l = strlen(f->buf);
            if (code == 0x4Fu && f->cursor > 0) f->cursor--;
            else if (code == 0x4Eu && f->cursor < (int)l) f->cursor++;
            else if (code == 0x41u && f->cursor > 0) {          /* backspace */
                memmove(f->buf + f->cursor - 1, f->buf + f->cursor, l - (size_t)f->cursor + 1);
                f->cursor--;
            } else if (code == 0x46u && f->cursor < (int)l)     /* delete */
                memmove(f->buf + f->cursor, f->buf + f->cursor + 1, l - (size_t)f->cursor);
            else if (code == 0x44u || code == 0x43u) {          /* return */
                sync_buf(m, f);
                w->focus = NULL;
                win_render(m, w);
                *rcode = 0;
                return WMHI_GADGETUP | (f->id & 0xFFFFu);
            } else if (code == 0x42u) {                         /* tab: the next string gadget */
                robj_t *all[64];
                int n = 0, k;
                find_strings(R(w->layout), all, &n);
                for (k = 0; k < n; k++)
                    if (all[k] == f) {
                        w->focus = all[(k + 1) % n];
                        w->focus->cursor = (int)strlen(w->focus->buf);
                        break;
                    }
                /* GA_TabCycle: Intuition ends the gadget with a GADGETUP whose code is the Tab (9) */
                sync_buf(m, f);
                win_render(m, w);
                *rcode = 9;
                return WMHI_GADGETUP | (f->id & 0xFFFFu);
            } else
                ch = rawkey_char(code, qual);
        }
        if (ch >= 32 && (int)strlen(f->buf) < f->maxchars && strlen(f->buf) < MAX_TEXT - 1) {
            size_t l = strlen(f->buf);
            if (f->kind == R_INTEGER && !(ch >= '0' && ch <= '9') && ch != '-')
                return 0;
            memmove(f->buf + f->cursor + 1, f->buf + f->cursor, l - (size_t)f->cursor + 1);
            f->buf[f->cursor++] = ch;
        }
        sync_buf(m, f);
        win_render(m, w);
        return 0;
    }
    default:
        return 0;
    }
}

static uint32_t win_input(qrx_mos_t *m, qrx_os4_t *o, robj_t *w, uint32_t codeptr)
{
    uint32_t port, d[8], a[6], im, res = 0;
    uint16_t rcode = 0;
    int k;
    (void)o;
    if (!w->open || !w->win)
        return 0;
    port = RD32(w->win + 86);
    if (!port)
        return 0;
    for (k = 0; k < 256; k++) {
        uint32_t cls, code, qual;
        int mx, my;
        if (w->sharedport) {
            /* a shared port: this window's first message, out of the list */
            uint32_t n = RD32(port + 20), guard = 0;
            while (n && RD32(n) && RD32(n + 44) != w->win && guard++ < 4096)
                n = RD32(n);
            if (!n || !RD32(n))
                break;
            im = n;
            WR32(RD32(n + 4), RD32(n));             /* pred->succ = succ */
            WR32(RD32(n) + 4, RD32(n + 4));         /* succ->pred = pred */
        } else {
            memset(d, 0xFF, sizeof(d));
            memset(a, 0xFF, sizeof(a));
            a[0] = port;
            im = qrx_os4_mos_call(m, "exec.library", -372, d, a);      /* GetMsg */
            if (!im)
                break;
        }
        cls = RD32(im + 20);
        code = RD16(im + 24);
        qual = RD16(im + 26);
        mx = (int16_t)RD16(im + 32);
        my = (int16_t)RD16(im + 34);
        if (w->ihook && (cls & w->ihookbits))
            qrx_os4_call_hook(m, w->ihook, w->obj, im);      /* (A0 hook, A2 window object, A1 message) */
        memset(a, 0xFF, sizeof(a));
        a[1] = im;
        qrx_os4_mos_call(m, "exec.library", -378, d, a);               /* ReplyMsg */
        rcode = 0;
        res = win_msg(m, o, w, cls, code, qual, mx, my, &rcode);
        {   /* QRX_REACTION_LOG=2: every message of the window, with what came of it */
            const char *lv = getenv("QRX_REACTION_LOG");
            if (lv && lv[0] == '3' && (res >> 16) == 2u) {
                /* QRX_REACTION_LOG=3: the program's next 300 library calls after a gadget */
                m->trace_task = m->cur;
                m->trace_left = 300;
            }
            if (lv && lv[0] >= '2')
                qrx_mos_log(m, "ReAction: window %08x%s: IDCMP 0x%08x code 0x%x at %d,%d -> 0x%08x", w->win,
                            w->sharedport ? " (shared port)" : "", cls, code, mx, my, res);
        }
        if (res && getenv("QRX_REACTION_LOG"))
            qrx_mos_log(m, "ReAction: WM_HANDLEINPUT -> 0x%08x code %u (IDCMP 0x%08x at %d,%d)", res, rcode, cls, mx, my);
        if (res)
            break;
    }
    if (res && codeptr)
        WR16(codeptr, rcode);
    return res;
}

/* -------------------------------------------------------------------- attributes */

static void set_list_selection(qrx_mos_t *m, robj_t *r)
{
    uint32_t nd;
    int k = 0;
    for (nd = list_first(m, r->list); nd; nd = list_next(m, nd), k++)
        WR32(nd + LBN_FLAGS, k == r->active && r->active >= 0 ? (RD32(nd + LBN_FLAGS) | LBNF_SELECTED)
                                                             : (RD32(nd + LBN_FLAGS) & ~LBNF_SELECTED));
}

static void set_attrs(qrx_mos_t *m, robj_t *r, uint32_t tags, int is_new)
{
    int cur = -1, i;
    uint32_t g = 0;
    while (tags && g++ < 1024) {
        uint32_t t = RD32(tags), v = RD32(tags + 4);
        if (t == 0)
            break;
        if (t == 1) { tags += 8; continue; }                         /* TAG_IGNORE */
        if (t == 2) { tags = v; continue; }                          /* TAG_MORE */
        if (t == 3) { tags += 8 * (v + 1); continue; }               /* TAG_SKIP */
        if (r->kind == R_TEXTEDITOR && (t & 0xFFFFF000u) == 0x45000u)
            t = TEXTEDITOR_Dummy + (t & 0xFFFu);    /* gadgets/texteditor.h redefines TEXTEDITOR_Dummy as 0x45000 */
        if (r->kind == R_WINDOW && t >= TU + 0x63u && t <= TU + 0xC0u) {
            /* keep the window's WA_ tags for OpenWindowTagList (the tag list itself is gone by then) */
            for (i = 0; i < r->nwa && r->wa[i][0] != t; i++)
                ;
            if (i < 32) {
                r->wa[i][0] = t;
                r->wa[i][1] = v;
                if (i == r->nwa) r->nwa++;
            }
        }
        switch (t) {
        case GA_ID: r->id = v; break;
        case GA_UserData: r->userdata = v; break;
        case GA_Image:
            r->image = v;
            break;
        case GA_Text: r->text = v; break;
        case GA_Disabled: r->disabled = v != 0; break;
        case GA_Selected: r->selected = v != 0; break;
        case GA_ReadOnly: r->readonly = v != 0; break;
        case LABEL_Dummy + 1: r->text = v; break;                     /* LABEL_Text */
        /* layout */
        case LAYOUT_Dummy + 1: r->orient = v ? 1 : 0; break;
        case LAYOUT_Dummy + 7: r->even = v != 0; break;
        case LAYOUT_Dummy + 9: r->inner = (int)v; break;
        case LAYOUT_Dummy + 15: r->bevel = (int)v; break;
        case LAYOUT_Dummy + 16: r->label = v; break;
        case LAYOUT_Dummy + 37: if (!v) r->inner = 0; break;         /* SpaceInner FALSE */
        case LAYOUT_Dummy + 38: r->outer = v ? 4 : 0; break;          /* SpaceOuter */
        case LAYOUT_Dummy + 20: case LAYOUT_Dummy + 21: case PAGE_Dummy + 1:   /* AddChild, AddImage, PAGE_Add */
            if (v && r->nchild < MAX_CHILD) {
                cur = r->nchild++;
                r->child[cur] = v;
                foreign_adopt(m, v);
                r->clabel[cur] = 0;
                r->cwx[cur] = r->cwy[cur] = 100;
                r->cminw[cur] = r->cminh[cur] = r->cmaxw[cur] = r->cmaxh[cur] = 0;
                if (R(v) && (R(v)->kind == R_LABEL || R(v)->kind == R_BITMAP || R(v)->kind == R_SPACE)) {
                    if (R(v)->kind == R_LABEL) r->cwx[cur] = r->cwy[cur] = 0;
                }
                if (R(v) && R(v)->kind == R_BUTTON && r->orient == 1)
                    r->cwy[cur] = 0;
                if (R(v) && (R(v)->kind == R_STRING || R(v)->kind == R_CHOOSER || R(v)->kind == R_CHECKBOX ||
                             R(v)->kind == R_INTEGER || R(v)->kind == R_GETFILE) )
                    r->orient == 1 ? (void)(r->cwy[cur] = 0) : (void)(r->cwy[cur] = 0);
                if (r->parentwin && R(v))
                    set_parent(R(v), r->parentwin);
            }
            break;
        case LAYOUT_Dummy + 19:                                       /* RemoveChild */
            for (i = 0; i < r->nchild; i++)
                if (r->child[i] == v) {
                    memmove(&r->child[i], &r->child[i + 1], (size_t)(r->nchild - i - 1) * sizeof(r->child[0]));
                    memmove(&r->clabel[i], &r->clabel[i + 1], (size_t)(r->nchild - i - 1) * sizeof(r->clabel[0]));
                    memmove(&r->cwx[i], &r->cwx[i + 1], (size_t)(r->nchild - i - 1) * sizeof(int));
                    memmove(&r->cwy[i], &r->cwy[i + 1], (size_t)(r->nchild - i - 1) * sizeof(int));
                    r->nchild--;
                    break;
                }
            cur = -1;
            break;
        case LAYOUT_Dummy + 22:                                       /* ModifyChild */
            cur = -1;
            for (i = 0; i < r->nchild; i++)
                if (r->child[i] == v)
                    cur = i;
            break;
        case CHILD_Dummy + 12: if (cur >= 0) r->clabel[cur] = v; break;
        case CHILD_Dummy + 5: if (cur >= 0) r->cwx[cur] = (int)v; break;
        case CHILD_Dummy + 6: if (cur >= 0) r->cwy[cur] = (int)v; break;
        case CHILD_Dummy + 1: if (cur >= 0) r->cminw[cur] = (int)v; break;
        case CHILD_Dummy + 2: if (cur >= 0) r->cminh[cur] = (int)v; break;
        case CHILD_Dummy + 3: if (cur >= 0) r->cmaxw[cur] = (int)v; break;
        case CHILD_Dummy + 4: if (cur >= 0) r->cmaxh[cur] = (int)v; break;
        case CHILD_Dummy + 7:                                         /* ReplaceObject */
            if (cur >= 0) {
                r->child[cur] = v;
                if (r->parentwin && R(v))
                    set_parent(R(v), r->parentwin);
            }
            break;
        case PAGE_Dummy + 3: r->page = (int)v; break;                 /* PAGE_Current */
        /* string, integer */
        case STRINGA_Dummy + 0x12:                                    /* STRINGA_TextVal */
            gstr(m, v, r->buf, sizeof(r->buf));
            r->cursor = (int)strlen(r->buf);
            sync_buf(m, r);
            break;
        case STRINGA_Dummy + 1: r->maxchars = (int)v > 0 && (int)v < MAX_TEXT ? (int)v : MAX_TEXT - 1; break;
        case INTEGER_Dummy + 1:
            r->number = (int32_t)v;
            snprintf(r->buf, sizeof(r->buf), "%d", (int)r->number);
            sync_buf(m, r);
            break;
        case INTEGER_Dummy + 3: r->nmin = (int32_t)v; break;
        case INTEGER_Dummy + 4: r->nmax = (int32_t)v; break;
        /* chooser, clicktab, radio, listbrowser */
        case BITMAP_SourceFile:
            if (r->kind == R_BITMAP)
                r->pix = load_picture(m, v, &r->pw, &r->ph);
            break;
        case CHOOSER_Dummy + 4: case CLICKTAB_Dummy + 1: case RADIOBUTTON_Dummy + 1: case LISTBROWSER_Dummy + 3:
        case SPEEDBAR_Buttons:
            r->list = v == 0xFFFFFFFFu ? 0 : v;
            if (r->kind == R_LISTBROWSER && r->active >= 0)
                set_list_selection(m, r);
            break;
        case CHOOSER_Dummy + 12: r->array = v; break;                 /* LabelArray */
        case CHOOSER_Dummy + 5: case CLICKTAB_Dummy + 2: case RADIOBUTTON_Dummy + 4:
            r->active = (int)v;
            if (r->kind == R_CLICKTAB && R(r->pagegroup))
                R(r->pagegroup)->page = r->active;
            break;
        case CHOOSER_Dummy + 3: r->text = v; break;                   /* CHOOSER_Title */
        case CLICKTAB_Dummy + 5:                                      /* PageGroup */
            r->pagegroup = v;
            if (R(v)) {
                R(v)->page = r->active;
                if (r->parentwin)
                    set_parent(R(v), r->parentwin);
            }
            break;
        case LISTBROWSER_Dummy + 4:                                   /* Selected */
            r->active = (int)v;
            if (r->kind == R_LISTBROWSER)
                set_list_selection(m, r);
            break;
        case LISTBROWSER_Dummy + 1: r->top = (int)v; break;
        case LISTBROWSER_Dummy + 8: r->colinfo = v; break;
        case LISTBROWSER_Dummy + 17: r->titles = v != 0; break;
        case LISTBROWSER_Dummy + 18: r->showsel = v != 0; break;
        case LISTBROWSER_Dummy + 34:                                  /* Position: LBP_ */
            if (v == 0) r->top = 0;
            break;
        /* scroller, slider, fuelgauge */
        case SCROLLER_Dummy + 1: r->stop = (int32_t)v; break;
        case SCROLLER_Dummy + 2: r->svisible = (int32_t)v; break;
        case SCROLLER_Dummy + 3: r->stotal = (int32_t)v; break;
        /* SCROLLER_/SLIDER_Orientation: SORIENT_HORIZ is FREEHORIZ (2), SORIENT_VERT FREEVERT (4);
         * FUELGAUGE_Orientation: FGORIENT_HORIZ 0, FGORIENT_VERT 1 */
        case SCROLLER_Dummy + 4: case SLIDER_Dummy + 4: r->orient = (v & 4u) ? 1 : 0; break;
        case FUELGAUGE_Dummy + 4: r->orient = v == 1; break;
        case SLIDER_Dummy + 1: case FUELGAUGE_Dummy + 1: r->lmin = (int32_t)v; break;
        case SLIDER_Dummy + 2: case FUELGAUGE_Dummy + 2: r->lmax = (int32_t)v; break;
        case SLIDER_Dummy + 3: case FUELGAUGE_Dummy + 3: r->level = (int32_t)v; break;
        case SPACE_Dummy + 1: r->spaceh = (int)v; break;
        case SPACE_Dummy + 2: r->spacew = (int)v; break;
        case SPACE_Dummy + 7: r->shook = v; break;                    /* SPACE_RenderHook */
        case TEXTEDITOR_Dummy + 0x02:                                 /* GA_TEXTEDITOR_Contents */
            gstr(m, v, r->buf, sizeof(r->buf));
            r->cursor = (int)strlen(r->buf);
            break;
        case TEXTEDITOR_Dummy + 0x19: r->readonly = v != 0; break;    /* GA_TEXTEDITOR_ReadOnly */
        case TEXTEDITOR_Dummy + 0x04: case TEXTEDITOR_Dummy + 0x05: {  /* CursorX, CursorY */
            int k, x = 0, y = 0;
            if (t == TEXTEDITOR_Dummy + 0x04) r->smx = (int)v; else r->smy = (int)v;
            for (k = 0; r->buf[k] && !(y == r->smy && (x == r->smx || r->buf[k] == '\n')); k++) {
                if (r->buf[k] == '\n') { y++; x = 0; } else x++;
            }
            r->cursor = k;
            break;
        }
        /* getfile */
        case GETFILE_Dummy + 8: case GETFILE_Dummy + 6:               /* FullFile, File */
            gstr(m, v, r->buf, sizeof(r->buf));
            sync_buf(m, r);
            break;
        case GETFILE_Dummy + 7:                                       /* Drawer */
            if (!r->buf[0]) {
                gstr(m, v, r->buf, sizeof(r->buf));
                sync_buf(m, r);
            }
            break;
        /* window */
        case WINDOW_Dummy + 5: r->layout = v; break;                  /* WINDOW_Layout */
        case WINDOW_Dummy + 6: r->userdata = v; break;
        case WINDOW_Dummy + 14: r->pos = (int)v; break;               /* WINDOW_Position */
        case WINDOW_Dummy + 4: r->menustrip = v; break;
        case WINDOW_Dummy + 13: r->appport = v; break;
        case WINDOW_Dummy + 7: r->sharedport = v; break;              /* WINDOW_SharedPort */
        case WINDOW_Dummy + 15: r->ihook = v; break;                  /* WINDOW_IDCMPHook */
        case WINDOW_Dummy + 16: r->ihookbits = v; break;              /* WINDOW_IDCMPHookBits */
        case TU + 0x64u: r->wl = (int)v; break;                       /* WA_Left */
        case TU + 0x65u: r->wt = (int)v; break;
        case TU + 0x66u: if ((int)v - 8 > r->ww) r->ww = (int)v - 8; break;     /* WA_Width */
        case TU + 0x67u: if ((int)v - 22 > r->wh) r->wh = (int)v - 22; break;
        case TU + 0x76u: r->ww = (int)v; break;                       /* WA_InnerWidth */
        case TU + 0x77u: r->wh = (int)v; break;
        case TU + 0x6Eu: r->title = v; break;                         /* WA_Title */
        /* requester */
        case REQ_Dummy + 2: r->title = v; break;
        case REQ_Dummy + 3: r->body = v; break;
        case REQ_Dummy + 4: r->gadgets = v; break;
        case REQ_Dummy + 8: r->varargs = v; break;                    /* REQ_VarArgs */
        default:
            break;
        }
        tags += 8;
    }
    (void)is_new;
}

static uint32_t get_attr(qrx_mos_t *m, robj_t *r, uint32_t a, uint32_t st, int *known)
{
    *known = 1;
    if (r->kind == R_TEXTEDITOR && (a & 0xFFFFF000u) == 0x45000u)
        a = TEXTEDITOR_Dummy + (a & 0xFFFu);
    switch (a) {
    case GA_ID: return r->id;
    case GA_UserData: return r->userdata;
    case 0x85019006u: case 0x85019007u:           /* BITMAP_Width/Height: the image's size */
        if (r->kind != R_BITMAP) {
            *known = 0;
            return 0;
        }
        if (r->pix)
            return a == 0x85019006u ? (uint32_t)r->pw : (uint32_t)r->ph;
        return a == 0x85019006u ? (r->w > 0 ? (uint32_t)r->w : 16u) : (r->h > 0 ? (uint32_t)r->h : 16u);
    case GA_Selected: return (uint32_t)r->selected;
    case GA_Disabled: return (uint32_t)r->disabled;
    case STRINGA_Dummy + 0x12: sync_buf(m, r); return r->gbuf;
    case TEXTEDITOR_Dummy + 0x04: case TEXTEDITOR_Dummy + 0x05: {      /* GA_TEXTEDITOR_CursorX, Y */
        int k, x = 0, y = 0;
        for (k = 0; k < r->cursor && r->buf[k]; k++) {
            if (r->buf[k] == '\n') { y++; x = 0; } else x++;
        }
        return (uint32_t)(a == TEXTEDITOR_Dummy + 0x04 ? x : y);
    }
    case TEXTEDITOR_Dummy + 0x0c: return 1;                           /* GA_TEXTEDITOR_HasChanged */
    case TEXTEDITOR_Dummy + 0x02: sync_buf(m, r); return r->gbuf;
    case SPACE_Dummy + 3: return (uint32_t)r->smx;                     /* SPACE_MouseX */
    case SPACE_Dummy + 4: return (uint32_t)r->smy;
    case SPACE_Dummy + 6: {                                           /* SPACE_AreaBox: window coordinates */
        robj_t *w = r->parentwin ? R(r->parentwin) : NULL;
        int bl = 0, bt = 0, iw, ih;
        if (!r->sbox && !(r->sbox = qrx_mos_alloc(m, 8, MEMF_CLEAR)))
            return 0;
        if (w && w->win)
            win_inner(m, w, &bl, &bt, &iw, &ih);
        WR16(r->sbox, bl + r->x);
        WR16(r->sbox + 2, bt + r->y);
        WR16(r->sbox + 4, r->w > 0 ? r->w : 0);
        WR16(r->sbox + 6, r->h > 0 ? r->h : 0);
        return r->sbox;
    }
    case INTEGER_Dummy + 1: return (uint32_t)r->number;
    case CHOOSER_Dummy + 5: case CLICKTAB_Dummy + 2: case RADIOBUTTON_Dummy + 4: return (uint32_t)r->active;
    case LISTBROWSER_Dummy + 4: return (uint32_t)r->active;
    case LISTBROWSER_Dummy + 5: {                                     /* SelectedNode */
        uint32_t nd;
        int k = 0;
        for (nd = list_first(m, r->list); nd; nd = list_next(m, nd), k++)
            if (k == r->active)
                return nd;
        return 0;
    }
    case LISTBROWSER_Dummy + 37: return (uint32_t)r->relevent;
    case LISTBROWSER_Dummy + 38: return r->active >= 0 ? 1u : 0u;
    case LISTBROWSER_Dummy + 1: return (uint32_t)r->top;
    case LISTBROWSER_Dummy + 44: return (uint32_t)list_count(m, r->list);
    case LISTBROWSER_Dummy + 3: case CHOOSER_Dummy + 4: case CLICKTAB_Dummy + 1: return r->list;
    case SCROLLER_Dummy + 1: return (uint32_t)r->stop;
    case SLIDER_Dummy + 3: case FUELGAUGE_Dummy + 3: return (uint32_t)r->level;
    case GETFILE_Dummy + 8: case GETFILE_Dummy + 6: case GETFILE_Dummy + 7: sync_buf(m, r); return r->gbuf;
    case WINDOW_Dummy + 1: return r->open ? r->win : 0;               /* WINDOW_Window */
    case WINDOW_Dummy + 2: {                                          /* WINDOW_SigMask */
        uint32_t port = r->open && r->win ? RD32(r->win + 86) : 0;
        return port ? 1u << (RD8(port + 15) & 31u) : 0;
    }
    case WINDOW_Dummy + 5: return r->layout;
    case WINDOW_Dummy + 6: return r->userdata;
    default:
        (void)st;
        *known = 0;
        return 0;
    }
}

/* redraws the window r is in, when it is open */
static void touch(qrx_mos_t *m, robj_t *r)
{
    robj_t *w = r->kind == R_WINDOW ? r : r->parentwin ? R(r->parentwin) : NULL;
    if (w && w->open)
        win_render(m, w);
}

static void dispose_tree(qrx_mos_t *m, qrx_os4_t *o, robj_t *r);

static void dispose_obj(qrx_mos_t *m, qrx_os4_t *o, uint32_t obj)
{
    uint32_t msg;
    if (!obj || !qrx_os4_boopsi_is_obj(obj))
        return;
    msg = qrx_mos_alloc(m, 8, MEMF_CLEAR);
    if (!msg)
        return;
    WR32(msg, OM_DISPOSE);
    qrx_os4_boopsi_do(m, o, obj, msg);
    qrx_mos_dealloc(m, msg);
}

static void dispose_tree(qrx_mos_t *m, qrx_os4_t *o, robj_t *r)
{
    int i;
    for (i = 0; i < r->nchild; i++) {
        dispose_obj(m, o, r->child[i]);
        if (r->clabel[i])
            dispose_obj(m, o, r->clabel[i]);
    }
    r->nchild = 0;
}

/* texteditor.gadget: its text in buf (lines with \n), the cursor an offset in it. A click is
 * GM_HITTEST and GM_GOACTIVE through its class (a program's subclass sees the keys first),
 * the keys come as GM_HANDLEINPUT { id, GInfo, IEvent 8, Termination 12 }. */
static uint32_t ted_vec(qrx_mos_t *m, const char *s)
{
    uint32_t d[8], a[6], v, n = (uint32_t)strlen(s) + 1u;
    memset(d, 0, sizeof(d));
    memset(a, 0, sizeof(a));
    d[0] = n;
    d[1] = MEMF_CLEAR;
    v = qrx_os4_mos_call(m, "exec.library", -684, d, a);           /* AllocVec: the program FreeVecs it */
    if (v)
        qrx_mos_put(m, v, s, n);
    return v;
}

static void ted_insert(robj_t *r, const char *t)
{
    size_t l = strlen(r->buf), n = strlen(t);
    if (r->cursor > (int)l) r->cursor = (int)l;
    if (l + n >= MAX_TEXT) n = MAX_TEXT - 1 - l;
    memmove(r->buf + r->cursor + n, r->buf + r->cursor, l - (size_t)r->cursor + 1);
    memcpy(r->buf + r->cursor, t, n);
    r->cursor += (int)n;
}

static uint32_t ted_method(qrx_mos_t *m, robj_t *r, uint32_t id, uint32_t msg)
{
    switch (id) {
    case GM_HITTEST:
        return GMR_GADGETHIT;
    case GM_GOACTIVE:
        r->cursor = (int)strlen(r->buf);
        touch(m, r);
        return 0;                                               /* GMR_MEACTIVE */
    case GM_GOINACTIVE:
        touch(m, r);
        return 0;
    case GM_HANDLEINPUT: {
        uint32_t ie = RD32(msg + 8), code, qual;
        size_t l = strlen(r->buf);
        char ch[2] = { 0, 0 };
        if (!ie || RD8(ie + 4) != 1u)                           /* IECLASS_RAWKEY only */
            return 0;
        code = RD16(ie + 6);
        qual = RD16(ie + 8);
        if (code & 0x80u)
            return 0;
        switch (code) {
        case 0x44: case 0x43: ted_insert(r, "\n"); break;          /* Return, Enter */
        case 0x41:                                              /* Backspace */
            if (r->cursor > 0) {
                memmove(r->buf + r->cursor - 1, r->buf + r->cursor, l - (size_t)r->cursor + 1);
                r->cursor--;
            }
            break;
        case 0x46:                                              /* Del */
            if (r->cursor < (int)l)
                memmove(r->buf + r->cursor, r->buf + r->cursor + 1, l - (size_t)r->cursor);
            break;
        case 0x4F: if (r->cursor > 0) r->cursor--; break;        /* left */
        case 0x4E: if (r->cursor < (int)l) r->cursor++; break;   /* right */
        case 0x4C: case 0x4D:                                   /* up, down: line start / end */
            if (code == 0x4C) { while (r->cursor > 0 && r->buf[r->cursor - 1] != '\n') r->cursor--; }
            else { while (r->cursor < (int)l && r->buf[r->cursor] != '\n') r->cursor++; }
            break;
        case 0x45:                                              /* Esc: the gadget ends */
            touch(m, r);
            return GMR_NOREUSE;
        case 0x42: ted_insert(r, "\t"); break;
        default:
            ch[0] = rawkey_char(code, qual);
            if (!ch[0])
                return 0;
            ted_insert(r, ch);
            break;
        }
        touch(m, r);
        return 0;
    }
    case GM_TEXTEDITOR_ClearText:
        r->buf[0] = 0;
        r->cursor = 0;
        touch(m, r);
        return 1;
    case GM_TEXTEDITOR_ExportText:
        return ted_vec(m, r->buf);
    case GM_TEXTEDITOR_InsertText: {                            /* { id, GInfo, text, pos } */
        char t[MAX_TEXT];
        int32_t pos = (int32_t)RD32(msg + 12);
        gstr(m, RD32(msg + 8), t, sizeof(t));
        if (pos == 1) r->cursor = 0;                            /* GV_TEXTEDITOR_InsertText_Top */
        else if (pos == 2) r->cursor = (int)strlen(r->buf);     /* _Bottom */
        ted_insert(r, t);
        touch(m, r);
        return 1;
    }
    case GM_TEXTEDITOR_BlockInfo: {                             /* no marked block */
        int k;
        for (k = 2; k < 6; k++)
            if (RD32(msg + 4u * (uint32_t)k))
                WR32(RD32(msg + 4u * (uint32_t)k), 0);
        return 0;
    }
    default:                                                    /* ARexxCmd, AddChangeListener... */
        if (getenv("QRX_REACTION_LOG")) {
            char t[256] = "";
            if (id == GM_TEXTEDITOR_ARexxCmd)
                gstr(m, RD32(msg + 8), t, sizeof(t));
            qrx_mos_log(m, "ReAction: texteditor method 0x%x %s", id, t);
        }
        return 0;
    }
}

uint32_t qrx_os4_reaction_dispatch(qrx_mos_t *m, qrx_os4_t *o, int kind, uint32_t cl, uint32_t obj, uint32_t msg)
{
    uint32_t id = msg ? RD32(msg) : 0, res;
    robj_t *r = R(obj);
    ro_os4 = o;
    if (kind == R_TEXTEDITOR && r && (id <= GM_GOINACTIVE || (id >= GM_TEXTEDITOR_ARexxCmd && id <= GM_TEXTEDITOR_AddChangeListener)))
        return ted_method(m, r, id, msg);
    if (kind == R_TEXTEDITOR && r && (id == OM_SET || id == OM_UPDATE) && getenv("QRX_REACTION_LOG")) {
        uint32_t t = RD32(msg + 4);
        int k;
        for (k = 0; t && k < 16 && RD32(t); k++, t += 8)
            qrx_mos_log(m, "ReAction: texteditor set %08x = %08x", RD32(t), RD32(t + 4));
    }
    switch (id) {
    case OM_NEW:
        res = qrx_os4_boopsi_super(m, o, cl, obj, msg);
        if (!res)
            return 0;
        r = r_new(res, kind);
        if (r) {
            if (kind == R_PAGE)
                r->orient = 1;
            if (kind == R_LISTBROWSER || kind == R_CHOOSER || kind == R_CLICKTAB || kind == R_RADIO)
                r->active = kind == R_LISTBROWSER ? -1 : 0;
            if (kind == R_SCROLLER || kind == R_SLIDER)
                r->orient = 1;
            set_attrs(m, r, RD32(msg + 4), 1);
            if (kind == R_MENU) {
                /* MA_AddChild: children named at OM_NEW are added to it */
                uint32_t t = RD32(msg + 4), g = 0;
                while (t && g++ < 256) {
                    uint32_t tg = RD32(t), v = RD32(t + 4);
                    if (tg == 0)
                        break;
                    if (tg == 2) { t = v; continue; }
                    if (tg == 0x80440032u && R(v))
                        R(v)->menuparent = res;
                    t += 8;
                }
            }
            if (kind == R_LAYOUT && r->label && !r->bevel)
                r->bevel = 2;
            if (kind == R_STRING || kind == R_INTEGER || kind == R_GETFILE)
                sync_buf(m, r);
        }
        return res;
    case OM_SET: case OM_UPDATE:
        if (r) {
            int l0 = r->wl, t0 = r->wt, w0 = r->ww, h0 = r->wh;
            set_attrs(m, r, RD32(msg + 4), 0);
            if (r->kind == R_WINDOW && r->open && r->win &&
                (r->wl != l0 || r->wt != t0 || r->ww != w0 || r->wh != h0)) {
                /* WA_Left/Top/Width/Height (or Inner) on an open window: it moves and sizes */
                uint32_t a[6] = { r->win, 0, 0, 0, 0, 0 }, t = 0;
                int bw = RD8(r->win + 54) + RD8(r->win + 56), bh = RD8(r->win + 55) + RD8(r->win + 57);
                a[1] = (uint32_t)(r->wl >= 0 ? r->wl : 0);
                a[2] = (uint32_t)(r->wt >= 0 ? r->wt : 0);
                a[3] = (uint32_t)(r->ww > 0 ? r->ww + bw : RD16(r->win + 8));
                a[4] = (uint32_t)(r->wh > 0 ? r->wh + bh : RD16(r->win + 10));
                if (getenv("QRX_REACTION_LOG"))
                    qrx_mos_log(m, "ReAction: window %08x to %d,%d %dx%d", r->obj, (int)a[1], (int)a[2], (int)a[3], (int)a[4]);
                qrx_os4_intuition_call(m, o, "ChangeWindowBox", -486, a, &t);
            }
            touch(m, r);
        }
        if (kind == R_WINDOW || kind == R_REQUESTER || kind == R_MENU)
            return 1;
        qrx_os4_boopsi_super(m, o, cl, obj, msg);
        return 1;
    case OM_GET:
        if (r && r->kind == R_SPACE && (RD32(msg + 4) == SPACE_Dummy + 6u || RD32(msg + 4) == SPACE_Dummy + 10u)) {
            /* SPACE_AreaBox (struct IBox **) / SPACE_RenderBox (struct IBox *): the space's box in
             * the window, where the program draws itself */
            robj_t *w = r->parentwin ? R(r->parentwin) : NULL;
            int bl = 0, bt = 0, iw, ih;
            uint32_t st = RD32(msg + 8), box = st;
            if (w && w->open && w->win)
                win_inner(m, w, &bl, &bt, &iw, &ih);
            if (RD32(msg + 4) == SPACE_Dummy + 6u) {
                if (!r->sbox)
                    r->sbox = qrx_mos_alloc(m, 8, MEMF_CLEAR);
                box = r->sbox;
                if (st)
                    WR32(st, box);
            }
            if (box) {
                WR16(box, bl + r->x);
                WR16(box + 2, bt + r->y);
                WR16(box + 4, r->w);
                WR16(box + 6, r->h);
            }
            r->appdraw = 1;
            return 1;
        }
        if (r && r->kind == R_MENU && RD32(msg + 4) == 0x8044000Du) {
            /* MA_Parent: the menu or item it was added to (PuTTY walks up the menu with it) */
            if (RD32(msg + 8))
                WR32(RD32(msg + 8), r->menuparent);
            return 1;
        }
        if (r) {
            int known;
            uint32_t v = get_attr(m, r, RD32(msg + 4), RD32(msg + 8), &known);
            if (known) {
                if (RD32(msg + 8))
                    WR32(RD32(msg + 8), v);
                return 1;
            }
            {   /* an attribute this layer does not know: once each in the log */
                static uint32_t seen[64];
                unsigned i;
                for (i = 0; i < 64 && seen[i] && seen[i] != RD32(msg + 4); i++)
                    ;
                if (i < 64 && !seen[i]) {
                    seen[i] = RD32(msg + 4);
                    qrx_mos_log(m, "ReAction: OM_GET of attribute 0x%08x (object kind %d) not known", seen[i], (int)kind);
                }
            }
        }
        if (kind == R_WINDOW || kind == R_REQUESTER)
            return 0;
        return qrx_os4_boopsi_super(m, o, cl, obj, msg);
    case OM_DISPOSE:
        if (r) {
            if (kind == R_WINDOW) {
                win_close(m, o, r);
                if (r->layout)
                    dispose_obj(m, o, r->layout);
                if (r->canvas)
                    qrx_mos_dealloc(m, r->canvas);
            } else if (kind == R_LAYOUT || kind == R_PAGE) {
                dispose_tree(m, o, r);
            }
            if (r->gbuf)
                qrx_mos_dealloc(m, r->gbuf);
            r_free(r);
        }
        return qrx_os4_boopsi_super(m, o, cl, obj, msg);
    case WM_OPEN:
        return r ? win_open(m, o, r) : 0;
    case WM_CLOSE: case WM_ICONIFY:
        if (r)
            win_close(m, o, r);
        return 0;
    case WM_RETHINK:
        if (r)
            win_render(m, r);
        return 1;
    case WM_HANDLEINPUT:
        return r ? win_input(m, o, r, RD32(msg + 4)) : 0;
    case RM_OPENREQ:
        if (r) {
            char b[MAX_TEXT], g[256];
            gstr(m, r->body, b, sizeof(b));
            gstr(m, r->gadgets, g, sizeof(g));
            if (r->varargs)
                req_format(m, b, sizeof(b), r->varargs);
            fprintf(stderr, "[ReAction] requester: \"%s\" [%s] -> 1\n", b, g);
            {
                extern int qrx_os4_trace_after_dialog;
                if (qrx_os4_trace_after_dialog)
                    m->trace = 1;
            }
        }
        return 1;
    case 0x109u:                                    /* OM_ADDMEMBER { member } */
        if (r && kind == R_MENU && R(RD32(msg + 4)))
            R(RD32(msg + 4))->menuparent = obj;
        return qrx_os4_boopsi_super(m, o, cl, obj, msg);
    default:
        if (kind == R_WINDOW || kind == R_REQUESTER)
            return 0;
        return qrx_os4_boopsi_super(m, o, cl, obj, msg);
    }
}

/* REQ_VarArgs: the body text's RawDoFmt-style codes (%s %ld %lu %lx %d %u %x %c %%) with the arguments
 * as an array of 32-bit words (PuTTY's "%s" alone said nothing) */
static void req_format(qrx_mos_t *m, char *b, size_t size, uint32_t args)
{
    char in[MAX_TEXT], *o = b, *end = b + size - 1;
    const char *f = in;
    snprintf(in, sizeof(in), "%s", b);
    while (*f && o < end) {
        char spec[16], tmp[MAX_TEXT];
        size_t k = 0;
        uint32_t v;
        if (*f != '%') {
            *o++ = *f++;
            continue;
        }
        spec[k++] = *f++;
        while (*f && strchr("-0123456789.", *f) && k < sizeof(spec) - 3)
            spec[k++] = *f++;
        if (*f == 'l')
            f++;
        if (!*f)
            break;
        if (*f == '%') {
            *o++ = '%';
            f++;
            continue;
        }
        v = RD32(args);
        args += 4;
        spec[k++] = *f == 'd' || *f == 'i' ? 'd' : *f == 's' || *f == 'b' ? 's' : *f;
        spec[k] = 0;
        if (*f == 's' || *f == 'b') {
            char str[MAX_TEXT];
            gstr(m, v, str, sizeof(str));
            snprintf(tmp, sizeof(tmp), spec, str);
        } else if (*f == 'd' || *f == 'i')
            snprintf(tmp, sizeof(tmp), spec, (int)(int32_t)v);
        else if (*f == 'u' || *f == 'x' || *f == 'X' || *f == 'c')
            snprintf(tmp, sizeof(tmp), spec, (unsigned)v);
        else
            tmp[0] = 0;
        f++;
        for (k = 0; tmp[k] && o < end; k++)
            *o++ = tmp[k];
    }
    *o = 0;
}

/* -------------------------------------------------------------------- the libraries */

/* a ReAction class QRXOS4 has (its library opens even without an SDK interface table) */
int qrx_os4_reaction_known(const char *name)
{
    const char *b = strrchr(name, '/');
    unsigned k;
    b = b ? b + 1 : name;
    for (k = 0; k < NRCLASSES; k++)
        if (!strcmp(rclasses[k].id, b))
            return 1;
    return 0;
}

/* all classes public from the start: programs also ask for them by name */
void qrx_os4_reaction_init(qrx_mos_t *m)
{
    unsigned k;
    for (k = 0; k < MAX_ROBJ; k++)
        if (robjs[k]) {
            free(robjs[k]);
            robjs[k] = NULL;
        }
    for (k = 0; k < NRCLASSES; k++)
        qrx_os4_boopsi_rclass(m, rclasses[k].id, rclasses[k].super, rclasses[k].kind);
}

static uint32_t class_of_lib(qrx_mos_t *m, const char *lib)
{
    unsigned k;
    for (k = 0; k < NRCLASSES; k++)
        if (!strcmp(rclasses[k].lib, lib))
            return qrx_os4_boopsi_rclass(m, rclasses[k].id, rclasses[k].super, rclasses[k].kind);
    return 0;
}

static uint32_t class_of_name(qrx_mos_t *m, const char *name)
{
    const char *b = strrchr(name, '/');
    unsigned k;
    b = b ? b + 1 : name;
    for (k = 0; k < NRCLASSES; k++)
        if (!strcmp(rclasses[k].id, b))
            return qrx_os4_boopsi_rclass(m, rclasses[k].id, rclasses[k].super, rclasses[k].kind);
    return 0;
}

static uint32_t new_node(qrx_mos_t *m, int cols)
{
    uint32_t n = qrx_mos_alloc(m, LBN_COL0 + 8u * (uint32_t)(cols > 0 ? cols : 1) + 8u, MEMF_CLEAR);
    if (n)
        WR32(n + LBN_COLS, (uint32_t)(cols > 0 ? cols : 1));
    return n;
}

static void lb_copy_text(qrx_mos_t *m, uint32_t nd, uint32_t col)
{
    uint32_t s = RD32(nd + LBN_COL0 + 8u * col), cp;
    char tmp[MAX_TEXT];
    if (!s)
        return;
    gstr(m, s, tmp, sizeof(tmp));
    cp = qrx_mos_alloc(m, (uint32_t)strlen(tmp) + 1u, 0);
    if (cp) {
        qrx_mos_put(m, cp, tmp, (uint32_t)strlen(tmp) + 1u);
        WR32(nd + LBN_COL0 + 8u * col, cp);
    }
}

static void lb_node_attrs(qrx_mos_t *m, uint32_t nd, uint32_t tags, int get)
{
    uint32_t g = 0, col = 0, ncols = RD32(nd + LBN_COLS);
    while (tags && g++ < 512) {
        uint32_t t = RD32(tags), v = RD32(tags + 4);
        if (t == 0)
            break;
        if (t == 2) { tags = v; continue; }
        if (m->trace_left > 0 && m->cur == m->trace_task)    /* QRX_REACTION_LOG=3 */
            qrx_mos_log(m, "listbrowser node %08x %s tag %08x (LBNA+%d) %08x", nd, get ? "get" : "set", t,
                        (int)(t - LBNA_Dummy), v);
        if (t == LBNA_Dummy + 4) col = v < ncols ? v : 0;                                      /* LBNA_Column */
        else if (t == LBNA_Dummy + 1) { if (get) { if (v) WR32(v, RD32(nd + LBN_FLAGS) & LBNF_SELECTED ? 1 : 0); }
                                        else WR32(nd + LBN_FLAGS, v ? (RD32(nd + LBN_FLAGS) | LBNF_SELECTED) : (RD32(nd + LBN_FLAGS) & ~LBNF_SELECTED)); }
        else if (t == LBNA_Dummy + 3) { if (get) { if (v) WR32(v, RD32(nd + LBN_USER)); } else WR32(nd + LBN_USER, v); }
        else if (t == LBNA_Dummy + 5) {                                                         /* LBNCA_Text */
            if (get) { if (v) WR32(v, RD32(nd + LBN_COL0 + 8u * col)); }
            else {
                WR32(nd + LBN_COL0 + 8u * col, v);
                if (RD32(nd + LBN_COL0 + 8u * col + 4u) & 1u)                               /* copy flag set before */
                    lb_copy_text(m, nd, col);
            }
        } else if (t == LBNA_Dummy + 15 && !get) {                                              /* LBNCA_CopyText */
            /* the flag can come before or after LBNCA_Text: remember it for this column */
            WR32(nd + LBN_COL0 + 8u * col + 4u, v ? (RD32(nd + LBN_COL0 + 8u * col + 4u) | 1u) : (RD32(nd + LBN_COL0 + 8u * col + 4u) & ~1u));
            if (v)
                lb_copy_text(m, nd, col);
        } else if ((t == LBNA_Dummy + 6 || t == LBNA_Dummy + 26) && !get && v) {                /* LBNCA_Integer */
            char tmp[32];
            uint32_t cp;
            snprintf(tmp, sizeof(tmp), "%d", (int)RD32(v));
            cp = qrx_mos_alloc(m, (uint32_t)strlen(tmp) + 1u, 0);
            if (cp) {
                qrx_mos_put(m, cp, tmp, (uint32_t)strlen(tmp) + 1u);
                WR32(nd + LBN_COL0 + 8u * col, cp);
            }
        }
        tags += 8;
    }
}

static void simple_node_attrs(qrx_mos_t *m, uint32_t nd, uint32_t tags, int get)
{
    uint32_t g = 0;
    while (tags && g++ < 256) {
        uint32_t t = RD32(tags), v = RD32(tags + 4);
        if (t == 0)
            break;
        if (t == 2) { tags = v; continue; }
        if (t == CNA_Dummy + 1 || t == TNA_Dummy + 1 || t == RBNA_Label || t == SBNA_Text) {
            if (get) { if (v) WR32(v, RD32(nd + NODE_TEXT)); } else WR32(nd + NODE_TEXT, v);
        } else if (t == TNA_Dummy + 3) {                                   /* TNA_Number */
            if (get) { if (v) WR32(v, RD32(nd + NODE_NUM)); } else WR32(nd + NODE_NUM, v);
        } else if (t == CNA_Dummy + 6 || t == TNA_Dummy + 4) {
            if (!get) WR32(nd + NODE_FLAGS, v);
        } else if (t == SBNA_Image) {
            if (get) { if (v) WR32(v, RD32(nd + SBN_IMAGE)); } else WR32(nd + SBN_IMAGE, v);
        } else if (t == SBNA_Disabled || t == RBNA_Disabled) {
            if (get) { if (v) WR32(v, RD32(nd + SBN_STATE) & 1u); } else WR32(nd + SBN_STATE, (RD32(nd + SBN_STATE) & ~1u) | (v ? 1u : 0u));
        } else if (t == SBNA_Spacer || t == SBNA_Separator) {
            if (!get) WR32(nd + SBN_STATE, (RD32(nd + SBN_STATE) & ~6u) | (v ? (t == SBNA_Spacer ? 2u : 4u) : 0u));
        } else if (t == SBNA_UserData || t == RBNA_UserData) {
            if (get) { if (v) WR32(v, RD32(nd + NODE_USER)); } else WR32(nd + NODE_USER, v);
        } else if ((t & 0xFFFF0000u) == (CNA_Dummy & 0xFFFF0000u) && (t & 0xFFu) == 1) {
            if (get) { if (v) WR32(v, RD32(nd + NODE_TEXT)); } else WR32(nd + NODE_TEXT, v);
        }
        tags += 8;
    }
}

static void free_list(qrx_mos_t *m, uint32_t list)
{
    uint32_t nd = list_first(m, list), next;
    while (nd) {
        next = list_next(m, nd);
        if (qrx_mos_alloc_size(m, nd))
            qrx_mos_dealloc(m, nd);
        nd = next;
    }
    if (list) {                                             /* NewList */
        WR32(list, list + 4);
        WR32(list + 4, 0);
        WR32(list + 8, list);
    }
}

int qrx_os4_reaction_method(qrx_mos_t *m, qrx_os4_t *o, const char *lib, const char *name, uint32_t *r)
{
    size_t nl = strlen(name);
#define IS(x) (name[0] == (x)[0] && name[1] == (x)[1] && !strcmp(name, x))   /* (two characters first: cheap) */
    ro_os4 = o;
    if (!strcmp(lib, "intuition")) {
        if (IS("OpenClass")) {
            /* (name, version, &class): a library base standing for the class, the class itself */
            char nm[128];
            uint32_t cl;
            gstr(m, ARG(1), nm, sizeof(nm));
            cl = class_of_name(m, nm);
            if (!cl)
                return 0;
            if (ARG(3))
                WR32(ARG(3), cl);
            {
                uint32_t base = 0;
                const char *b = strrchr(nm, '/');
                char lname[128];
                snprintf(lname, sizeof(lname), "%s%s", strchr(nm, '/') ? "" : (strstr(nm, ".gadget") ? "gadgets/" :
                         strstr(nm, ".image") ? "images/" : ""), nm);
                (void)b;
                qrx_os4_open(m, o, lname, "main", &base);
                *r = base ? base : cl;
            }
            return 1;
        }
        if (IS("SetWindowAttrsA") || IS("SetWindowAttrs") || IS("SetWindowAttr")) {
            *r = 0;                 /* done (sizes and places stay as the window opened) */
            return 1;
        }
        if (IS("RefreshSetGadgetAttrsA") || IS("RefreshSetGadgetAttrs")) {
            /* (gadget, window, requester, tags): OM_SET, then the picture again */
            robj_t *g = R(ARG(1));
            uint32_t tags = IS("RefreshSetGadgetAttrs") ? qrx_os4_varargs(m) : ARG(4), msg;
            if (!qrx_os4_boopsi_is_obj(ARG(1)))
                return 0;
            msg = qrx_mos_alloc(m, 16, MEMF_CLEAR);
            if (msg) {
                WR32(msg, OM_SET);
                WR32(msg + 4, tags);
                qrx_os4_boopsi_do(m, o, ARG(1), msg);
                qrx_mos_dealloc(m, msg);
            }
            if (g)
                touch(m, g);
            *r = 0;
            return 1;
        }
        if (IS("CloseClass")) {
            *r = 0;
            return 1;
        }
        if (IS("RefreshGList") || IS("RefreshGadgets")) {
            robj_t *g = R(ARG(1));
            if (!g)
                return 0;
            touch(m, g);
            *r = 0;
            return 1;
        }
        return 0;
    }
    if (nl > 9 && !strcmp(name + nl - 9, "_GetClass")) {
        if (!strcmp(name, "PAGE_GetClass"))
            *r = qrx_os4_boopsi_rclass(m, "page.gadget", 1, R_PAGE);
        else
            *r = class_of_lib(m, lib);
        return *r != 0;
    }
    if (!strcmp(lib, "listbrowser")) {
        if (IS("AllocListBrowserNodeA") || IS("AllocListBrowserNode")) {
            uint32_t tags = IS("AllocListBrowserNode") ? qrx_os4_varargs(m) : ARG(2);
            uint32_t n = new_node(m, (int)ARG(1));
            if (n)
                lb_node_attrs(m, n, tags, 0);
            *r = n;
            return 1;
        }
        if (IS("SetListBrowserNodeAttrsA") || IS("SetListBrowserNodeAttrs") ||
            IS("GetListBrowserNodeAttrsA") || IS("GetListBrowserNodeAttrs")) {
            int var = name[nl - 1] != 'A', get = name[0] == 'G';
            if (ARG(1))
                lb_node_attrs(m, ARG(1), var ? qrx_os4_varargs(m) : ARG(2), get);
            *r = 0;
            return 1;
        }
        if (IS("FreeListBrowserNode")) {
            if (ARG(1) && qrx_mos_alloc_size(m, ARG(1)))
                qrx_mos_dealloc(m, ARG(1));
            *r = 0;
            return 1;
        }
        if (IS("FreeListBrowserList")) {
            free_list(m, ARG(1));
            *r = 0;
            return 1;
        }
        if (IS("AllocLBColumnInfoA") || IS("AllocLBColumnInfo") || IS("SetLBColumnInfoAttrsA") ||
            IS("SetLBColumnInfoAttrs") || IS("GetLBColumnInfoAttrsA") || IS("GetLBColumnInfoAttrs")) {
            /* struct ColumnInfo { WORD ci_Width; STRPTR ci_Title; ULONG ci_Flags } (10 bytes, packed) per
             * column, ci_Width -1 ends them; LBCIA_Column picks the one the next tags are for */
            int alloc = name[0] == 'A', get = name[0] == 'G', var = name[nl - 1] != 'A';
            uint32_t ci, tags, n, col = 0, g = 0, k;
            if (alloc) {
                n = ARG(1) ? ARG(1) : 1u;
                ci = qrx_mos_alloc(m, CI_SIZE * (n + 1u), MEMF_CLEAR);
                for (k = 0; ci && k < n; k++)
                    WR16(ci + CI_SIZE * k, 1);
                if (ci)
                    WR16(ci + CI_SIZE * n, 0xFFFF);
                tags = var ? qrx_os4_varargs(m) : ARG(2);
            } else {
                ci = ARG(1);
                tags = var ? qrx_os4_varargs(m) : ARG(2);
            }
            for (n = 0; ci && n < 64 && (int16_t)RD16(ci + CI_SIZE * n) != -1; n++)
                ;
            while (ci && tags && g++ < 512) {
                uint32_t t = RD32(tags), v = RD32(tags + 4);
                if (t == 0)
                    break;
                if (t == 2) { tags = v; continue; }
                if (t == LBNA_Dummy + 51) col = v < n ? v : 0;
                else if (t == LBNA_Dummy + 52 || t == LBNA_Dummy + 65) {
                    if (get) { if (v) WR32(v, RD32(ci + CI_SIZE * col + 2u)); }
                    else if (t == LBNA_Dummy + 52) WR32(ci + CI_SIZE * col + 2u, v);
                    else if (v && RD32(ci + CI_SIZE * col + 2u)) {
                        char tmp[256];
                        uint32_t cp;
                        gstr(m, RD32(ci + CI_SIZE * col + 2u), tmp, sizeof(tmp));
                        if ((cp = qrx_mos_alloc(m, (uint32_t)strlen(tmp) + 1u, 0)) != 0) {
                            qrx_mos_put(m, cp, tmp, (uint32_t)strlen(tmp) + 1u);
                            WR32(ci + CI_SIZE * col + 2u, cp);
                        }
                    }
                } else if ((t == LBNA_Dummy + 53 || t == LBNA_Dummy + 54) && !get && (int32_t)v > 0)
                    WR16(ci + CI_SIZE * col, v > 30000u ? 30000u : v);
                tags += 8;
            }
            *r = alloc ? ci : 0;
            return 1;
        }
        if (IS("FreeLBColumnInfo")) {
            if (ARG(1) && qrx_mos_alloc_size(m, ARG(1)))
                qrx_mos_dealloc(m, ARG(1));
            *r = 0;
            return 1;
        }
        *r = 0;                     /* select all, children, column attributes: nothing to keep */
        return 1;
    }
    if (!strcmp(lib, "chooser") || !strcmp(lib, "clicktab") || !strcmp(lib, "radiobutton") ||
        !strcmp(lib, "speedbar")) {
        if (!strncmp(name, "Alloc", 5)) {
            /* (AllocSpeedButtonNode and AllocRadioButtonNode take a number before the tags) */
            int num = !strcmp(lib, "speedbar") || !strcmp(lib, "radiobutton");
            uint32_t tags = name[nl - 1] == 'A' ? ARG(num ? 2 : 1) : qrx_os4_varargs(m);
            uint32_t n = qrx_mos_alloc(m, 40, MEMF_CLEAR);
            if (n) {
                if (!strcmp(lib, "speedbar"))
                    WR32(n + NODE_NUM, ARG(1) & 0xFFFFu);
                simple_node_attrs(m, n, tags, 0);
            }
            *r = n;
            return 1;
        }
        if (!strncmp(name, "Set", 3) || !strncmp(name, "Get", 3)) {
            uint32_t tags = name[nl - 1] == 'A' ? ARG(2) : qrx_os4_varargs(m);
            if (ARG(1))
                simple_node_attrs(m, ARG(1), tags, name[0] == 'G');
            *r = 0;
            return 1;
        }
        if (!strncmp(name, "Free", 4)) {
            if (strstr(name, "List"))
                free_list(m, ARG(1));
            else if (ARG(1) && qrx_mos_alloc_size(m, ARG(1)))
                qrx_mos_dealloc(m, ARG(1));
            *r = 0;
            return 1;
        }
        return 0;
    }
    if (!strcmp(lib, "layout")) {
        if (IS("RethinkLayout") || IS("RefreshPageGadget")) {
            robj_t *g = R(ARG(1));
            if (g)
                touch(m, g);
            *r = 1;
            return 1;
        }
        if (IS("SetPageGadgetAttrsA")) {
            /* (page gadget, object on one of its pages, window, requester, tags): OM_SET on the
             * object, then the page again (Plumage, AminetUploadForDummy) */
            robj_t *g = R(ARG(2)), *pg = R(ARG(1));
            uint32_t msg;
            *r = 0;
            if (!qrx_os4_boopsi_is_obj(ARG(2)))
                return 1;
            msg = qrx_mos_alloc(m, 16, MEMF_CLEAR);
            if (msg) {
                WR32(msg, OM_SET);
                WR32(msg + 4, ARG(5));
                *r = qrx_os4_boopsi_do(m, o, ARG(2), msg);
                qrx_mos_dealloc(m, msg);
            }
            if (g)
                touch(m, g);
            else if (pg)
                touch(m, pg);
            return 1;
        }
        if (IS("LayoutLimits")) {
            /* (layout, struct LayoutLimits *{ MinWidth, MinHeight, MaxWidth, MaxHeight }, font, screen) */
            robj_t *g = R(ARG(1));
            int mw = 0, mh = 0;
            if (g)
                min_size(m, g, &mw, &mh);
            if (ARG(2)) {
                WR16(ARG(2), mw);
                WR16(ARG(2) + 2, mh);
                WR16(ARG(2) + 4, 0xFFFF);
                WR16(ARG(2) + 6, 0xFFFF);
            }
            *r = 0;
            return 1;
        }
        *r = 0;
        return 1;
    }
    if (!strcmp(lib, "window")) {
        *r = 0;
        return 1;
    }
    return 0;
#undef IS
}
