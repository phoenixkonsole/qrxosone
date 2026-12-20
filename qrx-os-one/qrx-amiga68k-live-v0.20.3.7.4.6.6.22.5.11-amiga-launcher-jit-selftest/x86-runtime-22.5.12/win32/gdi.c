#include <strings.h>
/* QRX OS One 22.5.12 - qrx-win32: GDI on 32-bit software surfaces. */
#include <stdlib.h>
#include <string.h>
#include "qrxwin.h"
#include "qrxwin_fontdata.h"
#include "../qmath/qmath.h"

#define FN(name) static uint32_t name(qwin *w, uint32_t *a)
#define C (&w->cpu)
#define RD32(x) x86_rd32(C, (x))
#define WR32(x, v) x86_wr32(C, (x), (v))
#define UNUSED (void)w; (void)a
#define OBJ_BASE 0x00400000u
#define H2I(h) (((h) - OBJ_BASE) >> 2)
#define I2H(i) (OBJ_BASE + ((uint32_t)(i) << 2))

enum { F_UI13 = 0, F_UI11, F_UI16, F_UI20, F_UI25, F_FIXED13 };

/* COLORREF 0x00BBGGRR <-> surface 0x00RRGGBB */
uint32_t rgb_of(uint32_t cr) { return ((cr & 0xFF) << 16) | (cr & 0xFF00) | ((cr >> 16) & 0xFF); }
static uint32_t cr_of(uint32_t rgb) { return ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF); }

uint32_t sys_color(int idx)
{
    switch (idx) {
    case 0: return 0xC0C0C0;           /* COLOR_SCROLLBAR */
    case 1: return 0x3A6EA5;           /* COLOR_BACKGROUND */
    case 2: return 0x0A246A;           /* COLOR_ACTIVECAPTION */
    case 3: return 0x808080;
    case 4: return 0xD4D0C8;           /* COLOR_MENU */
    case 5: return 0xFFFFFF;           /* COLOR_WINDOW */
    case 6: return 0x000000;           /* COLOR_WINDOWFRAME */
    case 7: return 0x000000;           /* COLOR_MENUTEXT */
    case 8: return 0x000000;           /* COLOR_WINDOWTEXT */
    case 9: return 0xFFFFFF;           /* COLOR_CAPTIONTEXT */
    case 12: return 0x808080;          /* COLOR_APPWORKSPACE */
    case 13: return 0x0A246A;          /* COLOR_HIGHLIGHT */
    case 14: return 0xFFFFFF;          /* COLOR_HIGHLIGHTTEXT */
    case 15: return 0xD4D0C8;          /* COLOR_BTNFACE */
    case 16: return 0x808080;          /* COLOR_BTNSHADOW */
    case 17: return 0x808080;          /* COLOR_GRAYTEXT */
    case 18: return 0x000000;          /* COLOR_BTNTEXT */
    case 20: return 0xFFFFFF;          /* COLOR_BTNHIGHLIGHT */
    case 21: return 0x404040;          /* COLOR_3DDKSHADOW */
    case 22: return 0xD4D0C8;          /* COLOR_3DLIGHT */
    case 23: return 0x000000;
    case 24: return 0xFFFFE1;          /* COLOR_INFOBK */
    default: return 0xD4D0C8;
    }
}

void surf_resize(qsurf *s, int w, int h)
{
    uint32_t *n;
    int y;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (s->pix && s->w == w && s->h == h) return;
    n = (uint32_t *)calloc((size_t)w * (size_t)h, 4);
    if (!n) return;
    if (s->pix) {
        for (y = 0; y < h && y < s->h; y++) memcpy(n + (size_t)y * (size_t)w, s->pix + (size_t)y * (size_t)s->w, (size_t)(w < s->w ? w : s->w) * 4);
        free(s->pix);
    }
    s->pix = n; s->w = w; s->h = h;
}

/* ---------------------------------------------------------------- objects */
qobj *O(qwin *w, uint32_t h, int type)
{
    uint32_t i = H2I(h);
    if (h < OBJ_BASE || i >= QW_MAXOBJ || ((h - OBJ_BASE) & 3)) return NULL;
    if (!w->obj[i].type || (type && w->obj[i].type != type)) return NULL;
    return &w->obj[i];
}

uint32_t gdi_new(qwin *w, int type)
{
    int i;
    for (i = 32; i < QW_MAXOBJ; i++)
        if (!w->obj[i].type) { memset(&w->obj[i], 0, sizeof(qobj)); w->obj[i].type = type; return I2H(i); }
    qw_log(w, "GDI object table full");
    return 0;
}

static void stock(qwin *w, int idx, int type, uint32_t rgb, int style)
{
    qobj *o = &w->obj[idx + 1];
    memset(o, 0, sizeof(*o));
    o->type = type; o->stock = 1; o->color = rgb; o->style = style; o->width = 1;
}
#define STOCK(i) I2H((i) + 1)

void gdi_init(qwin *w)
{
    stock(w, 0, GO_BRUSH, 0xFFFFFF, 0); stock(w, 1, GO_BRUSH, 0xC0C0C0, 0); stock(w, 2, GO_BRUSH, 0x808080, 0);
    stock(w, 3, GO_BRUSH, 0x404040, 0); stock(w, 4, GO_BRUSH, 0x000000, 0); stock(w, 5, GO_BRUSH, 0, 1);
    stock(w, 6, GO_PEN, 0xFFFFFF, 0); stock(w, 7, GO_PEN, 0x000000, 0); stock(w, 8, GO_PEN, 0, 5);
    stock(w, 10, GO_FONT, 0, 0); w->obj[11].font = F_FIXED13;
    stock(w, 11, GO_FONT, 0, 0); w->obj[12].font = F_FIXED13;
    stock(w, 12, GO_FONT, 0, 0); stock(w, 13, GO_FONT, 0, 0); stock(w, 14, GO_FONT, 0, 0); stock(w, 16, GO_FONT, 0, 0);
    stock(w, 17, GO_FONT, 0, 0); stock(w, 18, GO_BRUSH, 0xFFFFFF, 0); stock(w, 19, GO_PEN, 0, 0);
    stock(w, 15, GO_PEN, 0, 0);
    /* system colour brushes at 20..50 */
    {
        int i;
        for (i = 0; i < 31; i++) stock(w, 20 + i - 1 + 1, GO_BRUSH, sys_color(i), 0);
    }
}
static uint32_t syscolor_brush(int i) { return I2H(20 + 1 + i); }

/* ---------------------------------------------------------------- DCs */
static void dib_sync(qwin *w, uint32_t hbm);
qdc *DCP(qwin *w, uint32_t hdc)
{
    qobj *o = O(w, hdc, GO_DC);
    qdc *d = o ? (qdc *)o->dc : NULL;
    if (d && d->bitmap) dib_sync(w, d->bitmap);   /* a DIB section in it: the program's pixels first */
    return d;
}

static qdc *dc_new(qwin *w, uint32_t *h)
{
    qdc *d;
    qobj *o;
    *h = gdi_new(w, GO_DC);
    o = O(w, *h, GO_DC);
    if (!o) return NULL;
    d = (qdc *)calloc(1, sizeof(qdc));
    o->dc = d;
    d->w = w;
    d->pen = STOCK(7); d->brush = STOCK(0); d->font = STOCK(13);
    d->textcol = 0x000000; d->bkcol = 0xFFFFFF; d->bkmode = 2; d->rop2 = 13;
    return d;
}

static void clip_to(qdc *d, int x0, int y0, int x1, int y1)
{
    if (x0 > d->cx0) d->cx0 = x0;
    if (y0 > d->cy0) d->cy0 = y0;
    if (x1 < d->cx1) d->cx1 = x1;
    if (y1 < d->cy1) d->cy1 = y1;
}

uint32_t dc_for_window(qwin *w, qwnd *x, int client)
{
    uint32_t h;
    qdc *d = dc_new(w, &h);
    qwnd *t = win_top(w, x), *p;
    int ax, ay;
    (void)client;
    if (!d || !t) return h;
    surf_resize(&t->surf, t->cw, t->ch);
    d->win = x->h;
    d->s = &t->surf;
    win_abs_origin(w, x, &ax, &ay);
    d->ox = ax; d->oy = ay;
    d->cx0 = ax; d->cy0 = ay; d->cx1 = ax + x->cw; d->cy1 = ay + x->ch;
    clip_to(d, 0, 0, t->surf.w, t->surf.h);
    for (p = W(w, x->parent); p && (p->style & WS_CHILD); p = W(w, p->parent)) {
        int px, py;
        win_abs_origin(w, p, &px, &py);
        clip_to(d, px, py, px + p->cw, py + p->ch);
    }
    if (x->font) d->font = x->font;
    d->bx0 = d->cx0; d->by0 = d->cy0; d->bx1 = d->cx1; d->by1 = d->cy1;
    /* remember which part of the top-level surface may change (partial presentation) */
    if (!t->present) { t->px0 = d->cx0; t->py0 = d->cy0; t->px1 = d->cx1; t->py1 = d->cy1; }
    else {
        if (d->cx0 < t->px0) t->px0 = d->cx0;
        if (d->cy0 < t->py0) t->py0 = d->cy0;
        if (d->cx1 > t->px1) t->px1 = d->cx1;
        if (d->cy1 > t->py1) t->py1 = d->cy1;
    }
    t->present = 1;
    return h;
}

void dc_release(qwin *w, uint32_t hdc)
{
    qobj *o = O(w, hdc, GO_DC);
    qdc *d;
    if (!o) return;
    d = (qdc *)o->dc;
    if (d) { while (d->nsaved) free(d->saved[--d->nsaved]); free(d->membmp.pix); free(d); }
    o->type = GO_FREE;
    o->dc = NULL;
}

/* ---------------------------------------------------------------- primitives (logical coordinates) */
#define TX(d, x) ((x) + (d)->ox + (d)->vox - (d)->wox)
#define TY(d, y) ((y) + (d)->oy + (d)->voy - (d)->woy)

static int excluded(const qdc *d, int x, int y)
{
    int i;
    for (i = 0; i < d->nex; i++) if (x >= d->ex[i][0] && x < d->ex[i][2] && y >= d->ex[i][1] && y < d->ex[i][3]) return 1;
    return 0;
}
static void px(qdc *d, int x, int y, uint32_t rgb)
{
    if (x < d->cx0 || y < d->cy0 || x >= d->cx1 || y >= d->cy1) return;
    if (d->nex && excluded(d, x, y)) return;
    if (d->rop2 == 7) d->s->pix[(size_t)y * (size_t)d->s->w + (size_t)x] ^= rgb;               /* R2_XORPEN */
    else if (d->rop2 == 6) d->s->pix[(size_t)y * (size_t)d->s->w + (size_t)x] ^= 0xFFFFFF;      /* R2_NOT */
    else d->s->pix[(size_t)y * (size_t)d->s->w + (size_t)x] = rgb;
}

/* fill minus the excluded rectangles k..: split around the first one that overlaps */
static void fill_excl(qdc *d, int x0, int y0, int x1, int y1, uint32_t rgb, int k)
{
    int x, y;
    if (x0 >= x1 || y0 >= y1) return;
    for (; k < d->nex; k++) {
        const int *e = d->ex[k];
        if (e[0] < x1 && e[2] > x0 && e[1] < y1 && e[3] > y0) {
            int iy0 = e[1] > y0 ? e[1] : y0, iy1 = e[3] < y1 ? e[3] : y1;
            fill_excl(d, x0, y0, x1, iy0, rgb, k + 1);                         /* above */
            fill_excl(d, x0, iy1, x1, y1, rgb, k + 1);                         /* below */
            fill_excl(d, x0, iy0, e[0] > x0 ? e[0] : x0, iy1, rgb, k + 1);     /* left */
            fill_excl(d, e[2] < x1 ? e[2] : x1, iy0, x1, iy1, rgb, k + 1);     /* right */
            return;
        }
    }
    for (y = y0; y < y1; y++) {
        uint32_t *r = d->s->pix + (size_t)y * (size_t)d->s->w;
        for (x = x0; x < x1; x++) r[x] = rgb;
    }
}
static void fill_abs(qdc *d, int x0, int y0, int x1, int y1, uint32_t rgb)
{
    int x, y;
    if (x0 < d->cx0) x0 = d->cx0;
    if (y0 < d->cy0) y0 = d->cy0;
    if (x1 > d->cx1) x1 = d->cx1;
    if (y1 > d->cy1) y1 = d->cy1;
    if (d->nex) { fill_excl(d, x0, y0, x1, y1, rgb, 0); return; }
    for (y = y0; y < y1; y++) {
        uint32_t *r = d->s->pix + (size_t)y * (size_t)d->s->w;
        for (x = x0; x < x1; x++) r[x] = rgb;
    }
}

/* brush fill in surface coordinates: solid colour or 8x8.. pattern bitmap (CreatePatternBrush) */
static uint32_t pat_pix(const qdc *d, const qobj *b, int x, int y)
{
    int px_ = (x - d->ox - d->brx) % b->bmp.w, py_ = (y - d->oy - d->bry) % b->bmp.h;
    if (px_ < 0) px_ += b->bmp.w;
    if (py_ < 0) py_ += b->bmp.h;
    {
        uint32_t v = b->bmp.pix[(size_t)py_ * (size_t)b->bmp.w + (size_t)px_];
        if (b->mono) return v ? rgb_of(d->bkcol) : rgb_of(d->textcol);
        return v;
    }
}
static int is_pattern(const qobj *b) { return b && b->style == 3 && b->bmp.pix && b->bmp.w > 0 && b->bmp.h > 0; }
static void fill_brush_abs(qdc *d, int x0, int y0, int x1, int y1, const qobj *b)
{
    int x, y;
    if (!is_pattern(b)) { fill_abs(d, x0, y0, x1, y1, b ? b->color : 0); return; }
    if (x0 < d->cx0) x0 = d->cx0;
    if (y0 < d->cy0) y0 = d->cy0;
    if (x1 > d->cx1) x1 = d->cx1;
    if (y1 > d->cy1) y1 = d->cy1;
    for (y = y0; y < y1; y++) {
        uint32_t *r = d->s->pix + (size_t)y * (size_t)d->s->w;
        for (x = x0; x < x1; x++) if (!d->nex || !excluded(d, x, y)) r[x] = pat_pix(d, b, x, y);
    }
}

void gdi_fill(qdc *d, int x0, int y0, int x1, int y1, uint32_t rgb)
{
    fill_abs(d, TX(d, x0), TY(d, y0), TX(d, x1), TY(d, y1), rgb);
}

static void hline(qdc *d, int x0, int x1, int y, uint32_t rgb) { fill_abs(d, TX(d, x0), TY(d, y), TX(d, x1), TY(d, y) + 1, rgb); }
static void vline(qdc *d, int x, int y0, int y1, uint32_t rgb) { fill_abs(d, TX(d, x), TY(d, y0), TX(d, x) + 1, TY(d, y1), rgb); }

void gdi_frame3d(qdc *d, int x0, int y0, int x1, int y1, int sunken, int thick)
{
    uint32_t hi = sunken ? 0x808080 : 0xFFFFFF, lo = sunken ? 0xFFFFFF : 0x404040;
    uint32_t hi2 = sunken ? 0x404040 : 0xD4D0C8, lo2 = sunken ? 0xD4D0C8 : 0x808080;
    hline(d, x0, x1 - 1, y0, hi); vline(d, x0, y0, y1 - 1, hi);
    hline(d, x0, x1, y1 - 1, lo); vline(d, x1 - 1, y0, y1, lo);
    if (thick) {
        hline(d, x0 + 1, x1 - 2, y0 + 1, hi2); vline(d, x0 + 1, y0 + 1, y1 - 2, hi2);
        hline(d, x0 + 1, x1 - 1, y1 - 2, lo2); vline(d, x1 - 2, y0 + 1, y1 - 1, lo2);
    }
}

/* Liang-Barsky: clip the segment to the (widened) clip rectangle so that
 * absurd coordinates never turn into billions of plotted points */
static int clip_line(qdc *d, int *x0, int *y0, int *x1, int *y1, int m)
{
    double t0 = 0.0, t1 = 1.0, dx = (double)*x1 - *x0, dy = (double)*y1 - *y0;
    double p[4], q[4];
    int i;
    p[0] = -dx; q[0] = (double)*x0 - (d->cx0 - m);
    p[1] = dx;  q[1] = (double)(d->cx1 + m) - *x0;
    p[2] = -dy; q[2] = (double)*y0 - (d->cy0 - m);
    p[3] = dy;  q[3] = (double)(d->cy1 + m) - *y0;
    for (i = 0; i < 4; i++) {
        if (p[i] == 0) { if (q[i] < 0) return 0; continue; }
        {
            double r = q[i] / p[i];
            if (p[i] < 0) { if (r > t1) return 0; if (r > t0) t0 = r; }
            else { if (r < t0) return 0; if (r < t1) t1 = r; }
        }
    }
    {
        double ax = *x0, ay = *y0;
        *x0 = (int)(ax + t0 * dx + (ax + t0 * dx < 0 ? -0.5 : 0.5));
        *y0 = (int)(ay + t0 * dy + (ay + t0 * dy < 0 ? -0.5 : 0.5));
        *x1 = (int)(ax + t1 * dx + (ax + t1 * dx < 0 ? -0.5 : 0.5));
        *y1 = (int)(ay + t1 * dy + (ay + t1 * dy < 0 ? -0.5 : 0.5));
    }
    return 1;
}

static void line_abs(qdc *d, int x0, int y0, int x1, int y1, uint32_t rgb, int width)
{
    int dx, sx, dy, sy, err, e2;
    if ((x0 < d->cx0 - 64 || x0 > d->cx1 + 64 || y0 < d->cy0 - 64 || y0 > d->cy1 + 64 ||
         x1 < d->cx0 - 64 || x1 > d->cx1 + 64 || y1 < d->cy0 - 64 || y1 > d->cy1 + 64) &&
        !clip_line(d, &x0, &y0, &x1, &y1, width + 2)) return;
    dx = abs(x1 - x0); sx = x0 < x1 ? 1 : -1; dy = -abs(y1 - y0); sy = y0 < y1 ? 1 : -1; err = dx + dy;
    for (;;) {
        if (width <= 1) px(d, x0, y0, rgb);
        else { int r = width / 2, i, j; for (i = -r; i < width - r; i++) for (j = -r; j < width - r; j++) px(d, x0 + i, y0 + j, rgb); }
        if (x0 == x1 && y0 == y1) break;
        e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static qobj *cur_pen(qwin *w, qdc *d) { qobj *o = O(w, d->pen, GO_PEN); return o; }
static qobj *cur_brush(qwin *w, qdc *d) { qobj *o = O(w, d->brush, GO_BRUSH); return o; }
static int pen_visible(qobj *p) { return p && p->style != 5; }
static int brush_visible(qobj *b) { return b && b->style != 1; }

/* ---------------------------------------------------------------- text */
static const qfont_data *FD(int f) { return &qfont_table[f >= 0 && f < QFONT_COUNT ? f : 0]; }
int gdi_font_height(int font) { return FD(font)->height; }

/* The bitmap fonts hold Latin-1: typographic punctuation folds to its ASCII look, a tab
 * outside DrawText's DT_EXPANDTABS is a space. */
static unsigned gch(unsigned c)
{
    if (c < 256) return c == '\t' ? ' ' : c;
    switch (c) {
    case 0x2018: case 0x2019: case 0x201A: case 0x2032: return '\'';
    case 0x201C: case 0x201D: case 0x201E: case 0x2033: return '"';
    case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2212: return '-';
    case 0x2022: return 0xB7;
    case 0x2026: return '.';
    case 0x2122: return 'T';
    default: return '?';
    }
}
static const qfont_glyph *glyph(const qfont_data *f, unsigned ch)
{
    if (ch < (unsigned)f->lo || ch > (unsigned)f->hi) ch = (unsigned)f->hi + 1;
    return &f->g[ch - (unsigned)f->lo];
}

int gdi_text_width(int font, const wchar16 *s, int n)
{
    const qfont_data *f = FD(font);
    int i, wdt = 0;
    for (i = 0; i < n; i++) { const qfont_glyph *g = glyph(f, gch(s[i])); wdt += g->kern + g->space; }
    return wdt;
}

static int font_of(qwin *w, qdc *d, int *bold)
{
    qobj *o = O(w, d->font, GO_FONT);
    *bold = o ? (o->width >= 700) : 0;
    return o ? o->font : 0;
}

/* draw at logical x,y (top of cell), taking `squeeze` pixels out of the gaps between the
 * letters, spread evenly; returns advance */
static int text_squeezed(qdc *d, int x, int y, const wchar16 *s, int n, uint32_t col, int squeeze)
{
    int bold = 0, fi = font_of(d->w, d, &bold), i, gx, gy, taken = 0;
    const qfont_data *f = FD(fi);
    int ax = TX(d, x), ay = TY(d, y), start = ax;
    for (i = 0; i < n; i++) {
        const qfont_glyph *g = glyph(f, gch(s[i]));
        ax += g->kern;
        for (gy = 0; gy < f->height; gy++) {
            uint32_t r = f->rows[g->off + (uint32_t)gy];
            for (gx = 0; r && gx < g->width; gx++) if (r & (1u << gx)) { px(d, ax + gx, ay + gy, col); if (bold) px(d, ax + gx + 1, ay + gy, col); }
        }
        ax += g->space + (bold ? 1 : 0);
        if (squeeze > 0 && n > 1) { int due = squeeze * (i + 1) / (n - 1 > 0 ? n - 1 : 1); if (due > squeeze) due = squeeze; ax -= due - taken; taken = due; }
    }
    return ax - start;
}
int gdi_text(qdc *d, int x, int y, const wchar16 *s, int n, uint32_t col) { return text_squeezed(d, x, y, s, n, col, 0); }

static int text_out(qwin *w, qdc *d, int x, int y, const wchar16 *s, int n)
{
    int bold, fi = font_of(w, d, &bold);
    int wd = gdi_text_width(fi, s, n) + (bold ? n : 0), ht = FD(fi)->height;
    if ((d->ta & 6) == 6) x -= wd / 2;                 /* TA_CENTER */
    else if (d->ta & 2) x -= wd;                       /* TA_RIGHT */
    if ((d->ta & 0x18) == 0x18) y -= FD(fi)->baseline; /* TA_BASELINE */
    else if (d->ta & 8) y -= ht;                       /* TA_BOTTOM */
    if (d->bkmode == 2) gdi_fill(d, x, y, x + wd, y + ht, rgb_of(d->bkcol));
    gdi_text(d, x, y, s, n, rgb_of(d->textcol));
    return wd;
}

/* DrawText subset: DT_CENTER 1, DT_RIGHT 2, DT_VCENTER 4, DT_BOTTOM 8, DT_WORDBREAK 0x10,
 * DT_SINGLELINE 0x20, DT_CALCRECT 0x400, DT_NOPREFIX 0x800; '&' prefixes are underlined */
int gdi_drawtext(qdc *d, const wchar16 *s, int n, int *rc, uint32_t fmt)
{
    qwin *w = d->w;
    int bold, fi = font_of(w, d, &bold), lh = FD(fi)->height, i, y, lines = 0, maxw = 0;
    int rw = rc[2] - rc[0], squeeze = 0;
    wchar16 line[512];
    int starts[64], lens[64];
    /* One line of room and a text a little too wide for it: the template was fitted to MS Sans
       Serif, which is narrower than this font for some words. Windows would fit it on one line;
       here it would break and lose the rest below the box ("Processor" of "Processor Speed:").
       It stays on one line, with the gaps between the letters a little narrower. */
    if ((fmt & 0x10) && !(fmt & 0x20) && rc[3] - rc[1] < 2 * lh && rw > 0) {
        int k, nl = 0, tw;
        for (k = 0; k < n; k++) if (s[k] == '\n') nl = 1;
        tw = gdi_text_width(fi, s, n);
        for (k = 0; k < n; k++) if (s[k] == '&' && !(fmt & 0x800)) tw -= gdi_text_width(fi, s + k, 1);
        if (!nl && tw > rw && tw * 4 <= rw * 5) { fmt |= 0x20; fmt &= ~0x10u; squeeze = tw - rw + 1; }
    }
    /* split into lines */
    {
        int pos = 0;
        while (pos < n && lines < 64) {
            int st = pos, L = 0, lastsp = -1;
            while (pos < n && s[pos] != '\n') {
                if (s[pos] == '\r') { pos++; continue; }
                if ((fmt & 0x10) && !(fmt & 0x20)) {
                    if (s[pos] == ' ') lastsp = pos;
                    if (gdi_text_width(fi, s + st, pos - st + 1) > rw && lastsp > st) { pos = lastsp; break; }
                }
                pos++; L++;
            }
            starts[lines] = st; lens[lines] = pos - st; lines++;
            if (pos < n && (s[pos] == '\n' || s[pos] == ' ')) pos++;
            if (fmt & 0x20) break;
        }
        if (!lines) { starts[0] = 0; lens[0] = 0; lines = 1; }
    }
    for (i = 0; i < lines; i++) {
        int k, m = 0, wd;
        for (k = 0; k < lens[i] && m < 511; k++) { wchar16 ch = s[starts[i] + k]; if (ch == '&' && !(fmt & 0x800)) { if (k + 1 < lens[i] && s[starts[i] + k + 1] == '&') { line[m++] = '&'; k++; } continue; } if (ch != '\r') line[m++] = ch; }
        wd = gdi_text_width(fi, line, m);
        if (wd > maxw) maxw = wd;
    }
    if (fmt & 0x400) { rc[2] = rc[0] + maxw; rc[3] = rc[1] + lh * lines; return lh * lines; }
    y = rc[1];
    if ((fmt & 0x20) && (fmt & 4)) y = rc[1] + ((rc[3] - rc[1]) - lh) / 2;
    else if ((fmt & 0x20) && (fmt & 8)) y = rc[3] - lh;
    for (i = 0; i < lines; i++) {
        int k, m = 0, wd, x, ul = -1, ulx = 0;
        for (k = 0; k < lens[i] && m < 511; k++) {
            wchar16 ch = s[starts[i] + k];
            if (ch == '&' && !(fmt & 0x800)) { if (k + 1 < lens[i] && s[starts[i] + k + 1] == '&') { line[m++] = '&'; k++; } else ul = m; continue; }
            if (ch != '\r') line[m++] = ch;
        }
        wd = gdi_text_width(fi, line, m) - squeeze;
        x = (fmt & 1) ? rc[0] + (rw - wd) / 2 : (fmt & 2) ? rc[2] - wd : rc[0];
        if (d->bkmode == 2) gdi_fill(d, x, y, x + wd, y + lh, rgb_of(d->bkcol));
        text_squeezed(d, x, y, line, m, rgb_of(d->textcol), squeeze);
        if (ul >= 0 && ul < m) { ulx = x + gdi_text_width(fi, line, ul) - (m > 1 ? squeeze * ul / (m - 1) : 0); hline(d, ulx, ulx + gdi_text_width(fi, line + ul, 1) - 1, y + FD(fi)->baseline + 1, rgb_of(d->textcol)); }
        y += lh;
    }
    return lh * lines;
}

/* ---------------------------------------------------------------- bitmaps */
uint32_t qw_bitmap_from_dib(qwin *w, uint32_t dib, uint32_t size)
{
    uint32_t hs = RD32(dib), bits, pal, ncol, stride, h;
    int32_t bw = (int32_t)RD32(dib + 4), bh = (int32_t)RD32(dib + 8);
    int bpp = x86_rd16(C, dib + 14), x, y, flip = 1;
    uint32_t comp = RD32(dib + 16);
    qobj *o;
    (void)size;
    if (hs == 12) { bw = x86_rd16(C, dib + 4); bh = x86_rd16(C, dib + 6); bpp = x86_rd16(C, dib + 10); comp = 0; }
    if (bh < 0) { bh = -bh; flip = 0; }
    if (bw <= 0 || bh <= 0 || bw > 4096 || bh > 4096 || comp > 0 && comp != 3) { qw_log(w, "unsupported DIB (%dx%d %dbpp comp %u)", bw, bh, bpp, comp); return 0; }
    ncol = hs >= 40 ? RD32(dib + 32) : 0;
    if (!ncol && bpp <= 8) ncol = 1u << bpp;
    pal = dib + hs;
    bits = pal + ncol * (hs == 12 ? 3 : 4) + (comp == 3 ? 12 : 0);
    stride = (((uint32_t)bw * (uint32_t)bpp + 31) / 32) * 4;
    h = gdi_new(w, GO_BITMAP);
    o = O(w, h, GO_BITMAP);
    if (!o) return 0;
    surf_resize(&o->bmp, bw, bh);
    for (y = 0; y < bh; y++) {
        uint32_t row = bits + (uint32_t)(flip ? bh - 1 - y : y) * stride;
        for (x = 0; x < bw; x++) {
            uint32_t v, rgb;
            if (bpp == 1) v = (x86_rd8(C, row + (uint32_t)x / 8) >> (7 - x % 8)) & 1;
            else if (bpp == 4) v = (x86_rd8(C, row + (uint32_t)x / 2) >> (x % 2 ? 0 : 4)) & 15;
            else if (bpp == 8) v = x86_rd8(C, row + (uint32_t)x);
            else if (bpp == 16) { uint32_t p = x86_rd16(C, row + (uint32_t)x * 2); rgb = ((p >> 10 & 31) << 19) | ((p >> 5 & 31) << 11) | ((p & 31) << 3); o->bmp.pix[(size_t)y * (size_t)bw + (size_t)x] = rgb; continue; }
            else if (bpp == 24) { uint32_t p = row + (uint32_t)x * 3; rgb = ((uint32_t)x86_rd8(C, p + 2) << 16) | ((uint32_t)x86_rd8(C, p + 1) << 8) | x86_rd8(C, p); o->bmp.pix[(size_t)y * (size_t)bw + (size_t)x] = rgb; continue; }
            else { uint32_t p = row + (uint32_t)x * 4; rgb = ((uint32_t)x86_rd8(C, p + 2) << 16) | ((uint32_t)x86_rd8(C, p + 1) << 8) | x86_rd8(C, p); o->bmp.pix[(size_t)y * (size_t)bw + (size_t)x] = rgb; continue; }
            if (hs == 12) { uint32_t p = pal + v * 3; rgb = ((uint32_t)x86_rd8(C, p + 2) << 16) | ((uint32_t)x86_rd8(C, p + 1) << 8) | x86_rd8(C, p); }
            else { uint32_t p = pal + v * 4; rgb = ((uint32_t)x86_rd8(C, p + 2) << 16) | ((uint32_t)x86_rd8(C, p + 1) << 8) | x86_rd8(C, p); }
            o->bmp.pix[(size_t)y * (size_t)bw + (size_t)x] = rgb;
        }
    }
    return h;
}

/* ---------------------------------------------------------------- gdi32 API */
FN(g_GetStockObject) { UNUSED; return a[0] <= 19 ? STOCK(a[0]) : 0; }
FN(g_SetBkMode) { qdc *d = DCP(w, a[0]); int o; if (!d) return 0; o = d->bkmode; d->bkmode = (int)a[1]; return (uint32_t)o; }
FN(g_SetTextColor) { qdc *d = DCP(w, a[0]); uint32_t o; if (!d) return 0xFFFFFFFFu; o = d->textcol; d->textcol = a[1]; return o; }
FN(g_SetBkColor) { qdc *d = DCP(w, a[0]); uint32_t o; if (!d) return 0xFFFFFFFFu; o = d->bkcol; d->bkcol = a[1]; return o; }
FN(g_GetTextColor) { qdc *d = DCP(w, a[0]); return d ? d->textcol : 0; }
FN(g_GetBkColor) { qdc *d = DCP(w, a[0]); return d ? d->bkcol : 0; }
FN(g_SetTextAlign) { qdc *d = DCP(w, a[0]); int o; if (!d) return 0; o = d->ta; d->ta = (int)a[1]; return (uint32_t)o; }
FN(g_GetROP2) { qdc *d = DCP(w, a[0]); return d ? (uint32_t)d->rop2 : 0; }
FN(g_SetROP2) { qdc *d = DCP(w, a[0]); int o; if (!d) return 0; o = d->rop2; d->rop2 = (int)a[1]; return (uint32_t)o; }
FN(g_GetTextExtentPoint32W) {
    qdc *d = DCP(w, a[0]);
    wchar16 t[512];
    int n = (int)a[2], bold = 0, fi;
    if (n > 511) n = 511;
    { int i; for (i = 0; i < n; i++) t[i] = x86_rd16(C, a[1] + (uint32_t)i * 2); }
    fi = d ? font_of(w, d, &bold) : 0;
    WR32(a[3], (uint32_t)(gdi_text_width(fi, t, n) + (bold ? n : 0)));
    WR32(a[3] + 4, (uint32_t)FD(fi)->height);
    return 1;
}
/* Character widths from the selected font. QRX's fonts index their glyphs by character code, so a
   glyph index is the character (GetGlyphIndices answers so). ABC: a 0, b the advance, c 0. */
static int char_w(qwin *w, uint32_t hdc, uint32_t ch)
{
    qdc *d = DCP(w, hdc);
    wchar16 t[1];
    int bold = 0, fi = d ? font_of(w, d, &bold) : 0;
    t[0] = (wchar16)ch;
    return gdi_text_width(fi, t, 1) + (bold ? 1 : 0);
}
/* GetGlyphOutline (hdc, char, format, GLYPHMETRICS*, size, buffer, MAT2*) from the bitmap fonts:
   GGO_METRICS 0, GGO_BITMAP 1 (1 bit, rows padded to 4 bytes), GGO_GRAY2/4/8 4-6 (a byte a pixel,
   0..4/16/64, rows padded to 4 bytes); GGO_GLYPH_INDEX 0x80 is the character here. The matrix is
   ignored. Without a buffer it answers the size the bitmap needs. */
static uint32_t glyph_outline(qwin *w, uint32_t *a, unsigned ch)
{
    qdc *d = DCP(w, a[0]);
    int bold = 0, fi = d ? font_of(w, d, &bold) : 0;
    const qfont_data *f = FD(fi);
    const qfont_glyph *g = glyph(f, gch(ch));
    uint32_t fmt = a[2] & 0x7Fu, bw = (uint32_t)g->width + (bold ? 1u : 0u), bh = (uint32_t)f->height, pitch, need, x, y;
    int levels = fmt == 4 ? 4 : fmt == 5 ? 16 : 64;
    if (!bw) bw = 1;
    if (a[3]) {
        WR32(a[3], bw); WR32(a[3] + 4, bh);
        WR32(a[3] + 8, (uint32_t)(int32_t)g->kern); WR32(a[3] + 12, (uint32_t)(int32_t)f->baseline);
        x86_wr16(C, a[3] + 16, (uint16_t)(g->kern + g->space + (bold ? 1 : 0))); x86_wr16(C, a[3] + 18, 0);
    }
    if (fmt == 0) return 1;
    if (fmt != 1 && (fmt < 4 || fmt > 6)) return 0xFFFFFFFFu;     /* GDI_ERROR: no outlines */
    pitch = fmt == 1 ? ((bw + 31u) / 32u) * 4u : (bw + 3u) & ~3u;
    need = pitch * bh;
    if (!a[4] || !a[5]) return need;
    if (a[4] < need) return 0xFFFFFFFFu;
    for (y = 0; y < bh; y++) {
        uint32_t r = f->rows[g->off + y], row = a[5] + y * pitch;
        if (bold) r |= r << 1;
        for (x = 0; x < pitch; x++) x86_wr8(C, row + x, 0);
        for (x = 0; x < bw; x++) {
            if (!(r & (1u << x))) continue;
            if (fmt == 1) x86_wr8(C, row + x / 8u, (uint8_t)(x86_rd8(C, row + x / 8u) | (0x80u >> (x & 7u))));
            else x86_wr8(C, row + x, (uint8_t)levels);
        }
    }
    return need;
}
FN(g_GetGlyphOutlineW) { return glyph_outline(w, a, a[1] & 0xFFFFu); }
FN(g_GetGlyphOutlineA) {                 /* a double-byte character has no glyph here: '?' */
    return glyph_outline(w, a, a[1] > 0xFFu ? '?' : a[1]);
}
FN(g_GetCharABCWidthsW) {                /* (hdc, first, last, ABC*) */
    uint32_t i, n;
    if (a[2] < a[1]) return 0;
    n = a[2] - a[1] + 1u;                     /* first = last = 0xFFFFFFFF is one entry, not a wrap */
    for (i = 0; i < n && i < 0x10000u; i++) {
        uint32_t o = a[3] + i * 12u;
        WR32(o, 0); WR32(o + 4, (uint32_t)char_w(w, a[0], a[1] + i)); WR32(o + 8, 0);
    }
    return 1;
}
FN(g_GetCharABCWidthsI) {                /* (hdc, first index, count, indices or NULL, ABC*) */
    uint32_t i;
    for (i = 0; i < a[2] && i < 0x10000u; i++) {
        uint32_t g = a[3] ? x86_rd16(C, a[3] + i * 2) : a[1] + i, o = a[4] + i * 12u;
        WR32(o, 0); WR32(o + 4, (uint32_t)char_w(w, a[0], g)); WR32(o + 8, 0);
    }
    return 1;
}
FN(g_GetCharWidthI) {                   /* (hdc, first index, count, indices or NULL, INT*) */
    uint32_t i;
    for (i = 0; i < a[2] && i < 0x10000u; i++)
        WR32(a[4] + i * 4u, (uint32_t)char_w(w, a[0], a[3] ? x86_rd16(C, a[3] + i * 2) : a[1] + i));
    return 1;
}
FN(g_GetCharWidth32W) {                  /* (hdc, first, last, INT*) */
    uint32_t i;
    if (a[2] < a[1]) return 0;
    { uint32_t n = a[2] - a[1] + 1u; for (i = 0; i < n && i < 0x10000u; i++) WR32(a[3] + i * 4u, (uint32_t)char_w(w, a[0], a[1] + i)); }
    return 1;
}
FN(g_GetGlyphIndicesW) {                 /* (hdc, str, count, WORD* out, flags) */
    uint32_t i;
    for (i = 0; i < a[2] && i < 0x10000u; i++) x86_wr16(C, a[3] + i * 2, x86_rd16(C, a[1] + i * 2));
    return a[2];
}
FN(g_GetGlyphIndicesA) {
    uint32_t i;
    for (i = 0; i < a[2] && i < 0x10000u; i++) x86_wr16(C, a[3] + i * 2, x86_rd8(C, a[1] + i));
    return a[2];
}
/* GetCharacterPlacement(hdc, str, count, max extent, GCP_RESULTS*, flags): left to right, one
   glyph per character (the glyph index is the character), the advances from the font. Returns
   height << 16 | width. D3DX's ID3DXFont lays out its text so. */
static uint32_t char_placement(qwin *w, uint32_t *a, int wide)
{
    uint32_t r = a[4], n = a[2], i, x = 0, fit = 0, outs, order, dx, caret, cls, glyphs, maxg;
    qdc *d = DCP(w, a[0]);
    int bold = 0, fi = d ? font_of(w, d, &bold) : 0;
    if (n > 0x10000u) n = 0x10000u;
    maxg = r ? RD32(r + 28) : n;
    if (r && maxg < n) n = maxg;
    outs = r ? RD32(r + 4) : 0; order = r ? RD32(r + 8) : 0; dx = r ? RD32(r + 12) : 0;
    caret = r ? RD32(r + 16) : 0; cls = r ? RD32(r + 20) : 0; glyphs = r ? RD32(r + 24) : 0;
    for (i = 0; i < n; i++) {
        uint32_t ch = wide ? x86_rd16(C, a[1] + i * 2u) : x86_rd8(C, a[1] + i);
        int cw = char_w(w, a[0], ch);
        if ((a[5] & 0x00080000u) && a[3] && x + (uint32_t)cw > a[3]) break;   /* GCP_MAXEXTENT */
        if (outs) { if (wide) x86_wr16(C, outs + i * 2u, (uint16_t)ch); else x86_wr8(C, outs + i, (uint8_t)ch); }
        if (order) WR32(order + i * 4u, i);
        if (dx) WR32(dx + i * 4u, (uint32_t)cw);
        if (caret) WR32(caret + i * 4u, x);
        if (cls) x86_wr8(C, cls + i, 0);
        if (glyphs) x86_wr16(C, glyphs + i * 2u, (uint16_t)ch);
        x += (uint32_t)cw; fit++;
    }
    if (r) { WR32(r + 28, fit); WR32(r + 32, fit); }
    return (uint32_t)FD(fi)->height << 16 | (x & 0xFFFFu);
}
FN(g_GetCharacterPlacementW) { return char_placement(w, a, 1); }
FN(g_GetCharacterPlacementA) { return char_placement(w, a, 0); }
/* GetFontUnicodeRanges(hdc, GLYPHSET*): the built-in fonts cover Basic Latin and Latin-1. With no
   buffer it answers the size needed. D3DX looks this function up before its first font and fails
   that font without it (Rocket Club). */
FN(g_GetFontUnicodeRanges)
{
    static const uint16_t rg[][2] = { { 0x20, 0x5F }, { 0xA0, 0x60 } };
    uint32_t g = a[1], i, n = 2, size = 16u + 4u * n;
    (void)w;
    if (!g) return size;
    WR32(g, size); WR32(g + 4, 0); WR32(g + 8, 0x5Fu + 0x60u); WR32(g + 12, n);
    for (i = 0; i < n; i++) { x86_wr16(C, g + 16 + i * 4u, rg[i][0]); x86_wr16(C, g + 18 + i * 4u, rg[i][1]); }
    return size;
}
FN(g_GetTextExtentExPointW) {            /* (hdc, str, n, max extent, *fit, *widths, *size) */
    uint32_t b[4];
    wchar16 t[512];
    qdc *d = DCP(w, a[0]);
    int n = (int)a[2], bold = 0, fi, i, x = 0, fit = 0;
    if (n > 511) n = 511;
    for (i = 0; i < n; i++) t[i] = x86_rd16(C, a[1] + (uint32_t)i * 2);
    fi = d ? font_of(w, d, &bold) : 0;
    for (i = 0; i < n; i++) {
        x = gdi_text_width(fi, t, i + 1) + (bold ? i + 1 : 0);   /* as GetTextExtentPoint32W */
        if (a[4] && (int32_t)a[3] >= 0 && x > (int)a[3]) break;
        fit = i + 1;
        if (a[5]) x86_wr32(C, a[5] + (uint32_t)i * 4, (uint32_t)x);
    }
    if (a[4]) x86_wr32(C, a[4], (uint32_t)fit);
    b[0] = a[0]; b[1] = a[1]; b[2] = a[2]; b[3] = a[6];
    return g_GetTextExtentPoint32W(w, b);
}
/* GetObjectType: OBJ_PEN 1, BRUSH 2, DC 3, PAL 5, FONT 6, BITMAP 7, REGION 8 */
FN(g_GetObjectType) {
    qobj *o = O(w, a[0], 0);
    if (!o) return 0;
    switch (o->type) { case GO_PEN: return 1; case GO_BRUSH: return 2; case GO_DC: return 3; case GO_PALETTE: return 5; case GO_FONT: return 6; case GO_BITMAP: return 7; case GO_RGN: return 8; default: return 0; }
}
/* GetTextFace: our fonts are the UI face and a fixed one */
static uint32_t text_face(qwin *w, const uint32_t *a, int wide)
{
    qdc *d = DCP(w, a[0]);
    int bold = 0, fi = d ? font_of(w, d, &bold) : 0;
    const char *face = fi == F_FIXED13 ? "Courier New" : "MS Sans Serif";
    uint32_t n = (uint32_t)strlen(face), i;
    if (!a[2]) return n + 1;
    if (!a[1]) return 0;
    if (n > a[1] - 1) n = a[1] - 1;
    for (i = 0; i < n; i++) { if (wide) x86_wr16(C, a[2] + i * 2, (uint8_t)face[i]); else x86_wr8(C, a[2] + i, (uint8_t)face[i]); }
    if (wide) x86_wr16(C, a[2] + n * 2, 0); else x86_wr8(C, a[2] + n, 0);
    return n;
}
static uint32_t g_GetTextMetricsW(qwin *w, uint32_t *a);
/* GdiGetCharDimensions(hdc, TEXTMETRICW *, height): the average width of a-z A-Z */
FN(g_GdiGetCharDimensions) {
    qdc *d = DCP(w, a[0]);
    int bold = 0, fi = d ? font_of(w, d, &bold) : 0, i;
    wchar16 abc[52];
    for (i = 0; i < 26; i++) { abc[i] = (wchar16)('a' + i); abc[26 + i] = (wchar16)('A' + i); }
    if (a[1]) g_GetTextMetricsW(w, a);
    if (a[2]) WR32(a[2], (uint32_t)FD(fi)->height);
    return (uint32_t)((gdi_text_width(fi, abc, 52) / 26 + 1) / 2);
}
FN(g_GetTextFaceA) { return text_face(w, a, 0); }
FN(g_GetTextFaceW) { return text_face(w, a, 1); }
/* Font families QRX offers to a font picker. The runner maps any requested face to its built-in
 * glyph set by size/pitch, so these are the standard names apps expect to find and select. */
static const struct { const char *name; int fixed; } g_fontfam[] = {
    { "Arial", 0 }, { "Times New Roman", 0 }, { "Courier New", 1 }, { "MS Sans Serif", 0 },
    { "MS Serif", 0 }, { "Tahoma", 0 }, { "Small Fonts", 0 }, { "System", 0 },
    { "Fixedsys", 1 }, { "Terminal", 1 },
};
/* EnumFontFamilies[Ex][A/W]: call the guest callback once per family with an ENUMLOGFONTEX and a
 * TEXTMETRIC, continuing while it returns non-zero. Enough for WordPad/Write and any font combo. */
static uint32_t enum_font_families(qwin *w, uint32_t proc, uint32_t lparam, int wide, uint32_t want_face)
{
    char fn[64]; uint32_t lf = qw_alloc(w, 356), tm = qw_alloc(w, 76), ret = 1;
    unsigned fam; int j;
    for (fam = 0; fam < sizeof(g_fontfam) / sizeof(g_fontfam[0]); fam++) {
        const char *nm = g_fontfam[fam].name;
        int cs = g_fontfam[fam].fixed ? 0x30 : 0x20;   /* FIXED_PITCH|FF_MODERN vs VARIABLE_PITCH */
        if (want_face) {
            if (wide) { wchar16 wf[64]; qw_rd_wstr(w, want_face, wf, 64); w2a(fn, wf, sizeof(fn)); }
            else qw_rd_str(w, want_face, fn, sizeof(fn));
            if (fn[0] && strcmp(fn, nm)) continue;
        }
        for (j = 0; j < 356; j += 4) WR32(lf + (uint32_t)j, 0);
        for (j = 0; j < 76; j += 4) WR32(tm + (uint32_t)j, 0);
        WR32(lf + 0, (uint32_t)(-13)); WR32(lf + 16, 400);              /* lfHeight, lfWeight */
        x86_wr8(C, lf + 23, (uint8_t)cs);                              /* lfPitchAndFamily */
        /* lfFaceName (offset 28) + ENUMLOGFONTEX.elfFullName (offset 28+64=92), wide or ANSI */
        for (j = 0; nm[j] && j < 31; j++) { if (wide) x86_wr16(C, lf + 28 + (uint32_t)j * 2, (uint8_t)nm[j]); else x86_wr8(C, lf + 28 + (uint32_t)j, (uint8_t)nm[j]); }
        for (j = 0; nm[j] && j < 63; j++) { if (wide) x86_wr16(C, lf + 92 + (uint32_t)j * 2, (uint8_t)nm[j]); else x86_wr8(C, lf + 92 + (uint32_t)j, (uint8_t)nm[j]); }
        WR32(tm + 0, 16); WR32(tm + 4, 13); WR32(tm + 8, 3);           /* tmHeight, tmAscent, tmDescent */
        WR32(tm + 20, 7); WR32(tm + 24, 14); WR32(tm + 28, 400);       /* tmAveCharWidth, tmMaxCharWidth, tmWeight */
        x86_wr8(C, tm + 55, (uint8_t)(g_fontfam[fam].fixed ? 0x30 : 0x21));   /* tmPitchAndFamily */
        ret = qw_call(w, proc, 4, lf, tm, 4u /* TRUETYPE_FONTTYPE */, lparam);
        if (!ret) break;
    }
    qw_free(w, tm); qw_free(w, lf);
    return ret;
}
FN(g_EnumFontFamiliesExW) { return enum_font_families(w, a[2], a[3], 1, a[1] ? a[1] + 28 : 0); }   /* (hdc, LOGFONT*, proc, lParam, flags) */
FN(g_EnumFontFamiliesExA) { return enum_font_families(w, a[2], a[3], 0, a[1] ? a[1] + 28 : 0); }
FN(g_EnumFontFamiliesW)   { return enum_font_families(w, a[2], a[3], 1, a[1]); }                   /* (hdc, lpszFamily, proc, lParam) */
FN(g_EnumFontFamiliesA)   { return enum_font_families(w, a[2], a[3], 0, a[1]); }
FN(g_GetTextMetricsW) {
    qdc *d = DCP(w, a[0]);
    int bold = 0, fi = d ? font_of(w, d, &bold) : 0, i;
    const qfont_data *f = FD(fi);
    wchar16 x = 'x';
    for (i = 0; i < 60; i += 4) WR32(a[1] + (uint32_t)i, 0);
    WR32(a[1], (uint32_t)f->height); WR32(a[1] + 4, (uint32_t)f->baseline); WR32(a[1] + 8, (uint32_t)(f->height - f->baseline));
    WR32(a[1] + 20, (uint32_t)gdi_text_width(fi, &x, 1)); WR32(a[1] + 24, (uint32_t)(gdi_text_width(fi, &x, 1) * 2));
    WR32(a[1] + 28, bold ? 700 : 400);
    x86_wr16(C, a[1] + 44, ' '); x86_wr16(C, a[1] + 46, 0xFF); x86_wr16(C, a[1] + 48, '?'); x86_wr16(C, a[1] + 50, ' ');
    x86_wr8(C, a[1] + 55, fi == F_FIXED13 ? 0x30 : 0x21);
    return 1;
}
FN(g_TextOutW) {
    qdc *d = DCP(w, a[0]);
    wchar16 t[1024];
    int n = (int)a[4], i;
    if (!d) return 0;
    if (n > 1023) n = 1023;
    for (i = 0; i < n; i++) t[i] = x86_rd16(C, a[3] + (uint32_t)i * 2);
    { int adv = text_out(w, d, (int32_t)a[1], (int32_t)a[2], t, n); if (d->ta & 1) d->px += adv; }
    return 1;
}
FN(g_ExtTextOutW) {      /* (hdc, x, y, options, lprect, lpString, count, lpDx) */
    qdc *d = DCP(w, a[0]);
    wchar16 t[1024];
    int n = (int)a[6], i, bk;
    if (!d) return 0;
    if ((a[3] & 2) && a[4]) gdi_fill(d, (int32_t)RD32(a[4]), (int32_t)RD32(a[4] + 4), (int32_t)RD32(a[4] + 8), (int32_t)RD32(a[4] + 12), rgb_of(d->bkcol));
    if (n > 1023) n = 1023;
    for (i = 0; i < n; i++) t[i] = x86_rd16(C, a[5] + (uint32_t)i * 2);
    bk = d->bkmode;
    if ((a[3] & 2) && a[4]) d->bkmode = 1; /* ETO_OPAQUE already filled the rectangle; without one
                                              the background mode paints the cells (D3DX's glyph
                                              cache draws each glyph so over the last one) */
    text_out(w, d, (int32_t)a[1], (int32_t)a[2], t, n);
    d->bkmode = bk;
    return 1;
}
FN(g_CreateCompatibleDC) {
    uint32_t h;
    qdc *d = dc_new(w, &h);
    (void)a;
    if (!d) return 0;
    surf_resize(&d->membmp, 1, 1);
    d->s = &d->membmp;
    d->cx0 = d->cy0 = 0; d->cx1 = d->cy1 = 1;
    return h;
}
FN(g_DeleteDC) { dc_release(w, a[0]); return 1; }
FN(g_CreateCompatibleBitmap) {
    uint32_t h = gdi_new(w, GO_BITMAP);
    qobj *o = O(w, h, GO_BITMAP);
    (void)a;
    if (o) surf_resize(&o->bmp, (int)a[1], (int)a[2]);
    return h;
}
FN(g_CreateBitmap) {      /* (width, height, planes, bpp, bits): word-aligned rows, top-down */
    uint32_t h = gdi_new(w, GO_BITMAP);
    qobj *o = O(w, h, GO_BITMAP);
    int bw = (int32_t)a[0], bh = (int32_t)a[1], bpp = (int)(a[2] * a[3]), x, y;
    if (!o) return h;
    if (bw <= 0 || bh <= 0 || bw > 4096 || bh > 4096) { surf_resize(&o->bmp, 1, 1); return h; }
    surf_resize(&o->bmp, bw, bh);
    o->mono = bpp == 1;
    if (o->mono) for (y = 0; y < bh; y++) for (x = 0; x < bw; x++) o->bmp.pix[(size_t)y * (size_t)bw + (size_t)x] = 0xFFFFFF;
    if (!a[4]) return h;
    {
        uint32_t stride = (uint32_t)(((bw * bpp + 15) / 16) * 2);
        for (y = 0; y < bh; y++) for (x = 0; x < bw; x++) {
            uint32_t row = a[4] + (uint32_t)y * stride, v;
            switch (bpp) {
            case 1: v = (x86_rd8(C, row + (uint32_t)(x >> 3)) >> (7 - (x & 7))) & 1 ? 0xFFFFFF : 0; break;
            case 24: v = (uint32_t)x86_rd8(C, row + (uint32_t)x * 3) | ((uint32_t)x86_rd8(C, row + (uint32_t)x * 3 + 1) << 8) | ((uint32_t)x86_rd8(C, row + (uint32_t)x * 3 + 2) << 16); break;
            case 32: v = RD32(row + (uint32_t)x * 4) & 0xFFFFFF; break;
            case 16: { uint32_t p = x86_rd16(C, row + (uint32_t)x * 2); v = ((p >> 10 & 31) << 19) | ((p >> 5 & 31) << 11) | ((p & 31) << 3); break; }
            default: v = 0; break;
            }
            o->bmp.pix[(size_t)y * (size_t)bw + (size_t)x] = v;
        }
    }
    return h;
}
FN(g_CreatePen) {
    uint32_t h = gdi_new(w, GO_PEN);
    qobj *o = O(w, h, GO_PEN);
    if (o) { o->style = (int)a[0]; o->width = a[1] ? (int)a[1] : 1; o->color = rgb_of(a[2]); }
    return h;
}
/* LOGPEN: style, then the width as a POINT, then the colour. */
FN(g_CreatePenIndirect) { uint32_t b[3]; b[0] = RD32(a[0]); b[1] = RD32(a[0] + 4); b[2] = RD32(a[0] + 12); return g_CreatePen(w, b); }
FN(g_CreateSolidBrush) {
    uint32_t h = gdi_new(w, GO_BRUSH);
    qobj *o = O(w, h, GO_BRUSH);
    if (o) o->color = rgb_of(a[0]);
    return h;
}
/* CreateDIBPatternBrush(packed DIB, usage): a solid brush in the pattern's middle grey */
FN(g_CreateDIBPatternBrush) { uint32_t b[1] = { 0x00C0C0C0u }; (void)a; return g_CreateSolidBrush(w, b); }
FN(g_CreateBrushIndirect) {
    uint32_t h = gdi_new(w, GO_BRUSH);
    qobj *o = O(w, h, GO_BRUSH);
    if (o) { o->style = RD32(a[0]) == 1 ? 1 : 0; o->color = rgb_of(RD32(a[0] + 4)); }
    return h;
}
static uint32_t make_font(qwin *w, int32_t height, int weight, int pitch)
{
    uint32_t h = gdi_new(w, GO_FONT);
    qobj *o = O(w, h, GO_FONT);
    int ht = height < 0 ? -height : height, f = F_UI13;
    if (pitch & 1) f = F_FIXED13;
    else if (!ht) f = F_UI13;
    else if (ht <= 11) f = F_UI11;
    else if (ht <= 14) f = F_UI13;
    else if (ht <= 17) f = F_UI16;
    else if (ht <= 22) f = F_UI20;
    else f = F_UI25;
    if (o) { o->font = f; o->width = weight; o->x = height; o->y = pitch; }
    return h;
}
/* GetObject of a font: the LOGFONT it was made from, as far as it is kept (height, weight,
   pitch), with the face name "Tahoma". Wide: LOGFONTW (92 bytes), else LOGFONTA (60). Uniscribe
   asks so for the font selected in a DC (D3DX's ID3DXFont, Rocket Club). */
uint32_t qw_font_logfont(qwin *w, uint32_t h, uint32_t size, uint32_t buf, int wide)
{
    static const char face[] = "Tahoma";
    qobj *o = O(w, h, GO_FONT);
    uint32_t need = wide ? 92u : 60u, i;
    if (!o) return 0;
    if (!buf) return need;
    if (size < need) need = size;
    for (i = 0; i + 4 <= need; i += 4) WR32(buf + i, 0);
    for (; i < need; i++) x86_wr8(C, buf + i, 0);
    if (need >= 4) WR32(buf, (uint32_t)o->x);
    if (need >= 20) WR32(buf + 16, (uint32_t)(o->width ? o->width : 400));
    if (need >= 28) x86_wr8(C, buf + 27, (uint8_t)(o->y & 3));
    for (i = 0; face[i] && 28u + (i + 1u) * (wide ? 2u : 1u) <= need; i++) {
        if (wide) x86_wr16(C, buf + 28 + i * 2u, (uint8_t)face[i]); else x86_wr8(C, buf + 28 + i, (uint8_t)face[i]);
    }
    return need;
}
FN(g_CreateFontW) { UNUSED; return make_font(w, (int32_t)a[0], (int)a[4], (int)(a[12] & 3)); }
FN(g_CreateFontIndirectW) { return make_font(w, (int32_t)RD32(a[0]), (int)RD32(a[0] + 16), x86_rd8(C, a[0] + 27) & 3); }
FN(g_SelectObject) {
    qdc *d = DCP(w, a[0]);
    qobj *o = O(w, a[1], 0);
    uint32_t old = 0;
    if (!d || !o) return 0;
    switch (o->type) {
    case GO_PEN: old = d->pen; d->pen = a[1]; break;
    case GO_BRUSH: old = d->brush; d->brush = a[1]; break;
    case GO_FONT: old = d->font; d->font = a[1]; break;
    case GO_BITMAP:
        old = d->bitmap ? d->bitmap : 1;
        d->bitmap = a[1];
        d->s = &o->bmp;
        d->cx0 = d->cy0 = 0; d->cx1 = o->bmp.w; d->cy1 = o->bmp.h;
        d->bx0 = d->by0 = 0; d->bx1 = o->bmp.w; d->by1 = o->bmp.h; d->nex = 0;
        if (old == 1) old = I2H(31);    /* pseudo default bitmap */
        break;
    case GO_RGN: return 1;
    default: return 0;
    }
    return old;
}
static uint32_t g_SelectClipRgn(qwin *w, uint32_t *a);
/* GetCurrentObject(hdc, type): what is selected, else the stock default */
FN(g_GetCurrentObject) {
    qdc *d = DCP(w, a[0]);
    uint32_t h = 0, b[1];
    if (!d) return 0;
    switch (a[1]) {
    case 1: h = d->pen; b[0] = 7; break;          /* OBJ_PEN: BLACK_PEN */
    case 2: h = d->brush; b[0] = 0; break;        /* OBJ_BRUSH: WHITE_BRUSH */
    case 5: h = d->pal; b[0] = 15; break;         /* OBJ_PAL: DEFAULT_PALETTE */
    case 6: h = d->font; b[0] = 13; break;        /* OBJ_FONT: SYSTEM_FONT */
    case 7: return d->bitmap ? d->bitmap : I2H(31);   /* OBJ_BITMAP */
    default: return 0;
    }
    return h ? h : g_GetStockObject(w, b);
}
/* ExtSelectClipRgn(hdc, rgn, mode): RGN_COPY (5) as SelectClipRgn; the others keep the clip */
FN(g_ExtSelectClipRgn) { if (a[2] == 5 || !a[1]) return g_SelectClipRgn(w, a); UNUSED; return 2; }
static uint32_t g_realized;                 /* the palette in the system palette */
static void dib_forget(uint32_t h);
FN(g_DeleteObject) {
    qobj *o = O(w, a[0], 0);
    if (!o || o->stock || o->type == GO_DC) return o ? 1 : 0;
    free(o->bmp.pix);
    free(o->pal);
    if (a[0] == g_realized) g_realized = 0;
    if (o->type == GO_BITMAP) dib_forget(a[0]);
    memset(o, 0, sizeof(*o));
    return 1;
}
static int dib_get_bits(qwin *w, uint32_t h, uint32_t bytes, uint32_t out, uint32_t *done);
static int dib_describe(qwin *w, uint32_t h, uint32_t bitmap);
typedef struct qdib { uint32_t h, mem, stride; int w, h_, bpp, topdown; uint32_t pal[256]; uint8_t *shadow; uint64_t at; } qdib;
static qdib *dib_of(uint32_t h);
/* (bitmap, bytes, buffer): rows of 32 bits per pixel, the depth GetObject reports */
FN(g_GetBitmapBits) {
    qobj *o = O(w, a[0], GO_BITMAP);
    uint32_t n = 0, total;
    int x, y;
    if (!o || !o->bmp.pix) return 0;
    if (dib_get_bits(w, a[0], a[1], a[2], &n)) return n;
    total = (uint32_t)o->bmp.w * (uint32_t)o->bmp.h * 4u;
    if (!a[2]) return total;
    for (y = 0; y < o->bmp.h && n + 4u <= a[1]; y++)
        for (x = 0; x < o->bmp.w && n + 4u <= a[1]; x++, n += 4u)
            x86_wr32(C, a[2] + n, o->bmp.pix[(size_t)y * (size_t)o->bmp.w + (size_t)x] & 0xFFFFFFu);
    return n;
}
FN(g_GetObjectW) {
    qobj *o = O(w, a[0], 0);
    if (!o) return 0;
    if (o->type == GO_FONT) return qw_font_logfont(w, a[0], a[1], a[2], 1);
    if (o->type == GO_BITMAP && a[1] >= 24) {
        uint32_t i;
        for (i = 0; i < 24; i += 4) WR32(a[2] + i, 0);
        WR32(a[2] + 4, (uint32_t)o->bmp.w); WR32(a[2] + 8, (uint32_t)o->bmp.h); WR32(a[2] + 12, (uint32_t)o->bmp.w * 4);
        x86_wr16(C, a[2] + 16, 1); x86_wr16(C, a[2] + 18, o->mono ? 1 : 32); if (o->mono) WR32(a[2] + 12, (uint32_t)((o->bmp.w + 15) / 16 * 2));
        if (dib_describe(w, a[0], a[2]) && a[1] >= 84) {
            /* DIBSECTION: BITMAP, BITMAPINFOHEADER, dsBitfields[3], dshSection, dsOffset (Hellbender
               reads the header after a GetObject of 84 bytes) */
            qdib *d = dib_of(a[0]);
            uint32_t b = a[2] + 24;
            for (i = 24; i < 84; i += 4) WR32(a[2] + i, 0);
            WR32(b, 40); WR32(b + 4, (uint32_t)d->w); WR32(b + 8, d->topdown ? (uint32_t)-d->h_ : (uint32_t)d->h_);
            x86_wr16(C, b + 12, 1); x86_wr16(C, b + 14, (uint16_t)d->bpp);
            WR32(b + 20, d->stride * (uint32_t)d->h_);
            if (d->bpp == 16) { WR32(a[2] + 64, 0x7C00u); WR32(a[2] + 68, 0x03E0u); WR32(a[2] + 72, 0x001Fu); }
            if (d->bpp == 32) { WR32(a[2] + 64, 0xFF0000u); WR32(a[2] + 68, 0x00FF00u); WR32(a[2] + 72, 0x0000FFu); }
            return 84;
        }
        return 24;
    }
    return 0;
}
static uint32_t rop3(uint32_t rop, uint32_t s, uint32_t dd, uint32_t p)
{
    switch (rop) {
    case 0x00CC0020u: return s;
    case 0x00EE0086u: return s | dd;
    case 0x008800C6u: return s & dd;
    case 0x00660046u: return s ^ dd;
    case 0x00440328u: return s & ~dd;
    case 0x00330008u: return ~s & 0xFFFFFF;
    case 0x001100A6u: return ~(s | dd) & 0xFFFFFF;
    case 0x00BB0226u: return (~s & 0xFFFFFF) | dd;
    case 0x00550009u: return ~dd & 0xFFFFFF;
    case 0x00000042u: return 0;
    case 0x00FF0062u: return 0xFFFFFF;
    case 0x00F00021u: return p;
    case 0x005A0049u: return p ^ dd;
    case 0x00C000CAu: return p & s;
    case 0x00AA0029u: return dd;
    default: return s;
    }
}
/* DIB sections: the program writes pixels into guest memory; the bitmap object is
 * refreshed from it before it is used as a blit source */

/* DIB sections by bitmap handle: open addressing, deleted entries marked DIB_GONE. Delphi
   programs keep a DIB section per TBitmap, hundreds of them (Smugglers 3). */
#define NDIB 4096u
#define DIB_GONE 0xFFFFFFFFu
static qdib g_dib[NDIB];
static uint32_t dib_hash(uint32_t h) { return (h * 2654435761u) >> 12 & (NDIB - 1u); }
static qdib *dib_of(uint32_t h)
{
    uint32_t i = dib_hash(h), k;
    if (!h || h == DIB_GONE) return NULL;
    for (k = 0; k < NDIB; k++, i = (i + 1u) & (NDIB - 1u)) {
        if (g_dib[i].h == h) return &g_dib[i];
        if (!g_dib[i].h) return NULL;
    }
    return NULL;
}
static void dib_forget(uint32_t h) { qdib *d = dib_of(h); if (d) { d->h = DIB_GONE; free(d->shadow); d->shadow = NULL; } }
void qw_dib_register(qwin *w, uint32_t hbm, uint32_t mem, uint32_t bmi, int bw, int bh, int bpp, uint32_t stride)
{
    qdib *d = dib_of(hbm);
    int k;
    if (!d) {                                /* the first free or deleted entry on the way */
        uint32_t i = dib_hash(hbm), n;
        for (n = 0; n < NDIB; n++, i = (i + 1u) & (NDIB - 1u)) if (!g_dib[i].h || g_dib[i].h == DIB_GONE) { d = &g_dib[i]; break; }
        if (!d) { qw_log(w, "DIB section table full"); return; }
    }
    free(d->shadow);
    d->h = hbm; d->mem = mem; d->stride = stride; d->w = bw; d->h_ = bh < 0 ? -bh : bh;
    d->bpp = bpp; d->topdown = bh < 0; d->at = 0;
    /* what the program's memory held at the last sync: a pixel that differs from it was written
       by the program, one that does not may have been drawn by GDI (16, 24 and 32 bits) */
    d->shadow = bpp >= 16 ? (uint8_t *)malloc((size_t)stride * (size_t)d->h_) : NULL;
    if (d->shadow) x86_read_mem(C, mem, d->shadow, stride * (uint32_t)d->h_);
    for (k = 0; k < 256; k++) {
        uint32_t q = bpp <= 8 ? RD32(bmi + 40 + (uint32_t)k * 4) : 0;   /* RGBQUAD b,g,r */
        d->pal[k] = q & 0xFFFFFF;
    }
}
/* A DIB section's pixels are the program's memory, at its own depth; rows come top line first. */
static int dib_get_bits(qwin *w, uint32_t h, uint32_t bytes, uint32_t out, uint32_t *done)
{
    qdib *d = dib_of(h);
    uint32_t y, i, n = 0, row;
    if (!d) return 0;
    row = (uint32_t)(((d->w * d->bpp + 15) / 16) * 2);
    if (!out) { *done = row * (uint32_t)d->h_; return 1; }
    for (y = 0; y < (uint32_t)d->h_; y++) {
        uint32_t from = d->mem + (d->topdown ? y : (uint32_t)d->h_ - 1u - y) * d->stride;
        for (i = 0; i < row && n < bytes; i++, n++) x86_wr8(C, out + n, x86_rd8(C, from + i));
    }
    *done = n;
    return 1;
}
static int dib_describe(qwin *w, uint32_t h, uint32_t bitmap)
{
    qdib *d = dib_of(h);
    if (!d) return 0;
    WR32(bitmap + 12, d->stride);
    x86_wr16(C, bitmap + 18, (uint16_t)d->bpp);
    WR32(bitmap + 20, d->mem);
    return 1;
}
uint32_t qw_dib_colortable(qwin *w, uint32_t hdc, uint32_t start, uint32_t n, uint32_t rgbq)
{
    qdc *d = DCP(w, hdc);
    qdib *b = d ? dib_of(d->bitmap) : NULL;
    uint32_t i;
    if (!b) return 0;
    for (i = 0; i < n && start + i < 256; i++) b->pal[start + i] = RD32(rgbq + i * 4) & 0xFFFFFF;
    return n;
}
/* GetDIBColorTable: the table of the DIB section selected into the DC (RGBQUAD: B, G, R, 0).
 * Monster Truck Madness reads it back and builds its identity palette from it. */
uint32_t qw_dib_getcolortable(qwin *w, uint32_t hdc, uint32_t start, uint32_t n, uint32_t rgbq)
{
    qdc *d = DCP(w, hdc);
    qdib *b = d ? dib_of(d->bitmap) : NULL;
    uint32_t i, max;
    if (!b || b->bpp > 8) return 0;
    max = 1u << b->bpp;
    for (i = 0; i < n && start + i < max; i++) if (rgbq) WR32(rgbq + i * 4, b->pal[start + i] & 0xFFFFFF);
    return i;
}
/* Two-way for 16, 24 and 32 bits: pixels the program wrote since the last sync come in, the
   others keep what GDI drew there (BitBlt, TextOut into the DIB) and that goes out to the program's
   memory. The Reflexive Arcade wrapper composes its screen so: pictures and text drawn into a DIB
   section, which is then blitted to the window. Once per API call. */
static void dib_sync2(qwin *w, qdib *b, qobj *o)
{
    uint8_t row[16384];
    int y, x, bpp = b->bpp / 8;
    if (b->at == w->api_calls) return;
    b->at = w->api_calls;
    for (y = 0; y < b->h_; y++) {
        uint32_t *dst = o->bmp.pix + (size_t)y * (size_t)o->bmp.w, gm = b->mem + (uint32_t)(b->topdown ? y : b->h_ - 1 - y) * b->stride;
        uint8_t *sh = b->shadow + (size_t)(b->topdown ? y : b->h_ - 1 - y) * b->stride;
        int changed = 0;
        x86_read_mem(C, gm, row, b->stride);
        for (x = 0; x < b->w && x < o->bmp.w; x++) {
            uint8_t *g = row + x * bpp, *s = sh + x * bpp;
            uint32_t hp = dst[x] & 0xFFFFFFu, gp, e;
            if (bpp == 2) {
                uint32_t p = (uint32_t)(g[0] | g[1] << 8);
                if (g[0] != s[0] || g[1] != s[1]) { dst[x] = ((p >> 10 & 31) << 19) | ((p >> 5 & 31) << 11) | ((p & 31) << 3); continue; }
                e = ((hp >> 19 & 31) << 10) | ((hp >> 11 & 31) << 5) | (hp >> 3 & 31);
                if (e != (p & 0x7FFF)) { g[0] = (uint8_t)e; g[1] = (uint8_t)(e >> 8 | (g[1] & 0x80)); changed = 1; }
            } else {
                gp = (uint32_t)g[0] | (uint32_t)g[1] << 8 | (uint32_t)g[2] << 16;
                if (g[0] != s[0] || g[1] != s[1] || g[2] != s[2]) { dst[x] = gp; continue; }
                if (gp != hp) { g[0] = (uint8_t)hp; g[1] = (uint8_t)(hp >> 8); g[2] = (uint8_t)(hp >> 16); changed = 1; }
            }
        }
        if (changed) x86_write_mem(C, gm, row, b->stride);
        memcpy(sh, row, b->stride);
    }
}
static void dib_sync(qwin *w, uint32_t hbm)
{
    qdib *b = dib_of(hbm);
    qobj *o = b ? O(w, hbm, GO_BITMAP) : NULL;
    uint8_t row[16384];
    int y, x;
    if (!o || !o->bmp.pix || b->stride > sizeof(row)) return;
    if (b->shadow && o->bmp.w >= b->w && o->bmp.h >= b->h_) { dib_sync2(w, b, o); return; }
    for (y = 0; y < b->h_; y++) {
        uint32_t *dst = o->bmp.pix + (size_t)y * (size_t)o->bmp.w;
        x86_read_mem(C, b->mem + (uint32_t)(b->topdown ? y : b->h_ - 1 - y) * b->stride, row, b->stride);
        for (x = 0; x < b->w && x < o->bmp.w; x++) {
            switch (b->bpp) {
            case 8: dst[x] = b->pal[row[x]]; break;
            case 16: { uint32_t p = (uint32_t)(row[x * 2] | (row[x * 2 + 1] << 8)); dst[x] = ((p >> 10 & 31) << 19) | ((p >> 5 & 31) << 11) | ((p & 31) << 3); break; }
            case 24: dst[x] = (uint32_t)row[x * 3] | ((uint32_t)row[x * 3 + 1] << 8) | ((uint32_t)row[x * 3 + 2] << 16); break;
            case 32: dst[x] = (uint32_t)row[x * 4] | ((uint32_t)row[x * 4 + 1] << 8) | ((uint32_t)row[x * 4 + 2] << 16); break;
            default: dst[x] = 0; break;
            }
        }
    }
}
static int blt(qwin *w, qdc *d, int x, int y, int cw, int ch, qdc *s, int sx, int sy, int sw, int sh, uint32_t rop)
{
    qobj *b = d ? cur_brush(w, d) : NULL;
    uint32_t pat = b ? b->color : 0;
    if (s && s->bitmap) dib_sync(w, s->bitmap);
    int i, j, patb = is_pattern(b);
    qobj *sbm = s && s->bitmap ? O(w, s->bitmap, GO_BITMAP) : NULL, *dbm = d && d->bitmap ? O(w, d->bitmap, GO_BITMAP) : NULL;
    int smono = sbm && sbm->mono, dmono = dbm && dbm->mono;
    uint32_t mfg = d ? rgb_of(d->textcol) : 0, mbg = d ? rgb_of(d->bkcol) : 0, sbk = s ? rgb_of(s->bkcol) : 0;
    if (!d) return 0;
    if (cw < 0 || ch < 0) return 1;
    for (j = 0; j < ch; j++) {
        int dy = TY(d, y + j), syy;
        if (dy < d->cy0 || dy >= d->cy1) continue;
        syy = s ? TY(s, sy + (sh == ch ? j : j * sh / (ch ? ch : 1))) : 0;
        for (i = 0; i < cw; i++) {
            int dx = TX(d, x + i);
            uint32_t sv = 0, *dp;
            if (dx < d->cx0 || dx >= d->cx1) continue;
            if (d->nex && excluded(d, dx, dy)) continue;
            if (patb) pat = pat_pix(d, b, dx, dy);
            if (s) {
                int sxx = TX(s, sx + (sw == cw ? i : i * sw / (cw ? cw : 1)));
                if (sxx < 0 || syy < 0 || sxx >= s->s->w || syy >= s->s->h) continue;
                sv = s->s->pix[(size_t)syy * (size_t)s->s->w + (size_t)sxx];
                /* colour conversion between 1-bpp and colour bitmaps (Windows rules) */
                if (smono && !dmono) sv = sv ? mbg : mfg;
                else if (dmono && !smono) sv = (sv & 0xFFFFFF) == sbk ? 0xFFFFFF : 0;
            }
            dp = &d->s->pix[(size_t)dy * (size_t)d->s->w + (size_t)dx];
            *dp = rop3(rop, sv, *dp, pat) & 0xFFFFFF;
        }
    }
    return 1;
}
/* Device-independent bits onto a DC; source y counts from the picture's top. */
static uint32_t dib_draw(qwin *w, qdc *d, int x, int y, int cw, int ch, int sx, int sy, int sw, int sh, uint32_t bits, uint32_t bmi, uint32_t usage)
{
    uint32_t hsize, ncol, comp, stride, pal[256];
    int bw, bh, top, bpp, i, j, have = -1;
    uint8_t *row;
    if (!d || !d->s || !d->s->pix || !bits || !bmi || cw <= 0 || ch <= 0 || sw <= 0 || sh <= 0) return 0;
    hsize = RD32(bmi);
    bw = (int)RD32(bmi + 4);
    bh = (int)RD32(bmi + 8);
    bpp = x86_rd16(C, bmi + 14);
    comp = RD32(bmi + 16);
    ncol = RD32(bmi + 32);
    top = bh < 0;
    if (top) bh = -bh;
    if (bw <= 0 || !bh || (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) || (comp != 0 && comp != 3)) return 0;
    if (bpp <= 8) {
        uint32_t n = ncol ? ncol : 1u << bpp, k;
        const uint32_t *sys = qw_sys_palette();
        if (n > 256) n = 256;
        memset(pal, 0, sizeof(pal));
        for (k = 0; k < n; k++) {
            if (usage == 1) pal[k] = sys[x86_rd16(C, bmi + hsize + k * 2) & 255];
            else { uint32_t q = RD32(bmi + hsize + k * 4); pal[k] = q & 0xFFFFFF; }
        }
    }
    stride = (((uint32_t)bw * (uint32_t)bpp + 31u) / 32u) * 4u;
    row = (uint8_t *)malloc(stride);
    if (!row) return 0;
    for (j = 0; j < ch; j++) {
        int dy = TY(d, y + j), yy = sy + j * sh / ch;
        if (dy < d->cy0 || dy >= d->cy1 || dy < 0 || dy >= d->s->h || yy < 0 || yy >= bh) continue;
        if (yy != have) { x86_read_mem(C, bits + (uint32_t)(top ? yy : bh - 1 - yy) * stride, row, stride); have = yy; }
        for (i = 0; i < cw; i++) {
            int dx = TX(d, x + i), xx = sx + i * sw / cw;
            uint32_t v;
            if (dx < d->cx0 || dx >= d->cx1 || dx < 0 || dx >= d->s->w || xx < 0 || xx >= bw) continue;
            switch (bpp) {
            case 1: v = pal[(row[xx >> 3] >> (7 - (xx & 7))) & 1]; break;
            case 4: v = pal[(row[xx >> 1] >> ((xx & 1) ? 0 : 4)) & 15]; break;
            case 8: v = pal[row[xx]]; break;
            case 16: { uint32_t p = row[xx * 2] | ((uint32_t)row[xx * 2 + 1] << 8);
                v = comp == 3 ? ((p >> 11 & 31) << 19) | ((p >> 5 & 63) << 10) | ((p & 31) << 3)
                              : ((p >> 10 & 31) << 19) | ((p >> 5 & 31) << 11) | ((p & 31) << 3); break; }
            case 24: v = row[xx * 3] | ((uint32_t)row[xx * 3 + 1] << 8) | ((uint32_t)row[xx * 3 + 2] << 16); break;
            default: v = row[xx * 4] | ((uint32_t)row[xx * 4 + 1] << 8) | ((uint32_t)row[xx * 4 + 2] << 16); break;
            }
            d->s->pix[(size_t)dy * (size_t)d->s->w + (size_t)dx] = v;
        }
    }
    free(row);
    return 1;
}
FN(g_StretchDIBits) {                    /* (hdc, x, y, w, h, xsrc, ysrc, wsrc, hsrc, bits, info, usage, rop) */
    return dib_draw(w, DCP(w, a[0]), (int32_t)a[1], (int32_t)a[2], (int32_t)a[3], (int32_t)a[4], (int32_t)a[5], (int32_t)a[6], (int32_t)a[7], (int32_t)a[8], a[9], a[10], a[11]) ? a[8] : 0;
}
FN(g_SetDIBitsToDevice) {                /* (hdc, x, y, w, h, xsrc, ysrc, first line, lines, bits, info, usage) */
    /* ysrc counts from the bottom of a bottom-up picture. */
    int bh = (int)RD32(a[10] + 8), h = (int32_t)a[4], ys = (int32_t)a[6];
    if (bh > 0) ys = bh - ys - h;
    return dib_draw(w, DCP(w, a[0]), (int32_t)a[1], (int32_t)a[2], (int32_t)a[3], h, (int32_t)a[5], ys, (int32_t)a[3], h, a[9], a[10], a[11]) ? a[8] : 0;
}
FN(g_SetDIBits) {                        /* (hdc, bitmap, first line, lines, bits, info, usage) */
    qobj *o = O(w, a[1], GO_BITMAP);
    qdc d;
    int bh;
    if (!o || !o->bmp.pix) return 0;
    memset(&d, 0, sizeof(d));
    d.s = &o->bmp;
    d.cx1 = o->bmp.w; d.cy1 = o->bmp.h;
    bh = (int)RD32(a[5] + 8);
    if (bh < 0) bh = -bh;
    return dib_draw(w, &d, 0, 0, o->bmp.w, o->bmp.h, 0, 0, o->bmp.w, bh, a[4], a[5], a[6]) ? a[3] : 0;
}
/* (hdc, BITMAPINFOHEADER, init, bits, BITMAPINFO, usage): a device bitmap of the header's size,
 * with the picture drawn in when init has CBM_INIT (4). InstallShield's dialog picture. */
FN(g_CreateDIBitmap) {
    uint32_t h = gdi_new(w, GO_BITMAP);
    qobj *o = O(w, h, GO_BITMAP);
    int bw, bh;
    if (!o || !a[1]) return h;
    bw = (int32_t)RD32(a[1] + 4); bh = (int32_t)RD32(a[1] + 8);
    if (bh < 0) bh = -bh;
    if (bw <= 0 || bh <= 0 || bw > 4096 || bh > 4096) { surf_resize(&o->bmp, 1, 1); return h; }
    surf_resize(&o->bmp, bw, bh);
    if ((a[2] & 4u) && a[3] && a[4]) {
        qdc d;
        int ih = (int32_t)RD32(a[4] + 8);
        memset(&d, 0, sizeof(d));
        d.s = &o->bmp;
        d.cx1 = bw; d.cy1 = bh;
        if (ih < 0) ih = -ih;
        (void)dib_draw(w, &d, 0, 0, bw, bh, 0, 0, bw, ih, a[3], a[4], a[5]);
    }
    return h;
}
/* (driver, device, output, devmode): "DISPLAY" and the like; a memory DC answers what programs
 * ask such a DC (GetDeviceCaps) and takes what they draw into it. */
FN(g_CreateDCA) { uint32_t b[1] = { 0 }; (void)a; return g_CreateCompatibleDC(w, b); }
FN(g_BitBlt) { return (uint32_t)blt(w, DCP(w, a[0]), (int32_t)a[1], (int32_t)a[2], (int32_t)a[3], (int32_t)a[4], DCP(w, a[5]), (int32_t)a[6], (int32_t)a[7], (int32_t)a[3], (int32_t)a[4], a[8]); }
FN(g_StretchBlt) { return (uint32_t)blt(w, DCP(w, a[0]), (int32_t)a[1], (int32_t)a[2], (int32_t)a[3], (int32_t)a[4], DCP(w, a[5]), (int32_t)a[6], (int32_t)a[7], (int32_t)a[8], (int32_t)a[9], a[10]); }
/* MaskBlt: where the 1-bpp mask is 1 the foreground ROP applies, where it is 0 the background
 * ROP from the top byte of MAKEROP4 (Empires & Dungeons 2 draws its sprites this way) */
static uint32_t rop3_of_index(uint32_t idx)
{
    static const uint32_t k[] = { 0x00CC0020u, 0x00EE0086u, 0x008800C6u, 0x00660046u, 0x00440328u, 0x00330008u, 0x001100A6u,
                                  0x00BB0226u, 0x00550009u, 0x00000042u, 0x00FF0062u, 0x00F00021u, 0x005A0049u, 0x00C000CAu };
    unsigned i;
    for (i = 0; i < sizeof(k) / sizeof(k[0]); i++) if ((k[i] >> 16 & 0xFFu) == idx) return k[i];
    return 0x00AA0029u;                                    /* D: leave the destination */
}
FN(g_MaskBlt) {
    qdc *d = DCP(w, a[0]), *s = DCP(w, a[5]);
    qobj *m = a[8] ? O(w, a[8], GO_BITMAP) : NULL;
    uint32_t fg = a[11] & 0xFFFFFFu, bg = rop3_of_index(a[11] >> 24);
    int cw = (int32_t)a[3], ch = (int32_t)a[4], i, j;
    if (!m || !m->bmp.pix) return (uint32_t)blt(w, d, (int32_t)a[1], (int32_t)a[2], cw, ch, s, (int32_t)a[6], (int32_t)a[7], cw, ch, fg);
    dib_sync(w, a[8]);
    for (j = 0; j < ch; j++) {
        int my = (int32_t)a[10] + j;
        for (i = 0; i < cw; ) {
            int mx = (int32_t)a[9] + i, bit = my >= 0 && my < m->bmp.h && mx >= 0 && mx < m->bmp.w && (m->bmp.pix[(size_t)my * (size_t)m->bmp.w + (size_t)mx] & 0xFFFFFFu) != 0;
            int n = 1;
            while (i + n < cw) {
                int x2 = mx + n, b2 = my >= 0 && my < m->bmp.h && x2 >= 0 && x2 < m->bmp.w && (m->bmp.pix[(size_t)my * (size_t)m->bmp.w + (size_t)x2] & 0xFFFFFFu) != 0;
                if (b2 != bit) break;
                n++;
            }
            if ((bit ? fg : bg) != 0x00AA0029u)
                blt(w, d, (int32_t)a[1] + i, (int32_t)a[2] + j, n, 1, s, (int32_t)a[6] + i, (int32_t)a[7] + j, n, 1, bit ? fg : bg);
            i += n;
        }
    }
    return 1;
}
FN(g_PatBlt) { return (uint32_t)blt(w, DCP(w, a[0]), (int32_t)a[1], (int32_t)a[2], (int32_t)a[3], (int32_t)a[4], NULL, 0, 0, 0, 0, a[5]); }
FN(g_SetPixel) { qdc *d = DCP(w, a[0]); if (d) px(d, TX(d, (int32_t)a[1]), TY(d, (int32_t)a[2]), rgb_of(a[3])); return a[3]; }
FN(g_GetPixel) {
    qdc *d = DCP(w, a[0]);
    int x, y;
    if (!d) return 0xFFFFFFFFu;
    x = TX(d, (int32_t)a[1]); y = TY(d, (int32_t)a[2]);
    if (x < 0 || y < 0 || x >= d->s->w || y >= d->s->h) return 0xFFFFFFFFu;
    return cr_of(d->s->pix[(size_t)y * (size_t)d->s->w + (size_t)x]);
}
FN(g_MoveToEx) { qdc *d = DCP(w, a[0]); if (!d) return 0; if (a[3]) { WR32(a[3], (uint32_t)d->px); WR32(a[3] + 4, (uint32_t)d->py); } d->px = (int32_t)a[1]; d->py = (int32_t)a[2]; return 1; }
FN(g_LineTo) {
    qdc *d = DCP(w, a[0]);
    qobj *p;
    if (!d) return 0;
    p = cur_pen(w, d);
    if (pen_visible(p)) line_abs(d, TX(d, d->px), TY(d, d->py), TX(d, (int32_t)a[1]), TY(d, (int32_t)a[2]), p->color, p->width);
    d->px = (int32_t)a[1]; d->py = (int32_t)a[2];
    return 1;
}
FN(g_Rectangle) {
    qdc *d = DCP(w, a[0]);
    qobj *p, *b;
    int x0 = (int32_t)a[1], y0 = (int32_t)a[2], x1 = (int32_t)a[3], y1 = (int32_t)a[4];
    if (!d) return 0;
    p = cur_pen(w, d); b = cur_brush(w, d);
    if (brush_visible(b)) fill_brush_abs(d, TX(d, x0), TY(d, y0), TX(d, x1), TY(d, y1), b);
    if (pen_visible(p)) { hline(d, x0, x1, y0, p->color); hline(d, x0, x1, y1 - 1, p->color); vline(d, x0, y0, y1, p->color); vline(d, x1 - 1, y0, y1, p->color); }
    return 1;
}
/* RoundRect(dc, l, t, r, b, corner width, corner height): rows inset by the corner ellipse */
FN(g_RoundRect) {
    qdc *d = DCP(w, a[0]);
    qobj *p, *b;
    int x0 = (int32_t)a[1], y0 = (int32_t)a[2], x1 = (int32_t)a[3], y1 = (int32_t)a[4], y, py = 0x7FFFFFFF;
    double rx = (int32_t)a[5] / 2.0, ry = (int32_t)a[6] / 2.0;
    if (!d || x1 <= x0 || y1 <= y0) return 0;
    if (rx > (x1 - x0) / 2.0) rx = (x1 - x0) / 2.0;
    if (ry > (y1 - y0) / 2.0) ry = (y1 - y0) / 2.0;
    p = cur_pen(w, d); b = cur_brush(w, d);
    for (y = y0; y < y1; y++) {
        double e = y - y0 + 0.5 < ry ? ry - (y - y0 + 0.5) : y1 - y - 0.5 < ry ? ry - (y1 - y - 0.5) : 0, in = 0;
        int xa, xb;
        if (e > 0 && ry > 0) { double t = 1.0 - (e / ry) * (e / ry); in = rx - rx * (t > 0 ? qm_sqrt(t) : 0); }
        xa = x0 + (int)(in + 0.5); xb = x1 - (int)(in + 0.5);
        if (brush_visible(b)) hline(d, xa, xb, y, b->color);
        if (pen_visible(p)) {
            if (y == y0 || y == y1 - 1) hline(d, xa, xb, y, p->color);
            else { px(d, TX(d, xa), TY(d, y), p->color); px(d, TX(d, xb - 1), TY(d, y), p->color); }
        }
        (void)py;
    }
    return 1;
}
FN(g_Ellipse) {
    qdc *d = DCP(w, a[0]);
    qobj *p, *b;
    int x0 = (int32_t)a[1], y0 = (int32_t)a[2], x1 = (int32_t)a[3] - 1, y1 = (int32_t)a[4] - 1, y;
    double cx = (x0 + x1) / 2.0, cy = (y0 + y1) / 2.0, rx = (x1 - x0) / 2.0, ry = (y1 - y0) / 2.0;
    if (!d || rx <= 0 || ry <= 0) return 0;
    p = cur_pen(w, d); b = cur_brush(w, d);
    {   /* only the rows/columns inside the clip rectangle */
        int ylo = d->cy0 - d->oy - d->voy - 2, yhi = d->cy1 - d->oy - d->voy + 2;
        if (y0 < ylo) y0 = ylo;
        if (y1 > yhi) y1 = yhi;
    }
    for (y = y0; y <= y1; y++) {
        double dy = (y - cy) / ry, t = 1.0 - dy * dy, hx;
        int xa, xb;
        if (t < 0) continue;
        hx = rx * qm_sqrt(t);
        xa = (int)(cx - hx + 0.5); xb = (int)(cx + hx + 0.5);
        if (brush_visible(b)) hline(d, xa, xb + 1, y, b->color);
        if (pen_visible(p)) {
            int k, pw = p->width > 0 ? p->width : 1;
            for (k = 0; k < pw; k++) { px(d, TX(d, xa + k), TY(d, y), p->color); px(d, TX(d, xb - k), TY(d, y), p->color); }
        }
    }
    if (pen_visible(p)) {      /* close the outline at top/bottom with x-major sampling */
        int x, xlo = d->cx0 - d->ox - d->vox + d->wox - 2, xhi = d->cx1 - d->ox - d->vox + d->wox + 2;
        if (x0 < xlo) x0 = xlo;
        if (x1 > xhi) x1 = xhi;
        for (x = x0; x <= x1; x++) {
            double dx = (x - cx) / rx, t = 1.0 - dx * dx, hy;
            if (t < 0) continue;
            hy = ry * qm_sqrt(t);
            px(d, TX(d, x), TY(d, (int)(cy - hy + 0.5)), p->color);
            px(d, TX(d, x), TY(d, (int)(cy + hy + 0.5)), p->color);
        }
    }
    return 1;
}
/* Polyline(dc, points, n): lines between the points with the pen, the current position unchanged */
FN(g_Polyline) {
    qdc *d = DCP(w, a[0]);
    qobj *p;
    uint32_t i;
    if (!d || a[2] < 2) return 0;
    p = cur_pen(w, d);
    if (pen_visible(p)) for (i = 1; i < a[2] && i < 100000; i++) {
        int xa = (int32_t)RD32(a[1] + (i - 1) * 8), ya = (int32_t)RD32(a[1] + (i - 1) * 8 + 4), xb = (int32_t)RD32(a[1] + i * 8), yb = (int32_t)RD32(a[1] + i * 8 + 4);
        line_abs(d, TX(d, xa), TY(d, ya), TX(d, xb), TY(d, yb), p->color, p->width);
    }
    return 1;
}
FN(g_Polygon) {
    qdc *d = DCP(w, a[0]);
    qobj *p, *b;
    int n = (int)a[2], i, y, ymin = 1 << 30, ymax = -(1 << 30);
    int xs[64], ys[64];
    if (!d || n < 2 || n > 64) return 0;
    for (i = 0; i < n; i++) { xs[i] = (int32_t)RD32(a[1] + (uint32_t)i * 8); ys[i] = (int32_t)RD32(a[1] + (uint32_t)i * 8 + 4); if (ys[i] < ymin) ymin = ys[i]; if (ys[i] > ymax) ymax = ys[i]; }
    p = cur_pen(w, d); b = cur_brush(w, d);
    {
        int ylo = d->cy0 - d->oy - d->voy - 1, yhi = d->cy1 - d->oy - d->voy + 1;
        if (ymin < ylo) ymin = ylo;
        if (ymax > yhi) ymax = yhi;
    }
    if (brush_visible(b)) {
        for (y = ymin; y <= ymax; y++) {
            int xi[64], k = 0, j;
            for (i = 0; i < n; i++) {
                int x0 = xs[i], y0 = ys[i], x1 = xs[(i + 1) % n], y1 = ys[(i + 1) % n];
                if ((y0 <= y && y1 > y) || (y1 <= y && y0 > y)) xi[k++] = x0 + (y - y0) * (x1 - x0) / (y1 - y0);
            }
            for (i = 0; i < k; i++) for (j = i + 1; j < k; j++) if (xi[j] < xi[i]) { int t = xi[i]; xi[i] = xi[j]; xi[j] = t; }
            for (i = 0; i + 1 < k; i += 2) hline(d, xi[i], xi[i + 1] + 1, y, b->color);
        }
    }
    if (pen_visible(p)) for (i = 0; i < n; i++) line_abs(d, TX(d, xs[i]), TY(d, ys[i]), TX(d, xs[(i + 1) % n]), TY(d, ys[(i + 1) % n]), p->color, p->width);
    return 1;
}
/* A few programs refuse anything but a 256 colour desktop. Windows would make the
 * user change it; here the desktop is whatever the program wants to hear. */
int qw_needs_256_colours(qwin *w)
{
    static const char *const names[] = { "SONICCD.EXE", "SONIC3K.EXE", NULL };
    const char *base = strrchr(w->exe_path, '/');
    int i;
    extern int qw_dd_mode_bpp;
    if (qw_dd_mode_bpp == 8) return 1;      /* Virtua Fighter 2 asks GDI before it makes a palette */
    if (!base) base = strrchr(w->exe_path, ':');
    base = base ? base + 1 : w->exe_path;
    for (i = 0; names[i]; i++) if (!strcasecmp(base, names[i])) return 1;
    return 0;
}

FN(g_GetDeviceCaps) {
    UNUSED;
    switch (a[1]) {
    case 8: return 1024; case 10: return 768;        /* HORZRES / VERTRES */
    case 12: return qw_needs_256_colours(w) ? 8 : 16; case 14: return 1;          /* BITSPIXEL / PLANES: games of the time refuse true colour desktops */
    case 88: case 90: return 96;                     /* LOGPIXELSX/Y */
    case 24: return qw_needs_256_colours(w) ? 256u : 0xFFFFFFFFu;   /* NUMCOLORS */
    case 38: return qw_needs_256_colours(w) ? 0x7E99u | 0x100u : 0x7E99u;   /* RASTERCAPS, RC_PALETTE */
    case 104: return qw_needs_256_colours(w) ? 256u : 0;  /* SIZEPALETTE */
    case 106: return qw_needs_256_colours(w) ? 20u : 0;   /* NUMRESERVED */
    case 108: return qw_needs_256_colours(w) ? 18u : 0;   /* COLORRES */
    default: return 0;
    }
}
FN(g_SetViewportOrgEx) { qdc *d = DCP(w, a[0]); if (!d) return 0; if (a[3]) { WR32(a[3], (uint32_t)d->vox); WR32(a[3] + 4, (uint32_t)d->voy); } d->vox = (int32_t)a[1]; d->voy = (int32_t)a[2]; return 1; }
FN(g_SetWindowOrgEx) { qdc *d = DCP(w, a[0]); if (!d) return 0; if (a[3]) { WR32(a[3], (uint32_t)d->wox); WR32(a[3] + 4, (uint32_t)d->woy); } d->wox = (int32_t)a[1]; d->woy = (int32_t)a[2]; return 1; }
FN(g_OffsetViewportOrgEx) { qdc *d = DCP(w, a[0]); if (!d) return 0; if (a[3]) { WR32(a[3], (uint32_t)d->vox); WR32(a[3] + 4, (uint32_t)d->voy); } d->vox += (int32_t)a[1]; d->voy += (int32_t)a[2]; return 1; }
FN(g_OffsetWindowOrgEx) { qdc *d = DCP(w, a[0]); if (!d) return 0; if (a[3]) { WR32(a[3], (uint32_t)d->wox); WR32(a[3] + 4, (uint32_t)d->woy); } d->wox += (int32_t)a[1]; d->woy += (int32_t)a[2]; return 1; }
FN(g_GetViewportOrgEx) { qdc *d = DCP(w, a[0]); if (!d || !a[1]) return 0; WR32(a[1], (uint32_t)d->vox); WR32(a[1] + 4, (uint32_t)d->voy); return 1; }
FN(g_GetWindowOrgEx) { qdc *d = DCP(w, a[0]); if (!d || !a[1]) return 0; WR32(a[1], (uint32_t)d->wox); WR32(a[1] + 4, (uint32_t)d->woy); return 1; }
FN(g_CreatePatternBrush) {
    qobj *bm = O(w, a[0], GO_BITMAP), *o;
    uint32_t h = gdi_new(w, GO_BRUSH);
    o = O(w, h, GO_BRUSH);
    if (!o) return 0;
    if (bm && bm->bmp.pix && bm->bmp.w > 0 && bm->bmp.h > 0) {
        surf_resize(&o->bmp, bm->bmp.w, bm->bmp.h);
        memcpy(o->bmp.pix, bm->bmp.pix, (size_t)bm->bmp.w * (size_t)bm->bmp.h * 4u);
        o->style = 3;
        o->mono = bm->mono;
        o->color = bm->bmp.pix[0];
    }
    return h;
}
FN(g_SetBrushOrgEx) { qdc *d = DCP(w, a[0]); if (!d) return 0; if (a[3]) { WR32(a[3], (uint32_t)d->brx); WR32(a[3] + 4, (uint32_t)d->bry); } d->brx = (int32_t)a[1]; d->bry = (int32_t)a[2]; return 1; }
FN(g_ExcludeClipRect) {
    qdc *d = DCP(w, a[0]);
    if (!d) return 0;
    if (d->nex < QW_MAXEXCL) {
        int *r = d->ex[d->nex++];
        r[0] = TX(d, (int32_t)a[1]); r[1] = TY(d, (int32_t)a[2]); r[2] = TX(d, (int32_t)a[3]); r[3] = TY(d, (int32_t)a[4]);
    } else qw_log(w, "ExcludeClipRect: more than %d rectangles, ignored", QW_MAXEXCL);
    return 3;                                   /* COMPLEXREGION */
}
/* palettes: surfaces are 32-bit true colour, palettes only need to exist */
/* ---- GDI palettes. 8-bit programs without a DirectDraw palette show through the system
 * palette, which the palette realized last fills, index by index. */
static uint32_t g_sys_pal[256];
static int g_sys_pal_init;
const uint32_t *qw_sys_palette(void)
{
    if (!g_sys_pal_init) {
        int i;
        for (i = 0; i < 256; i++) g_sys_pal[i] = (uint32_t)i * 0x010101u;
        g_sys_pal_init = 1;
    }
    return g_sys_pal;
}
static uint32_t pal_entry(qwin *w, uint32_t p)
{
    return ((uint32_t)x86_rd8(C, p) << 16) | ((uint32_t)x86_rd8(C, p + 1) << 8) | x86_rd8(C, p + 2);
}
uint32_t qw_gdi_CreatePalette(qwin *w, uint32_t *a) {
    uint32_t h = gdi_new(w, GO_PALETTE), n = x86_rd16(C, a[0] + 2), i;
    qobj *o = O(w, h, GO_PALETTE);
    if (!o) return 0;
    if (n > 256) n = 256;
    o->pal = (uint32_t *)calloc(n ? n : 1, 4);
    o->npal = (int)n;
    if (o->pal) for (i = 0; i < n; i++) o->pal[i] = pal_entry(w, a[0] + 4 + i * 4);
    return h;
}
uint32_t qw_gdi_RealizePalette(qwin *w, uint32_t *a) {
    qdc *d = DCP(w, a[0]);
    qobj *o = d && d->pal ? O(w, d->pal, GO_PALETTE) : NULL;
    int i;
    qw_sys_palette();
    /* The count of entries it mapped. Sonic CD treats 0 as an error. */
    if (!o || !o->pal) return 256;
    for (i = 0; i < o->npal; i++) g_sys_pal[i] = o->pal[i];
    g_realized = d->pal;
    return (uint32_t)o->npal;
}
/* (palette, start, count, entries) */
static uint32_t pal_change(qwin *w, uint32_t *a)
{
    qobj *o = O(w, a[0], GO_PALETTE);
    uint32_t i, n = 0;
    if (!o || !o->pal) return 0;
    qw_sys_palette();
    for (i = 0; i < a[2] && a[1] + i < (uint32_t)o->npal; i++, n++) {
        o->pal[a[1] + i] = pal_entry(w, a[3] + i * 4);
        if (g_realized == a[0]) g_sys_pal[a[1] + i] = o->pal[a[1] + i];
    }
    return n;
}
uint32_t qw_gdi_AnimatePalette(qwin *w, uint32_t *a) { return pal_change(w, a) ? 1 : 0; }
uint32_t qw_gdi_SetPaletteEntries(qwin *w, uint32_t *a) { return pal_change(w, a); }
static void pal_write(qwin *w, uint32_t p, uint32_t v)
{
    x86_wr8(C, p, (uint8_t)(v >> 16)); x86_wr8(C, p + 1, (uint8_t)(v >> 8)); x86_wr8(C, p + 2, (uint8_t)v); x86_wr8(C, p + 3, 0);
}
uint32_t qw_gdi_GetPaletteEntries(qwin *w, uint32_t *a) {
    qobj *o = O(w, a[0], GO_PALETTE);
    uint32_t i, n = 0;
    if (!o) return 0;
    if (!a[3]) return (uint32_t)o->npal;
    for (i = 0; i < a[2] && a[1] + i < (uint32_t)o->npal; i++, n++) pal_write(w, a[3] + i * 4, o->pal ? o->pal[a[1] + i] : 0);
    return n;
}
uint32_t qw_gdi_GetSystemPaletteEntries(qwin *w, uint32_t *a) {
    const uint32_t *sys = qw_sys_palette();
    uint32_t i;
    if (!a[3]) return 256;
    for (i = 0; i < a[2] && a[1] + i < 256; i++) pal_write(w, a[3] + i * 4, sys[a[1] + i]);
    return i;
}
FN(g_SelectPalette) { qdc *d = DCP(w, a[0]); uint32_t o; if (!d) return 0; o = d->pal ? d->pal : STOCK(15); d->pal = a[1]; return o; }
/* SaveDC/RestoreDC: drawing state incl. clip; the surface/membmp stay owned by the DC */
FN(g_SaveDC) {
    qdc *d = DCP(w, a[0]), *c;
    if (!d || d->nsaved >= 8) return 0;
    c = (qdc *)malloc(sizeof(qdc));
    if (!c) return 0;
    *c = *d;
    d->saved[d->nsaved++] = c;
    return (uint32_t)d->nsaved;
}
FN(g_RestoreDC) {
    qdc *d = DCP(w, a[0]);
    int want = (int32_t)a[1];
    if (!d || !d->nsaved) return 0;
    if (want < 0) want = d->nsaved + 1 + want;
    if (want < 1 || want > d->nsaved) return 0;
    while (d->nsaved >= want) {
        qdc *c = d->saved[--d->nsaved];
        if (d->nsaved + 1 == want) {
            qsurf *s = d->s; qsurf mb = d->membmp; uint32_t bm = d->bitmap; int n = d->nsaved; qdc *sv[8];
            memcpy(sv, d->saved, sizeof(sv));
            *d = *c;
            d->membmp = mb; d->nsaved = n; memcpy(d->saved, sv, sizeof(sv));
            if (d->bitmap != bm) { d->bitmap = bm; d->s = s; }
        }
        free(c);
    }
    return 1;
}
FN(g_CreateRectRgn) { uint32_t h = gdi_new(w, GO_RGN); qobj *o = O(w, h, GO_RGN); if (o) { o->x = (int32_t)a[0]; o->y = (int32_t)a[1]; o->w = (int32_t)a[2]; o->h = (int32_t)a[3]; } return h; }
/* ExtCreateRegion(xform, size, RGNDATA): the bounding rectangle of the data (rdh.rcBound) */
FN(g_ExtCreateRegion) {
    uint32_t b[4];
    if (!a[2]) return 0;
    b[0] = RD32(a[2] + 16); b[1] = RD32(a[2] + 20); b[2] = RD32(a[2] + 24); b[3] = RD32(a[2] + 28);
    return g_CreateRectRgn(w, b);
}
/* TranslateCharsetInfo(src, CHARSETINFO *, flags): Western, code page 1252 */
FN(g_TranslateCharsetInfo) {
    uint32_t i;
    if (!a[1]) return 0;
    for (i = 0; i < 32; i += 4) WR32(a[1] + i, 0);
    WR32(a[1] + 4, 1252); WR32(a[1] + 8, 1); WR32(a[1] + 24, 1);
    return 1;
}
/* GetRegionData(hrgn, count, RGNDATA *): regions here are single rectangles */
FN(g_GetRegionData) {
    qobj *r = O(w, a[0], GO_RGN);
    uint32_t n, p = a[2];
    if (!r) return 0;
    n = (r->w > r->x && r->h > r->y) ? 1u : 0u;
    if (!p) return 32u + 16u * n;
    if (a[1] < 32u + 16u * n) return 0;
    WR32(p, 32); WR32(p + 4, 1); WR32(p + 8, n); WR32(p + 12, 16u * n);
    WR32(p + 16, (uint32_t)r->x); WR32(p + 20, (uint32_t)r->y); WR32(p + 24, (uint32_t)r->w); WR32(p + 28, (uint32_t)r->h);
    if (n) { WR32(p + 32, (uint32_t)r->x); WR32(p + 36, (uint32_t)r->y); WR32(p + 40, (uint32_t)r->w); WR32(p + 44, (uint32_t)r->h); }
    return 32u + 16u * n;
}
FN(g_SelectClipRgn) {
    qdc *d = DCP(w, a[0]);
    qobj *r = O(w, a[1], GO_RGN);
    if (!d) return 0;
    d->cx0 = d->bx0; d->cy0 = d->by0; d->cx1 = d->bx1; d->cy1 = d->by1; d->nex = 0;
    if (r) clip_to(d, TX(d, r->x), TY(d, r->y), TX(d, r->w), TY(d, r->h));
    return r ? 2 : 1;
}
FN(g_IntersectClipRect) {
    qdc *d = DCP(w, a[0]);
    if (!d) return 0;
    clip_to(d, TX(d, (int32_t)a[1]), TY(d, (int32_t)a[2]), TX(d, (int32_t)a[3]), TY(d, (int32_t)a[4]));
    return 2;
}

/* ---------------------------------------------------------------- user32 drawing helpers */
static void rect_of(qwin *w, uint32_t p, int *r) { r[0] = (int32_t)RD32(p); r[1] = (int32_t)RD32(p + 4); r[2] = (int32_t)RD32(p + 8); r[3] = (int32_t)RD32(p + 12); }
static uint32_t brush_color(qwin *w, uint32_t hbr, int *ok)
{
    qobj *o;
    *ok = 1;
    if (hbr && hbr <= 31) return sys_color((int)hbr - 1);       /* COLOR_xxx + 1 */
    o = O(w, hbr, GO_BRUSH);
    if (!o || o->style == 1) { *ok = 0; return 0; }
    return o->color;
}
FN(u_FillRect) {
    qdc *d = DCP(w, a[0]);
    int r[4], ok;
    uint32_t col = brush_color(w, a[2], &ok);
    if (!d) return 0;
    rect_of(w, a[1], r);
    if (ok) {
        qobj *bo = a[2] > 31 ? O(w, a[2], GO_BRUSH) : NULL;
        if (is_pattern(bo)) fill_brush_abs(d, TX(d, r[0]), TY(d, r[1]), TX(d, r[2]), TY(d, r[3]), bo);
        else gdi_fill(d, r[0], r[1], r[2], r[3], col);
    }
    return 1;
}
/* Regions are single rectangles here: FillRgn fills it with the brush. */
FN(g_FillRgn) {
    qdc *d = DCP(w, a[0]);
    qobj *r = O(w, a[1], GO_RGN);
    int ok;
    uint32_t col = brush_color(w, a[2], &ok);
    if (!d || !r) return 0;
    if (ok) {
        qobj *bo = a[2] > 31 ? O(w, a[2], GO_BRUSH) : NULL;
        if (is_pattern(bo)) fill_brush_abs(d, TX(d, r->x), TY(d, r->y), TX(d, r->w), TY(d, r->h), bo);
        else gdi_fill(d, r->x, r->y, r->w, r->h, col);
    }
    return 1;
}
FN(g_CreateRectRgnIndirect) {
    uint32_t b[4];
    b[0] = RD32(a[0]); b[1] = RD32(a[0] + 4); b[2] = RD32(a[0] + 8); b[3] = RD32(a[0] + 12);
    return g_CreateRectRgn(w, b);
}
FN(u_FrameRect) {
    qdc *d = DCP(w, a[0]);
    int r[4], ok;
    uint32_t col = brush_color(w, a[2], &ok);
    if (!d || !ok) return 0;
    rect_of(w, a[1], r);
    hline(d, r[0], r[2], r[1], col); hline(d, r[0], r[2], r[3] - 1, col); vline(d, r[0], r[1], r[3], col); vline(d, r[2] - 1, r[1], r[3], col);
    return 1;
}
FN(u_InvertRect) {
    qdc *d = DCP(w, a[0]);
    int r[4], x, y;
    if (!d) return 0;
    rect_of(w, a[1], r);
    for (y = TY(d, r[1]); y < TY(d, r[3]); y++)
        for (x = TX(d, r[0]); x < TX(d, r[2]); x++)
            if (x >= d->cx0 && y >= d->cy0 && x < d->cx1 && y < d->cy1) d->s->pix[(size_t)y * (size_t)d->s->w + (size_t)x] ^= 0xFFFFFF;
    return 1;
}
FN(u_DrawFocusRect) {
    qdc *d = DCP(w, a[0]);
    int r[4], x, y;
    if (!d) return 0;
    rect_of(w, a[1], r);
    for (x = r[0]; x < r[2]; x += 2) { px(d, TX(d, x), TY(d, r[1]), 0); px(d, TX(d, x), TY(d, r[3] - 1), 0); }
    for (y = r[1]; y < r[3]; y += 2) { px(d, TX(d, r[0]), TY(d, y), 0); px(d, TX(d, r[2] - 1), TY(d, y), 0); }
    return 1;
}
FN(u_DrawEdge) {
    qdc *d = DCP(w, a[0]);
    int r[4];
    uint32_t edge = a[2];
    if (!d) return 0;
    rect_of(w, a[1], r);
    if (edge & 0x0A) gdi_frame3d(d, r[0], r[1], r[2], r[3], 1, (edge & 0x0F) == 0x0A);       /* sunken */
    else gdi_frame3d(d, r[0], r[1], r[2], r[3], 0, (edge & 0x0F) == 0x05);
    if (a[3] & 0x2000) { r[0] += 2; r[1] += 2; r[2] -= 2; r[3] -= 2; x86_wr32(C, a[1], (uint32_t)r[0]); x86_wr32(C, a[1] + 4, (uint32_t)r[1]); x86_wr32(C, a[1] + 8, (uint32_t)r[2]); x86_wr32(C, a[1] + 12, (uint32_t)r[3]); }
    return 1;
}
FN(u_DrawFrameControl) {
    qdc *d = DCP(w, a[0]);
    int r[4];
    if (!d) return 0;
    rect_of(w, a[1], r);
    if (a[2] == 4 && (a[3] & 0x1F) == 0x10) {     /* DFC_BUTTON / DFCS_BUTTONPUSH */
        gdi_fill(d, r[0], r[1], r[2], r[3], sys_color(15));
        gdi_frame3d(d, r[0], r[1], r[2], r[3], (a[3] & 0x200) != 0, 1);
        return 1;
    }
    gdi_fill(d, r[0], r[1], r[2], r[3], sys_color(15));
    gdi_frame3d(d, r[0], r[1], r[2], r[3], (a[3] & 0x200) != 0, 1);
    return 1;
}
FN(u_DrawStateW) {
    qdc *d = DCP(w, a[0]);
    uint32_t flags = a[9];
    wchar16 t[512];
    int n;
    if (!d) return 0;
    if ((flags & 0xF) != 1 && (flags & 0xF) != 2) return 1;     /* DST_TEXT / DST_PREFIXTEXT */
    n = a[4] ? (int)a[4] : qw_rd_wstr(w, a[3], t, 512);
    if (a[4]) { int i; for (i = 0; i < n && i < 511; i++) t[i] = x86_rd16(C, a[3] + (uint32_t)i * 2); t[n < 511 ? n : 511] = 0; }
    if (flags & 0x20) {                                         /* DSS_DISABLED: embossed */
        gdi_text(d, (int32_t)a[5] + 1, (int32_t)a[6] + 1, t, n, 0xFFFFFF);
        gdi_text(d, (int32_t)a[5], (int32_t)a[6], t, n, 0x808080);
    } else {
        int rc[4];
        rc[0] = (int32_t)a[5]; rc[1] = (int32_t)a[6]; rc[2] = rc[0] + 4000; rc[3] = rc[1] + 400;
        {
            int bk = d->bkmode; d->bkmode = 1;
            gdi_drawtext(d, t, n, rc, (flags & 0xF) == 2 ? 0x20 : 0x820);
            d->bkmode = bk;
        }
    }
    return 1;
}
FN(u_DrawTextW) {
    qdc *d = DCP(w, a[0]);
    wchar16 t[1024];
    int n = (int32_t)a[2], r[4], h;
    if (!d) return 0;
    if (n < 0) n = qw_rd_wstr(w, a[1], t, 1024);
    else { int i; if (n > 1023) n = 1023; for (i = 0; i < n; i++) t[i] = x86_rd16(C, a[1] + (uint32_t)i * 2); }
    if (a[4] & 0x40) {                       /* DT_EXPANDTABS: tab stops every 8 columns */
        wchar16 e[1024];
        int i, k = 0, col = 0;
        for (i = 0; i < n && k < 1023; i++) {
            if (t[i] == '\t') { do e[k++] = ' '; while (++col % 8 && k < 1023); }
            else { e[k++] = t[i]; col = (t[i] == '\n' || t[i] == '\r') ? 0 : col + 1; }
        }
        memcpy(t, e, (size_t)k * sizeof(wchar16));
        n = k;
    }
    rect_of(w, a[3], r);
    h = gdi_drawtext(d, t, n, r, a[4]);
    if (a[4] & 0x400) { WR32(a[3] + 8, (uint32_t)r[2]); WR32(a[3] + 12, (uint32_t)r[3]); }
    return (uint32_t)h;
}
FN(u_GetSysColor) { UNUSED; return cr_of(sys_color((int)a[0])); }
FN(u_GetSysColorBrush) { UNUSED; return syscolor_brush((int)a[0]); }
FN(u_DrawIcon) { UNUSED; return 1; }
FN(u_DrawIconEx) { UNUSED; return 1; }

#define G(n, f, c) { "gdi32", n, c, f }
#define U(n, f, c) { "user32", n, c, f }
const qhle qw_gdi32[] = {
    G("GetStockObject", g_GetStockObject, 1), G("SetBkMode", g_SetBkMode, 2), G("SetTextColor", g_SetTextColor, 2),
    G("SetBkColor", g_SetBkColor, 2), G("GetTextColor", g_GetTextColor, 1), G("GetBkColor", g_GetBkColor, 1),
    G("SetTextAlign", g_SetTextAlign, 2), G("SetROP2", g_SetROP2, 2), G("GetROP2", g_GetROP2, 1),
    G("GetGlyphOutlineW", g_GetGlyphOutlineW, 7), G("GetGlyphOutlineA", g_GetGlyphOutlineA, 7), G("GetCharABCWidthsW", g_GetCharABCWidthsW, 4), G("GetCharABCWidthsA", g_GetCharABCWidthsW, 4), G("GetCharABCWidthsI", g_GetCharABCWidthsI, 5), G("GetCharWidthI", g_GetCharWidthI, 5),
    G("GetCharWidth32W", g_GetCharWidth32W, 4), G("GetCharWidth32A", g_GetCharWidth32W, 4), G("GetCharWidthW", g_GetCharWidth32W, 4),
    G("GetGlyphIndicesW", g_GetGlyphIndicesW, 5), G("GetGlyphIndicesA", g_GetGlyphIndicesA, 5), G("GetCharacterPlacementW", g_GetCharacterPlacementW, 6), G("GetCharacterPlacementA", g_GetCharacterPlacementA, 6), G("GetFontUnicodeRanges", g_GetFontUnicodeRanges, 2),
    G("GetTextExtentPoint32W", g_GetTextExtentPoint32W, 4), G("GetTextExtentPointW", g_GetTextExtentPoint32W, 4), G("GetTextExtentExPointW", g_GetTextExtentExPointW, 7), G("StretchDIBits", g_StretchDIBits, 13), G("SetDIBitsToDevice", g_SetDIBitsToDevice, 12), G("SetDIBits", g_SetDIBits, 7),
    G("GetTextMetricsW", g_GetTextMetricsW, 2), G("GetObjectType", g_GetObjectType, 1), G("GetTextFaceA", g_GetTextFaceA, 3), G("GetTextFaceW", g_GetTextFaceW, 3), G("GdiGetCharDimensions", g_GdiGetCharDimensions, 3), G("TextOutW", g_TextOutW, 5), G("ExtTextOutW", g_ExtTextOutW, 8),
    G("EnumFontFamiliesExW", g_EnumFontFamiliesExW, 5), G("EnumFontFamiliesExA", g_EnumFontFamiliesExA, 5),
    G("EnumFontFamiliesW", g_EnumFontFamiliesW, 4), G("EnumFontFamiliesA", g_EnumFontFamiliesA, 4),
    G("CreateCompatibleDC", g_CreateCompatibleDC, 1), G("DeleteDC", g_DeleteDC, 1),
    G("CreateCompatibleBitmap", g_CreateCompatibleBitmap, 3), G("CreateBitmap", g_CreateBitmap, 5),
    G("CreatePen", g_CreatePen, 3), G("CreatePenIndirect", g_CreatePenIndirect, 1), G("CreateSolidBrush", g_CreateSolidBrush, 1), G("CreateBrushIndirect", g_CreateBrushIndirect, 1),
    G("CreateFontW", g_CreateFontW, 14), G("CreateFontIndirectW", g_CreateFontIndirectW, 1),
    G("GetBitmapBits", g_GetBitmapBits, 3),
    G("SelectObject", g_SelectObject, 2), G("DeleteObject", g_DeleteObject, 1), G("GetObjectW", g_GetObjectW, 3),
    G("CreateDIBitmap", g_CreateDIBitmap, 6), G("CreateDCA", g_CreateDCA, 4),
    G("BitBlt", g_BitBlt, 9), G("StretchBlt", g_StretchBlt, 11), G("MaskBlt", g_MaskBlt, 12), G("PatBlt", g_PatBlt, 6),
    G("SetPixel", g_SetPixel, 4), G("SetPixelV", g_SetPixel, 4), G("GetPixel", g_GetPixel, 3),
    G("MoveToEx", g_MoveToEx, 4), G("LineTo", g_LineTo, 3), G("Rectangle", g_Rectangle, 5), G("Ellipse", g_Ellipse, 5), G("RoundRect", g_RoundRect, 7),
    G("Polygon", g_Polygon, 3), G("Polyline", g_Polyline, 3), G("GetDeviceCaps", g_GetDeviceCaps, 2), G("SetViewportOrgEx", g_SetViewportOrgEx, 4), G("SetWindowOrgEx", g_SetWindowOrgEx, 4), G("OffsetViewportOrgEx", g_OffsetViewportOrgEx, 4), G("OffsetWindowOrgEx", g_OffsetWindowOrgEx, 4), G("GetViewportOrgEx", g_GetViewportOrgEx, 2), G("GetWindowOrgEx", g_GetWindowOrgEx, 2),
    G("SaveDC", g_SaveDC, 1), G("RestoreDC", g_RestoreDC, 2), G("CreateRectRgn", g_CreateRectRgn, 4), G("ExtCreateRegion", g_ExtCreateRegion, 3), G("TranslateCharsetInfo", g_TranslateCharsetInfo, 3), G("GetRegionData", g_GetRegionData, 3), G("CreateRectRgnIndirect", g_CreateRectRgnIndirect, 1), G("FillRgn", g_FillRgn, 3),
    G("SelectClipRgn", g_SelectClipRgn, 2), G("GetCurrentObject", g_GetCurrentObject, 2), G("ExtSelectClipRgn", g_ExtSelectClipRgn, 3), G("IntersectClipRect", g_IntersectClipRect, 5),
    G("CreatePatternBrush", g_CreatePatternBrush, 1), G("CreateDIBPatternBrush", g_CreateDIBPatternBrush, 2), G("CreateDIBPatternBrushPt", g_CreateDIBPatternBrush, 2), G("SetBrushOrgEx", g_SetBrushOrgEx, 4), G("ExcludeClipRect", g_ExcludeClipRect, 5),
    G("CreatePalette", qw_gdi_CreatePalette, 1), G("SelectPalette", g_SelectPalette, 3), G("RealizePalette", qw_gdi_RealizePalette, 1),
    U("FillRect", u_FillRect, 3), U("FrameRect", u_FrameRect, 3), U("InvertRect", u_InvertRect, 2), U("DrawFocusRect", u_DrawFocusRect, 2),
    U("DrawEdge", u_DrawEdge, 4), U("DrawFrameControl", u_DrawFrameControl, 4), U("DrawStateW", u_DrawStateW, 10),
    U("DrawTextW", u_DrawTextW, 5), U("GetSysColor", u_GetSysColor, 1), U("GetSysColorBrush", u_GetSysColorBrush, 1),
    U("DrawIcon", u_DrawIcon, 4), U("DrawIconEx", u_DrawIconEx, 9),
    { NULL, NULL, 0, NULL }
};
