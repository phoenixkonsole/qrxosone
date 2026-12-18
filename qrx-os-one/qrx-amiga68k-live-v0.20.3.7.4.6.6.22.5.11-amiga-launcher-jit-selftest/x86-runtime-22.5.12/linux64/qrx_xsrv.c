/* QRX OS One - qrx-x64: an in-process X server for Linux desktop programs (GTK, Chromium/CEF, Spotify).
 *
 * Where linux/qrx_x11.c (qrx-i386) is a deliberately small, strict subset, this one aims at what
 * toolkit programs send: one server for all connections of the process (Chromium, GTK and ANGLE open
 * several and share windows), a window tree with properties, selections and per-client event masks,
 * pixmaps, GCs with the drawing requests of software rendering, PutImage/GetImage/CopyArea, colormaps,
 * cursors and fonts as handles, keyboard and modifier maps, and the BIG-REQUESTS extension. Other
 * extensions (RENDER, MIT-SHM, XKB, XInput, RANDR, ...) are reported missing, which toolkits handle.
 * Not here: text drawn with core fonts (toolkits draw text themselves), window managers.
 *
 * Output: on QRX OS One 64 (AROS) each mapped top-level window is an Intuition window on the public
 * screen (QRXDesktop), mouse and keys come back as X events. On other hosts the screen can be written
 * as a PPM: QRX_XSRV_SNAP=file.ppm (at most once a second, when something changed).
 * Wire integers are decoded explicitly (the server also runs on big-endian m68k64); clients are
 * little endian (x86-64 programs). */
#include "qrx_xsrv.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#define XS_MAXCLIENT 64
#define XS_RES 32768
#define XS_ROOT 0x2Bu
#define XS_CMAP 0x20u
#define XS_VIS24 0x21u
#define XS_VIS32 0x22u
#define XS_LIMIT (64u << 20)

/* ---- objects */
typedef struct prop { uint32_t atom, type; int format; uint32_t n; uint8_t *data; struct prop *next; } prop;
typedef struct { int client; uint32_t mask; } evsel;
typedef struct win {
    uint32_t id;
    struct win *parent, *child, *next;                      /* child: bottom-most; next: the one above */
    int x, y, w, h, bw, mapped, override, inputonly, depth, owner;
    uint32_t bg, cmap; int bg_none;
    uint32_t *px;
    evsel sel[16]; int nsel;
    prop *props;
    void *native;
    int dirty;
} win;
typedef struct { uint32_t id; int w, h, depth; uint32_t *px; } pixmap;
typedef struct { int16_t x, y; uint16_t w, h; } rect16;
typedef struct {
    uint32_t id; int func; uint32_t pm, fg, bg; int lw, fs, subw, gexp;
    uint32_t tile, stipple; int tsx, tsy, cx, cy;
    rect16 *clip; int nclip, clipon;
} xgc;
enum { R_FREE, R_WIN, R_PIX, R_GC, R_FONT, R_CURSOR, R_CMAP, R_OTHER };
typedef struct { uint32_t id; int type, owner; void *p; } res;
static res g_res[XS_RES];

struct qxs {
    int idx, setup, bigreq, closing;
    uint8_t *in, *out;
    size_t ni, no, ci, co;
    uint16_t seq;
};
static qxs *g_cl[XS_MAXCLIENT];
static int g_init, g_sw = 1024, g_sh = 768, g_dirty;
static win g_root;
static uint32_t g_focus = 1;                                 /* PointerRoot */
static struct { uint32_t sel, owner_win, time; int owner; } g_sels[64]; static int g_nsel;
static char *g_atoms[4096]; static int g_natoms;
static const char *g_predef[] = { NULL, "PRIMARY", "SECONDARY", "ARC", "ATOM", "BITMAP", "CARDINAL", "COLORMAP", "CURSOR",
    "CUT_BUFFER0", "CUT_BUFFER1", "CUT_BUFFER2", "CUT_BUFFER3", "CUT_BUFFER4", "CUT_BUFFER5", "CUT_BUFFER6", "CUT_BUFFER7",
    "DRAWABLE", "FONT", "INTEGER", "PIXMAP", "POINT", "RECTANGLE", "RESOURCE_MANAGER", "RGB_COLOR_MAP", "RGB_BEST_MAP",
    "RGB_BLUE_MAP", "RGB_DEFAULT_MAP", "RGB_GRAY_MAP", "RGB_GREEN_MAP", "RGB_RED_MAP", "STRING", "VISUALID", "WINDOW",
    "WM_COMMAND", "WM_HINTS", "WM_CLIENT_MACHINE", "WM_ICON_NAME", "WM_ICON_SIZE", "WM_NAME", "WM_NORMAL_HINTS",
    "WM_SIZE_HINTS", "WM_ZOOM_HINTS", "MIN_SPACE", "NORM_SPACE", "MAX_SPACE", "END_SPACE", "SUPERSCRIPT_X",
    "SUPERSCRIPT_Y", "SUBSCRIPT_X", "SUBSCRIPT_Y", "UNDERLINE_POSITION", "UNDERLINE_THICKNESS", "STRIKEOUT_ASCENT",
    "STRIKEOUT_DESCENT", "ITALIC_ANGLE", "X_HEIGHT", "QUAD_WIDTH", "WEIGHT", "POINT_SIZE", "RESOLUTION", "COPYRIGHT",
    "NOTICE", "FONT_NAME", "FAMILY_NAME", "FULL_NAME", "CAP_HEIGHT", "WM_CLASS", "WM_TRANSIENT_FOR" };
#define NPREDEF 68

static uint32_t now_ms(void)
{
    static struct timespec t0; struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    if (!t0.tv_sec && !t0.tv_nsec) t0 = t;
    return (uint32_t)((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000);
}

/* ---- the wire (little endian) */
static uint16_t r16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t r32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void w16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void w32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static int grow(uint8_t **b, size_t *cap, size_t need)
{
    if (need <= *cap) return 1;
    {   size_t n = *cap ? *cap * 2 : 65536; uint8_t *nb;
        while (n < need) n *= 2;
        if (n > XS_LIMIT || !(nb = (uint8_t *)realloc(*b, n))) return 0;
        *b = nb; *cap = n; }
    return 1;
}
static void out(qxs *c, const void *p, size_t n)
{
    if (!c || c->closing || !grow(&c->out, &c->co, c->no + n)) return;
    memcpy(c->out + c->no, p, n); c->no += n;
}
static void reply(qxs *c, uint8_t *b, size_t n)            /* b: at least 32 bytes, n a multiple of 4 */
{
    b[0] = 1; w16(b + 2, c->seq); w32(b + 4, (uint32_t)(n > 32 ? (n - 32) / 4 : 0));
    out(c, b, n < 32 ? 32 : n);
}
static void xerror(qxs *c, int code, uint32_t val, int major, int minor)
{
    uint8_t e[32] = { 0 };
    e[1] = (uint8_t)code; w16(e + 2, c->seq); w32(e + 4, val); w16(e + 8, (uint32_t)minor); e[10] = (uint8_t)major;
    out(c, e, 32);
}
static void event_to(qxs *c, uint8_t *ev)
{
    if (!c) return;
    w16(ev + 2, c->seq);
    out(c, ev, 32);
}

/* ---- resources */
static res *res_find(uint32_t id)
{
    unsigned h = (id * 2654435761u) % XS_RES, k;
    for (k = 0; k < XS_RES; k++, h = (h + 1) % XS_RES) {
        if (g_res[h].type == R_FREE && !g_res[h].id) return NULL;
        if (g_res[h].id == id && g_res[h].type != R_FREE) return &g_res[h];
    }
    return NULL;
}
static int res_add(uint32_t id, int type, int owner, void *p)
{
    unsigned h = (id * 2654435761u) % XS_RES, k;
    if (res_find(id)) return 0;
    for (k = 0; k < XS_RES; k++, h = (h + 1) % XS_RES)
        if (g_res[h].type == R_FREE) { g_res[h].id = id; g_res[h].type = type; g_res[h].owner = owner; g_res[h].p = p; return 1; }
    return 0;
}
static void res_del(uint32_t id) { res *r = res_find(id); if (r) { r->type = R_FREE; r->p = NULL; } }   /* id kept: probing goes on */
static win *win_of(uint32_t id) { res *r; if (id == XS_ROOT) return &g_root; r = res_find(id); return r && r->type == R_WIN ? (win *)r->p : NULL; }
static pixmap *pix_of(uint32_t id) { res *r = res_find(id); return r && r->type == R_PIX ? (pixmap *)r->p : NULL; }
static xgc *gc_of(uint32_t id) { res *r = res_find(id); return r && r->type == R_GC ? (xgc *)r->p : NULL; }

/* ---- atoms */
static uint32_t atom_intern(const char *s, int only_if_exists)
{
    int i;
    for (i = 1; i <= NPREDEF; i++) if (!strcmp(g_predef[i], s)) return (uint32_t)i;
    for (i = 0; i < g_natoms; i++) if (!strcmp(g_atoms[i], s)) return (uint32_t)(NPREDEF + 1 + i);
    if (only_if_exists || g_natoms >= 4096) return 0;
    g_atoms[g_natoms] = strdup(s);
    return (uint32_t)(NPREDEF + 1 + g_natoms++);
}
static const char *atom_name(uint32_t a)
{
    if (a >= 1 && a <= NPREDEF) return g_predef[a];
    if (a > NPREDEF && a - NPREDEF - 1 < (uint32_t)g_natoms) return g_atoms[a - NPREDEF - 1];
    return NULL;
}

/* ---- events to the clients that asked for them on a window */
static void deliver(win *w, uint32_t mask, uint8_t *ev)
{
    int i;
    for (i = 0; i < w->nsel; i++) if (w->sel[i].mask & mask) { uint8_t e[32]; memcpy(e, ev, 32); event_to(g_cl[w->sel[i].client], e); }
}
static void structure_event(win *w, uint8_t *ev)            /* StructureNotify on it, SubstructureNotify on its parent */
{
    deliver(w, 1u << 17, ev);
    if (w->parent) { uint8_t e[32]; memcpy(e, ev, 32); w32(e + 4, w->parent->id); deliver(w->parent, 1u << 19, e); }
}
static void expose(win *w)
{
    uint8_t e[32] = { 12 };
    if (w->inputonly) return;
    w32(e + 4, w->id); w16(e + 12, (uint32_t)w->w); w16(e + 14, (uint32_t)w->h);
    deliver(w, 1u << 15, e);
}
static int viewable(win *w) { for (; w && w != &g_root; w = w->parent) if (!w->mapped) return 0; return 1; }
static win *toplevel(win *w) { while (w && w->parent && w->parent != &g_root) w = w->parent; return w && w != &g_root ? w : NULL; }
static void touch(win *w) { win *t = toplevel(w); if (t) t->dirty = 1; g_dirty = 1; }

/* ---- drawables and pixels */
typedef struct { uint32_t *px; int w, h, depth; win *win; } drawable;
static int drawable_of(uint32_t id, drawable *d)
{
    win *w = win_of(id); pixmap *p;
    if (w) { if (w == &g_root) { d->px = NULL; d->w = g_sw; d->h = g_sh; d->depth = 24; d->win = w; return 1; }
             d->px = w->px; d->w = w->w; d->h = w->h; d->depth = w->depth; d->win = w; return w->px != NULL; }
    if ((p = pix_of(id))) { d->px = p->px; d->w = p->w; d->h = p->h; d->depth = p->depth; d->win = NULL; return 1; }
    return 0;
}
static uint32_t rop(int f, uint32_t s, uint32_t d)
{
    switch (f) {
    case 0: return 0; case 1: return s & d; case 2: return s & ~d; case 3: return s; case 4: return ~s & d; case 5: return d;
    case 6: return s ^ d; case 7: return s | d; case 8: return ~(s | d); case 9: return ~s ^ d; case 10: return ~d;
    case 11: return s | ~d; case 12: return ~s; case 13: return ~s | d; case 14: return ~(s & d); default: return ~0u;
    }
}
static uint32_t depth_mask(int depth) { return depth >= 32 ? 0xFFFFFFFFu : depth == 24 ? 0xFFFFFFu : depth == 1 ? 1u : (1u << depth) - 1; }
static int clipped(const xgc *g, int x, int y)
{
    int i;
    if (!g || !g->clipon) return 0;
    for (i = 0; i < g->nclip; i++) {
        int rx = g->clip[i].x + g->cx, ry = g->clip[i].y + g->cy;
        if (x >= rx && y >= ry && x < rx + g->clip[i].w && y < ry + g->clip[i].h) return 0;
    }
    return 1;
}
static uint32_t fill_src(const xgc *g, int x, int y, uint32_t col)
{
    if (g && g->fs == 1 && g->tile) {                        /* FillTiled */
        pixmap *t = pix_of(g->tile);
        if (t && t->w && t->h) { int tx = ((x - g->tsx) % t->w + t->w) % t->w, ty = ((y - g->tsy) % t->h + t->h) % t->h; return t->px[ty * t->w + tx]; }
    }
    return col;
}
static int stipple_skip(const xgc *g, int x, int y, uint32_t *col)
{
    pixmap *s;
    if (!g || (g->fs != 2 && g->fs != 3) || !(s = pix_of(g->stipple)) || !s->w || !s->h) return 0;
    {   int tx = ((x - g->tsx) % s->w + s->w) % s->w, ty = ((y - g->tsy) % s->h + s->h) % s->h;
        if (s->px[ty * s->w + tx] & 1) return 0;
        if (g->fs == 3) { *col = g->bg; return 0; }
        return 1; }
}
static void plot(drawable *d, const xgc *g, int x, int y, uint32_t col)
{
    uint32_t *p, m;
    if (x < 0 || y < 0 || x >= d->w || y >= d->h || !d->px || clipped(g, x, y)) return;
    if (stipple_skip(g, x, y, &col)) return;
    col = fill_src(g, x, y, col);
    p = &d->px[y * d->w + x]; m = depth_mask(d->depth) & (g ? g->pm : ~0u);
    if (!g || g->func == 3) *p = (*p & ~m) | (col & m);
    else *p = (*p & ~m) | (rop(g->func, col, *p) & m);
}
static void fill_rect(drawable *d, const xgc *g, int x, int y, int w, int h, uint32_t col)
{
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y, x1 = x + w > d->w ? d->w : x + w, y1 = y + h > d->h ? d->h : y + h, i, j;
    if (!d->px || x0 >= x1 || y0 >= y1) return;
    if (g && g->func == 3 && !g->clipon && g->fs == 0 && (g->pm & depth_mask(d->depth)) == depth_mask(d->depth)) {   /* the common case */
        uint32_t v = col & depth_mask(d->depth);
        for (j = y0; j < y1; j++) { uint32_t *r = d->px + (size_t)j * d->w; for (i = x0; i < x1; i++) r[i] = v; }
        return;
    }
    for (j = y0; j < y1; j++) for (i = x0; i < x1; i++) plot(d, g, i, j, col);
}
static void line(drawable *d, const xgc *g, int x0, int y0, int x1, int y1)
{
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy, e2, k;
    int lw = g && g->lw > 1 ? g->lw : 1;
    for (k = 0; k < 1 << 20; k++) {
        if (lw == 1) plot(d, g, x0, y0, g ? g->fg : 0);
        else fill_rect(d, g, x0 - lw / 2, y0 - lw / 2, lw, lw, g ? g->fg : 0);
        if (x0 == x1 && y0 == y1) break;
        e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}
static void fill_poly(drawable *d, const xgc *g, const int *xs, const int *ys, int n)
{
    int miny = 1 << 30, maxy = -(1 << 30), i, y;
    if (n < 3) return;
    for (i = 0; i < n; i++) { if (ys[i] < miny) miny = ys[i]; if (ys[i] > maxy) maxy = ys[i]; }
    if (miny < 0) miny = 0;
    if (maxy >= d->h) maxy = d->h - 1;
    for (y = miny; y <= maxy; y++) {
        int nx = 0, xsx[256], a, b2, t;
        for (i = 0; i < n && nx < 256; i++) {
            int j = (i + 1) % n, y0 = ys[i], y1 = ys[j];
            if ((y0 <= y && y1 > y) || (y1 <= y && y0 > y)) xsx[nx++] = xs[i] + (int)((double)(y - y0) * (xs[j] - xs[i]) / (y1 - y0));
        }
        for (a = 0; a < nx; a++) for (b2 = a + 1; b2 < nx; b2++) if (xsx[b2] < xsx[a]) { t = xsx[a]; xsx[a] = xsx[b2]; xsx[b2] = t; }
        for (a = 0; a + 1 < nx; a += 2) fill_rect(d, g, xsx[a], y, xsx[a + 1] - xsx[a], 1, g->fg);
    }
}
static void arc(drawable *d, const xgc *g, int x, int y, int w, int h, int a1, int a2, int fill)
{
    int n = 48, i, xs[52], ys[52], k = 0;
    double cx = x + w / 2.0, cy = y + h / 2.0;
    if (w <= 0 || h <= 0) return;
    if (fill && a2 % (360 * 64) != 0) { xs[k] = (int)cx; ys[k] = (int)cy; k++; }
    for (i = 0; i <= n; i++) {
        double t = (a1 + (double)a2 * i / n) / 64.0 * M_PI / 180.0;
        xs[k] = (int)(cx + cos(t) * w / 2.0); ys[k] = (int)(cy - sin(t) * h / 2.0); k++;
    }
    if (fill) fill_poly(d, g, xs, ys, k);
    else for (i = 0; i + 1 < k; i++) line(d, g, xs[i], ys[i], xs[i + 1], ys[i + 1]);
}

/* ---- windows */
static void sel_set(win *w, int client, uint32_t mask)
{
    int i;
    for (i = 0; i < w->nsel; i++) if (w->sel[i].client == client) { if (mask) w->sel[i].mask = mask; else w->sel[i] = w->sel[--w->nsel]; return; }
    if (mask && w->nsel < 16) { w->sel[w->nsel].client = client; w->sel[w->nsel].mask = mask; w->nsel++; }
}
static void native_open(win *w);
static void native_close(win *w);
static void native_title(win *w);
static int win_attrs(qxs *c, win *w, uint32_t mask, const uint8_t *p, const uint8_t *end)
{
    int i;
    for (i = 0; i < 15; i++) if (mask & (1u << i)) {
        uint32_t v;
        if (p + 4 > end) return 0;
        v = r32(p); p += 4;
        switch (i) {
        case 0: w->bg_none = v == 0; break;                      /* background-pixmap: None (or ParentRelative/a pixmap: treated alike) */
        case 1: w->bg = v; w->bg_none = 0; break;
        case 9: w->override = v != 0; break;
        case 11: sel_set(w, c->idx, v); break;
        case 13: w->cmap = v; break;
        default: break;
        }
    }
    return 1;
}
static void win_unlink(win *w)
{
    win **pp;
    if (!w->parent) return;
    for (pp = &w->parent->child; *pp; pp = &(*pp)->next) if (*pp == w) { *pp = w->next; break; }
    w->next = NULL;
}
static void win_link_top(win *w, win *parent)
{
    win **pp = &parent->child;
    while (*pp) pp = &(*pp)->next;
    *pp = w; w->next = NULL; w->parent = parent;
}
static void win_destroy(win *w, int notify)
{
    while (w->child) win_destroy(w->child, notify);
    if (notify) { uint8_t e[32] = { 17 }; w32(e + 4, w->id); w32(e + 8, w->id); structure_event(w, e); }
    native_close(w);
    win_unlink(w);
    while (w->props) { prop *n = w->props->next; free(w->props->data); free(w->props); w->props = n; }
    {   int i; for (i = 0; i < g_nsel; i++) if (g_sels[i].owner_win == w->id) g_sels[i].owner_win = 0; }
    if (g_focus == w->id) g_focus = 1;
    res_del(w->id);
    free(w->px); free(w);
    g_dirty = 1;
}
static void win_resize(win *w, int nw, int nh)
{
    uint32_t *np;
    int y, cw, ch;
    if (nw < 1) nw = 1;
    if (nh < 1) nh = 1;
    if (nw == w->w && nh == w->h) return;
    if (w->inputonly) { w->w = nw; w->h = nh; return; }
    np = (uint32_t *)calloc((size_t)nw * nh, 4);
    if (!np) return;
    if (!w->bg_none) { size_t i; for (i = 0; i < (size_t)nw * nh; i++) np[i] = w->bg; }
    cw = nw < w->w ? nw : w->w; ch = nh < w->h ? nh : w->h;
    for (y = 0; y < ch && w->px; y++) memcpy(np + (size_t)y * nw, w->px + (size_t)y * w->w, (size_t)cw * 4);
    free(w->px); w->px = np; w->w = nw; w->h = nh;
    if (w->native) { native_close(w); if (viewable(w) && w->parent == &g_root) native_open(w); }
}
static void map_win(win *w)
{
    uint8_t e[32] = { 19 };
    win *c2;
    if (w->mapped) return;
    w->mapped = 1;
    w32(e + 4, w->id); w32(e + 8, w->id); e[12] = (uint8_t)w->override;
    structure_event(w, e);
    if (viewable(w)) {
        if (w->parent == &g_root) native_open(w);
        expose(w);
        for (c2 = w->child; c2; c2 = c2->next) if (c2->mapped) expose(c2);
    }
    touch(w);
}
static void unmap_win(win *w)
{
    uint8_t e[32] = { 18 };
    if (!w->mapped) return;
    w->mapped = 0;
    w32(e + 4, w->id); w32(e + 8, w->id);
    structure_event(w, e);
    if (w->parent == &g_root) native_close(w);
    touch(w->parent ? w->parent : w);
    g_dirty = 1;
}
static void configure_notify(win *w)
{
    uint8_t e[32] = { 22 };
    w32(e + 4, w->id); w32(e + 8, w->id); w32(e + 12, 0);
    w16(e + 16, (uint32_t)w->x); w16(e + 18, (uint32_t)w->y); w16(e + 20, (uint32_t)w->w); w16(e + 22, (uint32_t)w->h);
    w16(e + 24, (uint32_t)w->bw); e[26] = (uint8_t)w->override;
    structure_event(w, e);
}
static void abs_pos(win *w, int *x, int *y) { *x = 0; *y = 0; for (; w && w != &g_root; w = w->parent) { *x += w->x + (w->parent && w->parent != &g_root ? w->parent->bw : 0); *y += w->y; } }

/* ---- properties */
static prop *prop_find(win *w, uint32_t atom) { prop *p; for (p = w->props; p; p = p->next) if (p->atom == atom) return p; return NULL; }
static void prop_notify(win *w, uint32_t atom, int deleted)
{
    uint8_t e[32] = { 28 };
    w32(e + 4, w->id); w32(e + 8, atom); w32(e + 12, now_ms()); e[16] = (uint8_t)deleted;
    deliver(w, 1u << 22, e);
}

/* ---- keyboard: an evdev-style US layout, keycodes 8..255, two keysyms each */
static void keysyms(int kc, uint32_t *a, uint32_t *b)
{
    static const char row1[] = "1234567890-=", row1s[] = "!@#$%^&*()_+", row2[] = "qwertyuiop[]", row3[] = "asdfghjkl;'`", row4[] = "zxcvbnm,./";
    static const char row2s[] = "QWERTYUIOP{}", row3s[] = "ASDFGHJKL:\"~", row4s[] = "ZXCVBNM<>?";
    *a = *b = 0;
    if (kc >= 10 && kc <= 21) { *a = (uint8_t)row1[kc - 10]; *b = (uint8_t)row1s[kc - 10]; return; }
    if (kc >= 24 && kc <= 35) { *a = (uint8_t)row2[kc - 24]; *b = (uint8_t)row2s[kc - 24]; return; }
    if (kc >= 38 && kc <= 49) { *a = (uint8_t)row3[kc - 38]; *b = (uint8_t)row3s[kc - 38]; return; }
    if (kc >= 52 && kc <= 61) { *a = (uint8_t)row4[kc - 52]; *b = (uint8_t)row4s[kc - 52]; return; }
    switch (kc) {
    case 9: *a = 0xff1b; break; case 22: *a = 0xff08; break; case 23: *a = 0xff09; *b = 0xfe20; break; case 36: *a = 0xff0d; break;
    case 37: *a = 0xffe3; break; case 50: *a = 0xffe1; break; case 51: *a = '\\'; *b = '|'; break; case 62: *a = 0xffe2; break;
    case 63: *a = 0xffaa; break; case 64: *a = 0xffe9; break; case 65: *a = ' '; break; case 66: *a = 0xffe5; break;
    case 95: *a = 0xffc8; break; case 96: *a = 0xffc9; break; case 105: *a = 0xffe4; break; case 108: *a = 0xffea; break;
    case 110: *a = 0xff50; break; case 111: *a = 0xff52; break; case 112: *a = 0xff55; break; case 113: *a = 0xff51; break;
    case 114: *a = 0xff53; break; case 115: *a = 0xff57; break; case 116: *a = 0xff54; break; case 117: *a = 0xff56; break;
    case 118: *a = 0xff63; break; case 119: *a = 0xffff; break; case 133: *a = 0xffeb; break; case 134: *a = 0xffec; break;
    default: if (kc >= 67 && kc <= 76) *a = 0xffbe + (uint32_t)(kc - 67); break;
    }
}

/* ---- the host's side (AROS windows, or a PPM) */
#ifdef __AROS__
#include "qrx_xsrv_aros.h"
#else
static void native_open(win *w) { (void)w; }
static void native_close(win *w) { (void)w; }
static void native_title(win *w) { (void)w; }
static void native_present(win *top, const uint32_t *img) { (void)top; (void)img; }
static void native_input(void) { }
#endif
/* a top-level window with its mapped children drawn over it */
static void compose(win *w, uint32_t *dst, int dw, int dh, int ox, int oy)
{
    win *c;
    int y;
    if (!w->inputonly && w->px) for (y = 0; y < w->h; y++) {
        int yy = oy + y, x0 = ox < 0 ? -ox : 0, x1 = w->w;
        if (yy < 0 || yy >= dh) continue;
        if (ox + x1 > dw) x1 = dw - ox;
        if (x0 < x1) memcpy(dst + (size_t)yy * dw + ox + x0, w->px + (size_t)y * w->w + x0, (size_t)(x1 - x0) * 4);
    }
    for (c = w->child; c; c = c->next) if (c->mapped) compose(c, dst, dw, dh, ox + c->x + w->bw, oy + c->y + w->bw);
}
static void snap_ppm(void)
{
    static uint32_t last;
    const char *f = getenv("QRX_XSRV_SNAP");
    uint32_t *fb; FILE *o; int i; win *t;
    if (!f || !*f || now_ms() - last < 1000) return;
    last = now_ms();
    if (!(fb = (uint32_t *)calloc((size_t)g_sw * g_sh, 4))) return;
    for (t = g_root.child; t; t = t->next) if (t->mapped) compose(t, fb, g_sw, g_sh, t->x, t->y);
    if ((o = fopen(f, "wb"))) {
        fprintf(o, "P6\n%d %d\n255\n", g_sw, g_sh);
        for (i = 0; i < g_sw * g_sh; i++) { uint8_t rgb[3] = { (uint8_t)(fb[i] >> 16), (uint8_t)(fb[i] >> 8), (uint8_t)fb[i] }; fwrite(rgb, 1, 3, o); }
        fclose(o);
    }
    free(fb);
    g_dirty = 0;
}
void qxs_pump(void)
{
    static uint32_t last;
    win *t;
    if (!g_init) return;
    native_input();
    if (!g_dirty || now_ms() - last < 40) return;
    last = now_ms();
    for (t = g_root.child; t; t = t->next) if (t->mapped && t->dirty && t->native) {
        uint32_t *img = (uint32_t *)malloc((size_t)t->w * t->h * 4);
        if (img) { compose(t, img, t->w, t->h, 0, 0); native_present(t, img); free(img); }
        t->dirty = 0;
    }
    snap_ppm();
}

/* ---- setup */
static void server_init(void)
{
    const char *e = getenv("QRX_XSRV_SIZE");
    if (g_init) return;
    g_init = 1;
    if (e) sscanf(e, "%dx%d", &g_sw, &g_sh);
#ifdef __AROS__
    native_screen_size(&g_sw, &g_sh);
#endif
    memset(&g_root, 0, sizeof g_root);
    g_root.id = XS_ROOT; g_root.w = g_sw; g_root.h = g_sh; g_root.mapped = 1; g_root.depth = 24; g_root.cmap = XS_CMAP;
}
static void setup_reply(qxs *c)
{
    static const char vendor[] = "QRX OS One";
    uint8_t b[400];
    size_t n = 0, vl = sizeof vendor - 1, vp = (vl + 3) & ~3u, scr;
    memset(b, 0, sizeof b);
    b[0] = 1; w16(b + 2, 11); w16(b + 4, 0);
    w32(b + 8, 12101000); w32(b + 12, (uint32_t)(c->idx + 1) << 21); w32(b + 16, 0x1FFFFF); w32(b + 20, 256);
    w16(b + 24, (uint32_t)vl); w16(b + 26, 65535); b[28] = 1; b[29] = 3;    /* one screen, three pixmap formats */
    b[30] = 0; b[31] = 0; b[32] = 32; b[33] = 32; b[34] = 8; b[35] = 255;   /* LSBFirst image and bitmap order */
    n = 40; memcpy(b + n, vendor, vl); n += vp;
    b[n] = 1; b[n + 1] = 1; b[n + 2] = 32; n += 8;                        /* formats: depth 1, 24 and 32 */
    b[n] = 24; b[n + 1] = 32; b[n + 2] = 32; n += 8;
    b[n] = 32; b[n + 1] = 32; b[n + 2] = 32; n += 8;
    scr = n;
    w32(b + n, XS_ROOT); w32(b + n + 4, XS_CMAP); w32(b + n + 8, 0xFFFFFF); w32(b + n + 12, 0);
    w32(b + n + 16, 0); w16(b + n + 20, (uint32_t)g_sw); w16(b + n + 22, (uint32_t)g_sh);
    w16(b + n + 24, (uint32_t)(g_sw * 254 / 960)); w16(b + n + 26, (uint32_t)(g_sh * 254 / 960));   /* 96 dpi */
    w16(b + n + 28, 1); w16(b + n + 30, 1); w32(b + n + 32, XS_VIS24); b[n + 36] = 0; b[n + 37] = 0; b[n + 38] = 24; b[n + 39] = 3;
    n += 40;
    b[n] = 24; w16(b + n + 2, 1); n += 8;                                  /* depth 24: one TrueColor visual */
    w32(b + n, XS_VIS24); b[n + 4] = 4; b[n + 5] = 8; w16(b + n + 6, 256); w32(b + n + 8, 0xFF0000); w32(b + n + 12, 0xFF00); w32(b + n + 16, 0xFF); n += 24;
    b[n] = 32; w16(b + n + 2, 1); n += 8;                                  /* depth 32: ARGB */
    w32(b + n, XS_VIS32); b[n + 4] = 4; b[n + 5] = 8; w16(b + n + 6, 256); w32(b + n + 8, 0xFF0000); w32(b + n + 12, 0xFF00); w32(b + n + 16, 0xFF); n += 24;
    b[n] = 1; w16(b + n + 2, 0); n += 8;                                   /* depth 1: no visuals */
    (void)scr;
    w16(b + 6, (uint32_t)((n - 8) / 4));
    out(c, b, n);
}

/* ---- requests */
static void request(qxs *c, const uint8_t *p, size_t n)
{
    unsigned op = p[0];
    const uint8_t *end = p + n;
    uint8_t b[256];
    uint32_t a1 = n >= 8 ? r32(p + 4) : 0;
    memset(b, 0, sizeof b);
    switch (op) {
    case 1: {                                                    /* CreateWindow */
        win *w, *par;
        int cls;
        if (n < 32) { xerror(c, 16, 0, op, 0); return; }
        if (!(par = win_of(r32(p + 8)))) { xerror(c, 3, r32(p + 8), op, 0); return; }
        if (!(w = (win *)calloc(1, sizeof *w))) { xerror(c, 11, 0, op, 0); return; }
        w->id = a1; w->owner = c->idx;
        w->x = (int16_t)r16(p + 12); w->y = (int16_t)r16(p + 14); w->w = r16(p + 16); w->h = r16(p + 18); w->bw = r16(p + 20);
        cls = r16(p + 22); w->inputonly = cls == 2 || (cls == 0 && par->inputonly);
        w->depth = p[1] ? p[1] : par->depth; if (w->inputonly) w->depth = 0;
        w->cmap = par->cmap; w->bg_none = 1;
        if (w->w < 1) w->w = 1;
        if (w->h < 1) w->h = 1;
        if (!w->inputonly && !(w->px = (uint32_t *)calloc((size_t)w->w * w->h, 4))) { free(w); xerror(c, 11, 0, op, 0); return; }
        win_attrs(c, w, r32(p + 28), p + 32, end);
        if (!w->bg_none && w->px) { size_t i; for (i = 0; i < (size_t)w->w * w->h; i++) w->px[i] = w->bg; }
        if (!res_add(a1, R_WIN, c->idx, w)) { free(w->px); free(w); xerror(c, 14, a1, op, 0); return; }
        win_link_top(w, par);
        {   uint8_t e[32] = { 16 };                              /* CreateNotify to SubstructureNotify on the parent */
            w32(e + 4, par->id); w32(e + 8, w->id); w16(e + 12, (uint32_t)w->x); w16(e + 14, (uint32_t)w->y);
            w16(e + 16, (uint32_t)w->w); w16(e + 18, (uint32_t)w->h); w16(e + 20, (uint32_t)w->bw); e[22] = (uint8_t)w->override;
            deliver(par, 1u << 19, e); }
        return; }
    case 2: {                                                    /* ChangeWindowAttributes */
        win *w = win_of(a1);
        if (!w) { xerror(c, 3, a1, op, 0); return; }
        win_attrs(c, w, r32(p + 8), p + 12, end);
        return; }
    case 3: {                                                    /* GetWindowAttributes */
        win *w = win_of(a1); int i; uint32_t all = 0, mine = 0;
        if (!w) { xerror(c, 3, a1, op, 0); return; }
        for (i = 0; i < w->nsel; i++) { all |= w->sel[i].mask; if (w->sel[i].client == c->idx) mine = w->sel[i].mask; }
        b[1] = 0; w32(b + 8, w->depth == 32 ? XS_VIS32 : XS_VIS24); w16(b + 12, w->inputonly ? 2 : 1);
        b[14] = 1; b[15] = 1; w32(b + 16, ~0u); b[26] = (uint8_t)(w->mapped ? (viewable(w) ? 2 : 1) : 0); b[27] = (uint8_t)w->override;
        w32(b + 28, w->cmap); w32(b + 32, all); w32(b + 36, mine);
        b[24] = 0; b[25] = 1;                                     /* save-under no, map-is-installed */
        reply(c, b, 44);
        return; }
    case 4: { win *w = win_of(a1); if (!w || w == &g_root) { if (!w) xerror(c, 3, a1, op, 0); return; } if (w->mapped) unmap_win(w); win_destroy(w, 1); return; }
    case 5: { win *w = win_of(a1); if (!w) { xerror(c, 3, a1, op, 0); return; } while (w->child) win_destroy(w->child, 1); return; }
    case 6: return;                                              /* ChangeSaveSet */
    case 7: {                                                    /* ReparentWindow */
        win *w = win_of(a1), *np = win_of(r32(p + 8));
        int was;
        if (!w || !np) { xerror(c, 3, w ? r32(p + 8) : a1, op, 0); return; }
        was = w->mapped; if (was) unmap_win(w);
        win_unlink(w); win_link_top(w, np);
        w->x = (int16_t)r16(p + 12); w->y = (int16_t)r16(p + 14);
        {   uint8_t e[32] = { 21 }; w32(e + 4, w->id); w32(e + 8, w->id); w32(e + 12, np->id); w16(e + 16, (uint32_t)w->x); w16(e + 18, (uint32_t)w->y); e[20] = (uint8_t)w->override;
            structure_event(w, e); }
        if (was) map_win(w);
        return; }
    case 8: { win *w = win_of(a1); if (!w) { xerror(c, 3, a1, op, 0); return; } if (w != &g_root) map_win(w); return; }
    case 9: { win *w = win_of(a1), *k; if (!w) { xerror(c, 3, a1, op, 0); return; } for (k = w->child; k; k = k->next) map_win(k); return; }
    case 10: { win *w = win_of(a1); if (!w) { xerror(c, 3, a1, op, 0); return; } if (w != &g_root) unmap_win(w); return; }
    case 11: { win *w = win_of(a1), *k; if (!w) { xerror(c, 3, a1, op, 0); return; } for (k = w->child; k; k = k->next) unmap_win(k); return; }
    case 12: {                                                   /* ConfigureWindow */
        win *w = win_of(a1);
        uint16_t m = n >= 10 ? r16(p + 8) : 0;
        const uint8_t *v = p + 12;
        int nx, ny, nw, nh, i, moved = 0;
        if (!w || w == &g_root) { if (!w) xerror(c, 3, a1, op, 0); return; }
        nx = w->x; ny = w->y; nw = w->w; nh = w->h;
        for (i = 0; i < 7; i++) if (m & (1u << i)) {
            int32_t val;
            if (v + 4 > end) break;
            val = (int32_t)r32(v); v += 4;
            switch (i) { case 0: nx = val; break; case 1: ny = val; break; case 2: nw = val; break; case 3: nh = val; break; case 4: w->bw = val; break;
                case 6: if (val == 0 || val == 2) { win_unlink(w); win_link_top(w, w->parent); } else if (val == 1) { win **pp; win_unlink(w); pp = &w->parent->child; w->next = *pp; *pp = w; } break; }
        }
        moved = nx != w->x || ny != w->y;
        w->x = nx; w->y = ny;
        if (nw != w->w || nh != w->h) { win_resize(w, nw, nh); if (viewable(w)) expose(w); }
        configure_notify(w);
        if (moved && w->native) { native_close(w); if (viewable(w)) native_open(w); }
        touch(w);
        return; }
    case 13: return;                                             /* CirculateWindow */
    case 14: {                                                   /* GetGeometry */
        win *w = win_of(a1); pixmap *px = w ? NULL : pix_of(a1);
        if (!w && !px) { xerror(c, 9, a1, op, 0); return; }
        b[1] = (uint8_t)(w ? (w == &g_root ? 24 : w->depth) : px->depth); w32(b + 8, XS_ROOT);
        if (w) { w16(b + 12, (uint32_t)(w == &g_root ? 0 : w->x)); w16(b + 14, (uint32_t)(w == &g_root ? 0 : w->y)); w16(b + 16, (uint32_t)w->w); w16(b + 18, (uint32_t)w->h); w16(b + 20, (uint32_t)w->bw); }
        else { w16(b + 16, (uint32_t)px->w); w16(b + 18, (uint32_t)px->h); }
        reply(c, b, 32);
        return; }
    case 15: {                                                   /* QueryTree */
        win *w = win_of(a1), *k; int nk = 0; uint8_t *r; size_t rn;
        if (!w) { xerror(c, 3, a1, op, 0); return; }
        for (k = w->child; k; k = k->next) nk++;
        rn = 32 + (size_t)nk * 4; if (!(r = (uint8_t *)calloc(1, rn))) return;
        w32(r + 8, XS_ROOT); w32(r + 12, w->parent ? w->parent->id : 0); w16(r + 16, (uint32_t)nk);
        nk = 0; for (k = w->child; k; k = k->next) w32(r + 32 + 4 * nk++, k->id);
        reply(c, r, rn); free(r);
        return; }
    case 16: {                                                   /* InternAtom */
        char s[512]; uint16_t L = r16(p + 4);
        if (8 + (size_t)L > n) { xerror(c, 16, 0, op, 0); return; }
        if (L > 511) L = 511;
        memcpy(s, p + 8, L); s[L] = 0;
        w32(b + 8, atom_intern(s, p[1]));
        reply(c, b, 32);
        return; }
    case 17: {                                                   /* GetAtomName */
        const char *s = atom_name(a1); size_t L, rn; uint8_t *r;
        if (!s) { xerror(c, 5, a1, op, 0); return; }
        L = strlen(s); rn = 32 + ((L + 3) & ~3u);
        if (!(r = (uint8_t *)calloc(1, rn))) return;
        w16(r + 8, (uint32_t)L); memcpy(r + 32, s, L);
        reply(c, r, rn); free(r);
        return; }
    case 18: {                                                   /* ChangeProperty */
        win *w = win_of(a1); uint32_t atom = r32(p + 8), type = r32(p + 12), cnt = r32(p + 20);
        int fmt = p[16], mode = p[1]; size_t bytes; prop *pr;
        if (!w) { xerror(c, 3, a1, op, 0); return; }
        if (fmt != 8 && fmt != 16 && fmt != 32) { xerror(c, 2, (uint32_t)fmt, op, 0); return; }
        bytes = (size_t)cnt * (size_t)(fmt / 8);
        if (24 + bytes > n) { xerror(c, 16, 0, op, 0); return; }
        pr = prop_find(w, atom);
        if (!pr) { if (!(pr = (prop *)calloc(1, sizeof *pr))) return; pr->atom = atom; pr->next = w->props; w->props = pr; mode = 0; }
        if (mode == 0 || pr->format != fmt) {
            free(pr->data); pr->data = (uint8_t *)malloc(bytes ? bytes : 1); if (!pr->data) return;
            memcpy(pr->data, p + 24, bytes); pr->n = cnt;
        } else {
            size_t old = (size_t)pr->n * (size_t)(fmt / 8);
            uint8_t *nd = (uint8_t *)malloc(old + bytes + 1); if (!nd) return;
            if (mode == 2) { memcpy(nd, pr->data, old); memcpy(nd + old, p + 24, bytes); }
            else { memcpy(nd, p + 24, bytes); memcpy(nd + bytes, pr->data, old); }
            free(pr->data); pr->data = nd; pr->n += cnt;
        }
        pr->type = type; pr->format = fmt;
        if (atom == 39 && w->native) native_title(w);           /* WM_NAME */
        prop_notify(w, atom, 0);
        return; }
    case 19: {                                                   /* DeleteProperty */
        win *w = win_of(a1); prop **pp;
        if (!w) { xerror(c, 3, a1, op, 0); return; }
        for (pp = &w->props; *pp; pp = &(*pp)->next) if ((*pp)->atom == r32(p + 8)) {
            prop *d = *pp; *pp = d->next; free(d->data); free(d); prop_notify(w, r32(p + 8), 1); break; }
        return; }
    case 20: {                                                   /* GetProperty */
        win *w = win_of(a1); prop *pr; uint32_t type = r32(p + 12), off = r32(p + 16), len = r32(p + 20);
        if (!w) { xerror(c, 3, a1, op, 0); return; }
        pr = prop_find(w, r32(p + 8));
        if (!pr) { reply(c, b, 32); return; }
        b[1] = (uint8_t)pr->format; w32(b + 8, pr->type);
        if (type && type != pr->type) { w32(b + 12, pr->n * (uint32_t)(pr->format / 8)); reply(c, b, 32); return; }
        {   size_t total = (size_t)pr->n * (size_t)(pr->format / 8), start = (size_t)off * 4, take, rn; uint8_t *r;
            if (start > total) { xerror(c, 2, off, op, 0); return; }
            take = total - start; if (take > (size_t)len * 4) take = (size_t)len * 4;
            rn = 32 + ((take + 3) & ~(size_t)3);
            if (!(r = (uint8_t *)calloc(1, rn))) return;
            r[1] = (uint8_t)pr->format; w32(r + 8, pr->type); w32(r + 12, (uint32_t)(total - start - take));
            w32(r + 16, (uint32_t)(take / (size_t)(pr->format / 8)));
            memcpy(r + 32, pr->data + start, take);
            reply(c, r, rn); free(r);
            if (p[1] && start + take >= total) {                 /* delete */
                prop **pp; for (pp = &w->props; *pp; pp = &(*pp)->next) if (*pp == pr) { *pp = pr->next; free(pr->data); free(pr); prop_notify(w, r32(p + 8), 1); break; }
            }
        }
        return; }
    case 21: {                                                   /* ListProperties */
        win *w = win_of(a1); prop *pr; int k = 0; uint8_t *r; size_t rn;
        if (!w) { xerror(c, 3, a1, op, 0); return; }
        for (pr = w->props; pr; pr = pr->next) k++;
        rn = 32 + (size_t)k * 4; if (!(r = (uint8_t *)calloc(1, rn))) return;
        w16(r + 8, (uint32_t)k); k = 0;
        for (pr = w->props; pr; pr = pr->next) w32(r + 32 + 4 * k++, pr->atom);
        reply(c, r, rn); free(r);
        return; }
    case 22: {                                                   /* SetSelectionOwner(owner, selection, time) */
        uint32_t sel = r32(p + 8); int i;
        for (i = 0; i < g_nsel && g_sels[i].sel != sel; i++) ;
        if (i == g_nsel && g_nsel < 64) g_nsel++;
        if (i < 64) {
            if (g_sels[i].owner_win && g_sels[i].owner_win != a1 && g_sels[i].owner >= 0 && g_cl[g_sels[i].owner]) {   /* SelectionClear to the old owner */
                uint8_t e[32] = { 29 }; w32(e + 4, now_ms()); w32(e + 8, g_sels[i].owner_win); w32(e + 12, sel); event_to(g_cl[g_sels[i].owner], e); }
            g_sels[i].sel = sel; g_sels[i].owner_win = a1; g_sels[i].owner = c->idx; g_sels[i].time = now_ms();
        }
        return; }
    case 23: { int i; uint32_t o = 0; for (i = 0; i < g_nsel; i++) if (g_sels[i].sel == a1) o = g_sels[i].owner_win; w32(b + 8, o); reply(c, b, 32); return; }
    case 24: {                                                   /* ConvertSelection(requestor, selection, target, property, time) */
        uint32_t sel = r32(p + 8), target = r32(p + 12), property = r32(p + 16); int i;
        for (i = 0; i < g_nsel; i++) if (g_sels[i].sel == sel && g_sels[i].owner_win && g_cl[g_sels[i].owner]) {
            uint8_t e[32] = { 30 }; w32(e + 4, now_ms()); w32(e + 8, g_sels[i].owner_win); w32(e + 12, a1); w32(e + 16, sel); w32(e + 20, target); w32(e + 24, property);
            event_to(g_cl[g_sels[i].owner], e); return; }
        {   uint8_t e[32] = { 31 }; w32(e + 4, now_ms()); w32(e + 8, a1); w32(e + 12, sel); w32(e + 16, target); w32(e + 20, 0); event_to(c, e); }
        return; }
    case 25: {                                                   /* SendEvent(propagate, destination, mask, event) */
        uint32_t dst = a1, mask = r32(p + 8); uint8_t e[32]; win *w;
        if (n < 44) return;
        memcpy(e, p + 12, 32); e[0] |= 0x80;
        if (dst == 0 || dst == 1) dst = g_focus > 1 ? g_focus : XS_ROOT;
        if (!(w = win_of(dst))) { xerror(c, 3, dst, op, 0); return; }
        if (!mask) { if (g_cl[w->owner]) event_to(g_cl[w->owner], e); }
        else deliver(w, mask, e);
        return; }
    case 26: case 31: reply(c, b, 32); return;                   /* GrabPointer, GrabKeyboard: Success */
    case 27: case 28: case 29: case 30: case 32: case 33: case 34: case 35: case 36: case 37: return;
    case 38: {                                                   /* QueryPointer */
        b[1] = 1; w32(b + 8, XS_ROOT); w32(b + 12, 0);
        reply(c, b, 32);
        return; }
    case 39: reply(c, b, 32); return;                            /* GetMotionEvents: none */
    case 40: {                                                   /* TranslateCoordinates(src, dst, x, y) */
        win *s = win_of(a1), *d = win_of(r32(p + 8)); int sx, sy, dx, dy;
        if (!s || !d) { xerror(c, 3, s ? r32(p + 8) : a1, op, 0); return; }
        abs_pos(s, &sx, &sy); abs_pos(d, &dx, &dy);
        b[1] = 1; w32(b + 8, 0); w16(b + 12, (uint32_t)((int16_t)r16(p + 12) + sx - dx)); w16(b + 14, (uint32_t)((int16_t)r16(p + 14) + sy - dy));
        reply(c, b, 32);
        return; }
    case 41: return;                                             /* WarpPointer */
    case 42: {                                                   /* SetInputFocus */
        uint32_t old = g_focus; win *w;
        g_focus = a1;
        if (old != a1) {
            if ((w = win_of(old)) && old > 1) { uint8_t e[32] = { 10 }; w32(e + 4, old); deliver(w, 1u << 21, e); }
            if ((w = win_of(a1)) && a1 > 1) { uint8_t e[32] = { 9 }; w32(e + 4, a1); deliver(w, 1u << 21, e); }
        }
        return; }
    case 43: b[1] = 1; w32(b + 8, g_focus); reply(c, b, 32); return;   /* GetInputFocus */
    case 44: reply(c, b, 40); return;                            /* QueryKeymap: nothing pressed */
    case 45: { if (!res_add(a1, R_FONT, c->idx, NULL)) xerror(c, 14, a1, op, 0); return; }   /* OpenFont: a handle */
    case 46: res_del(a1); return;
    case 47: {                                                   /* QueryFont: a 6x13 cell font without per-char info */
        uint8_t r[60] = { 0 };
        w16(r + 8 + 0, 0); w16(r + 8 + 2, 6); w16(r + 8 + 4, 6); w16(r + 8 + 6, 11); w16(r + 8 + 8, 2);    /* min bounds */
        w16(r + 24 + 0, 0); w16(r + 24 + 2, 6); w16(r + 24 + 4, 6); w16(r + 24 + 6, 11); w16(r + 24 + 8, 2);   /* max bounds */
        w16(r + 40, 32); w16(r + 42, 126); w16(r + 44, 32); r[48] = 0; r[49] = 0; w16(r + 52, 11); w16(r + 54, 2);
        w32(r + 56, 0);
        reply(c, r, 60);
        return; }
    case 48: { uint8_t r[60] = { 0 }; w16(r + 8, 6); w16(r + 12, 11); w16(r + 16, 2); reply(c, r, 32); return; }   /* QueryTextExtents */
    case 49: case 50: case 52: reply(c, b, 32); return;          /* ListFonts(WithInfo), GetFontPath: none */
    case 51: return;                                             /* SetFontPath */
    case 53: {                                                   /* CreatePixmap(depth; id, drawable, w, h) */
        pixmap *px; int w = r16(p + 12), h = r16(p + 14);
        if (w < 1 || h < 1) { xerror(c, 2, 0, op, 0); return; }
        if (!(px = (pixmap *)calloc(1, sizeof *px)) || !(px->px = (uint32_t *)calloc((size_t)w * h, 4))) { free(px); xerror(c, 11, a1, op, 0); return; }
        px->id = a1; px->w = w; px->h = h; px->depth = p[1];
        if (!res_add(a1, R_PIX, c->idx, px)) { free(px->px); free(px); xerror(c, 14, a1, op, 0); }
        return; }
    case 54: { pixmap *px = pix_of(a1); if (px) { res_del(a1); free(px->px); free(px); } return; }
    case 55: case 56: {                                          /* CreateGC(id, drawable, mask, values), ChangeGC(gc, mask, values) */
        xgc *g; uint32_t mask; const uint8_t *v; int i;
        if (op == 55) {
            if (!(g = (xgc *)calloc(1, sizeof *g))) { xerror(c, 11, a1, op, 0); return; }
            g->id = a1; g->func = 3; g->pm = ~0u; g->fg = 0; g->bg = 1; g->lw = 0; g->gexp = 1;
            if (!res_add(a1, R_GC, c->idx, g)) { free(g); xerror(c, 14, a1, op, 0); return; }
            mask = r32(p + 12); v = p + 16;
        } else { if (!(g = gc_of(a1))) { xerror(c, 13, a1, op, 0); return; } mask = r32(p + 8); v = p + 12; }
        for (i = 0; i < 23; i++) if (mask & (1u << i)) {
            uint32_t val; if (v + 4 > end) break; val = r32(v); v += 4;
            switch (i) {
            case 0: g->func = (int)(val & 15); break; case 1: g->pm = val; break; case 2: g->fg = val; break; case 3: g->bg = val; break;
            case 4: g->lw = (int)val; break; case 8: g->fs = (int)val; break; case 10: g->tile = val; break; case 11: g->stipple = val; break;
            case 12: g->tsx = (int16_t)val; break; case 13: g->tsy = (int16_t)val; break; case 15: g->subw = (int)val; break;
            case 16: g->gexp = (int)val; break; case 17: g->cx = (int16_t)val; break; case 18: g->cy = (int16_t)val; break;
            case 19: free(g->clip); g->clip = NULL; g->nclip = 0; g->clipon = val != 0; break;   /* a clip mask: treated as none */
            default: break;
            }
        }
        if (mask & (1u << 19)) g->clipon = 0;
        return; }
    case 57: {                                                   /* CopyGC(src, dst, mask): all of it */
        xgc *s = gc_of(a1), *d = gc_of(r32(p + 8));
        if (s && d) { uint32_t id = d->id; rect16 *cl = d->clip; *d = *s; d->id = id; d->clip = cl; d->nclip = 0; d->clipon = 0;
            if (s->nclip && (d->clip = (rect16 *)realloc(cl, sizeof(rect16) * (size_t)s->nclip))) { memcpy(d->clip, s->clip, sizeof(rect16) * (size_t)s->nclip); d->nclip = s->nclip; d->clipon = s->clipon; } }
        return; }
    case 58: return;                                             /* SetDashes */
    case 59: {                                                   /* SetClipRectangles(gc, x, y, rects) */
        xgc *g = gc_of(a1); int k = (int)((n - 12) / 8), i;
        if (!g) { xerror(c, 13, a1, op, 0); return; }
        free(g->clip); g->clip = k ? (rect16 *)malloc(sizeof(rect16) * (size_t)k) : NULL; g->nclip = g->clip ? k : 0;
        for (i = 0; i < g->nclip; i++) { const uint8_t *q = p + 12 + 8 * i; g->clip[i].x = (int16_t)r16(q); g->clip[i].y = (int16_t)r16(q + 2); g->clip[i].w = r16(q + 4); g->clip[i].h = r16(q + 6); }
        g->cx = (int16_t)r16(p + 8); g->cy = (int16_t)r16(p + 10); g->clipon = 1;
        return; }
    case 60: { xgc *g = gc_of(a1); if (g) { res_del(a1); free(g->clip); free(g); } return; }
    case 61: {                                                   /* ClearArea(exposures; window, x, y, w, h) */
        win *w = win_of(a1); drawable d; int x, y, ww, hh;
        if (!w) { xerror(c, 3, a1, op, 0); return; }
        if (w == &g_root || w->inputonly || w->bg_none || !drawable_of(a1, &d)) return;
        x = (int16_t)r16(p + 8); y = (int16_t)r16(p + 10); ww = r16(p + 12); hh = r16(p + 14);
        if (!ww) ww = w->w - x;
        if (!hh) hh = w->h - y;
        fill_rect(&d, NULL, x, y, ww, hh, w->bg);
        if (p[1] && viewable(w)) expose(w);
        touch(w);
        return; }
    case 62: case 63: {                                          /* CopyArea / CopyPlane(src, dst, gc, sx, sy, dx, dy, w, h[, plane]) */
        drawable s, d; xgc *g = gc_of(r32(p + 12)); int sx = (int16_t)r16(p + 16), sy = (int16_t)r16(p + 18), dx = (int16_t)r16(p + 20), dy = (int16_t)r16(p + 22);
        int w = r16(p + 24), h = r16(p + 26), i, j; uint32_t plane = op == 63 ? r32(p + 28) : 0, *tmp;
        if (!g) { xerror(c, 13, r32(p + 12), op, 0); return; }
        if (!drawable_of(a1, &s) || !drawable_of(r32(p + 8), &d)) { xerror(c, 9, a1, op, 0); return; }
        if (s.px && d.px && w > 0 && h > 0 && (tmp = (uint32_t *)malloc((size_t)w * h * 4))) {
            for (j = 0; j < h; j++) for (i = 0; i < w; i++) {
                int xx = sx + i, yy = sy + j;
                tmp[j * w + i] = xx >= 0 && yy >= 0 && xx < s.w && yy < s.h ? s.px[yy * s.w + xx] : 0;
            }
            for (j = 0; j < h; j++) for (i = 0; i < w; i++) {
                uint32_t v = tmp[j * w + i];
                if (op == 63) v = (v & plane) ? g->fg : g->bg;
                if (g->func == 3 && !g->clipon && g->fs == 0) { int xx = dx + i, yy = dy + j; if (xx >= 0 && yy >= 0 && xx < d.w && yy < d.h) d.px[yy * d.w + xx] = v & depth_mask(d.depth); }
                else { xgc g2 = *g; g2.fs = 0; plot(&d, &g2, dx + i, dy + j, v); }
            }
            free(tmp);
        }
        if (d.win) touch(d.win);
        if (g->gexp) { uint8_t e[32] = { 14 }; w32(e + 4, r32(p + 8)); w16(e + 8, 0); e[10] = (uint8_t)op; event_to(c, e); }   /* NoExpose */
        return; }
    case 64: case 65: case 66: case 67: case 68: case 69: case 70: case 71: {   /* the drawing requests */
        drawable d; xgc *g = gc_of(r32(p + 8)); const uint8_t *q = p + 12; int i, k;
        if (!g) { xerror(c, 13, r32(p + 8), op, 0); return; }
        if (!drawable_of(a1, &d)) { xerror(c, 9, a1, op, 0); return; }
        switch (op) {
        case 64: for (; q + 4 <= end; q += 4) plot(&d, g, (int16_t)r16(q), (int16_t)r16(q + 2), g->fg); break;   /* PolyPoint */
        case 65: {                                               /* PolyLine(mode) */
            int px0 = 0, py0 = 0, first = 1;
            for (; q + 4 <= end; q += 4) { int x = (int16_t)r16(q), y = (int16_t)r16(q + 2); if (p[1] && !first) { x += px0; y += py0; } if (!first) line(&d, g, px0, py0, x, y); px0 = x; py0 = y; first = 0; }
            break; }
        case 66: for (; q + 8 <= end; q += 8) line(&d, g, (int16_t)r16(q), (int16_t)r16(q + 2), (int16_t)r16(q + 4), (int16_t)r16(q + 6)); break;
        case 67: for (; q + 8 <= end; q += 8) { int x = (int16_t)r16(q), y = (int16_t)r16(q + 2), w = r16(q + 4), h = r16(q + 6);
                line(&d, g, x, y, x + w, y); line(&d, g, x + w, y, x + w, y + h); line(&d, g, x + w, y + h, x, y + h); line(&d, g, x, y + h, x, y); } break;
        case 68: case 71: for (; q + 12 <= end; q += 12) arc(&d, g, (int16_t)r16(q), (int16_t)r16(q + 2), r16(q + 4), r16(q + 6), (int16_t)r16(q + 8), (int16_t)r16(q + 10), op == 71); break;
        case 69: {                                               /* FillPoly(gc; shape, mode, points) */
            int xs[1024], ys[1024], nn = 0, mode = p[13];
            for (q = p + 16; q + 4 <= end && nn < 1024; q += 4) { xs[nn] = (int16_t)r16(q); ys[nn] = (int16_t)r16(q + 2); if (mode && nn) { xs[nn] += xs[nn - 1]; ys[nn] += ys[nn - 1]; } nn++; }
            fill_poly(&d, g, xs, ys, nn);
            break; }
        case 70: for (; q + 8 <= end; q += 8) fill_rect(&d, g, (int16_t)r16(q), (int16_t)r16(q + 2), r16(q + 4), r16(q + 6), g->fg); break;
        }
        (void)i; (void)k;
        if (d.win) touch(d.win);
        return; }
    case 72: {                                                   /* PutImage(format; drawable, gc, w, h, x, y, leftpad, depth, data) */
        drawable d; xgc *g = gc_of(r32(p + 8)); int w = r16(p + 12), h = r16(p + 14), x = (int16_t)r16(p + 16), y = (int16_t)r16(p + 18), depth = p[21], fmt = p[1], i, j;
        const uint8_t *data = p + 24;
        if (!g) { xerror(c, 13, r32(p + 8), op, 0); return; }
        if (!drawable_of(a1, &d)) { xerror(c, 9, a1, op, 0); return; }
        if (!d.px) return;
        if (fmt == 2 && depth >= 24) {                           /* ZPixmap, 32 bits a pixel */
            size_t need = (size_t)w * h * 4;
            if (24 + need > n) { xerror(c, 16, 0, op, 0); return; }
            if (g->func == 3 && !g->clipon && g->fs == 0) {
                for (j = 0; j < h; j++) {
                    int yy = y + j, x0 = x < 0 ? -x : 0, x1 = x + w > d.w ? d.w - x : w;
                    const uint8_t *row = data + (size_t)j * w * 4;
                    uint32_t *dst;
                    if (yy < 0 || yy >= d.h || x0 >= x1) continue;
                    dst = d.px + (size_t)yy * d.w + x;
                    for (i = x0; i < x1; i++) dst[i] = r32(row + 4 * (size_t)i) & depth_mask(d.depth);
                }
            } else for (j = 0; j < h; j++) for (i = 0; i < w; i++) plot(&d, g, x + i, y + j, r32(data + ((size_t)j * w + i) * 4));
        } else if (depth == 1 || fmt == 0) {                      /* bitmaps: rows padded to 32 bits, LSB first */
            int stride = ((w + p[20] + 31) / 32) * 4;
            for (j = 0; j < h; j++) for (i = 0; i < w; i++) {
                int bit = i + p[20]; size_t at = (size_t)j * stride + (size_t)(bit / 8);
                int on;
                if (24 + at >= n) break;
                on = (data[at] >> (bit & 7)) & 1;
                if (d.depth == 1) plot(&d, g, x + i, y + j, (uint32_t)on);
                else if (fmt == 0) plot(&d, g, x + i, y + j, on ? g->fg : g->bg);
                else plot(&d, g, x + i, y + j, on ? 0xFFFFFFu : 0);
            }
        } else if (fmt == 2 && depth == 8) {
            int stride = (w + 3) & ~3;
            for (j = 0; j < h; j++) for (i = 0; i < w; i++) { size_t at = (size_t)j * stride + (size_t)i; if (24 + at < n) plot(&d, g, x + i, y + j, data[at] * 0x010101u); }
        }
        if (d.win) touch(d.win);
        return; }
    case 73: {                                                   /* GetImage(format; drawable, x, y, w, h, planemask) */
        drawable d; int x = (int16_t)r16(p + 8), y = (int16_t)r16(p + 10), w = r16(p + 12), h = r16(p + 14), i, j; uint8_t *r; size_t rn, bytes;
        if (!drawable_of(a1, &d)) { xerror(c, 9, a1, op, 0); return; }
        if (x < 0 || y < 0 || x + w > d.w || y + h > d.h) { xerror(c, 8, 0, op, 0); return; }
        if (d.depth == 1) bytes = (size_t)(((w + 31) / 32) * 4) * h; else bytes = (size_t)w * h * 4;
        rn = 32 + bytes;
        if (!(r = (uint8_t *)calloc(1, rn))) { xerror(c, 11, 0, op, 0); return; }
        r[1] = (uint8_t)(d.depth ? d.depth : 24); w32(r + 8, d.depth == 32 ? XS_VIS32 : d.depth == 1 ? 0 : XS_VIS24);
        for (j = 0; j < h; j++) for (i = 0; i < w; i++) {
            uint32_t v = d.px ? d.px[(y + j) * d.w + x + i] : 0;
            if (d.depth == 1) { if (v & 1) r[32 + (size_t)j * ((w + 31) / 32) * 4 + (size_t)(i / 8)] |= (uint8_t)(1u << (i & 7)); }
            else w32(r + 32 + ((size_t)j * w + i) * 4, v);
        }
        reply(c, r, rn); free(r);
        return; }
    case 74: case 75: case 76: case 77: return;                  /* PolyText8/16, ImageText8/16: core fonts are not drawn */
    case 78: if (!res_add(r32(p + 4), R_CMAP, c->idx, NULL)) xerror(c, 14, r32(p + 4), op, 0); return;   /* CreateColormap */
    case 79: case 80: case 81: case 82: return;
    case 83: w16(b + 8, 1); w32(b + 32, XS_CMAP); reply(c, b, 36); return;   /* ListInstalledColormaps */
    case 84: {                                                   /* AllocColor(cmap, r, g, b) */
        uint32_t rr = r16(p + 8), gg = r16(p + 10), bb = r16(p + 12);
        w16(b + 8, (rr >> 8) * 0x101u); w16(b + 10, (gg >> 8) * 0x101u); w16(b + 12, (bb >> 8) * 0x101u);
        w32(b + 16, (rr >> 8) << 16 | (gg >> 8) << 8 | (bb >> 8));
        reply(c, b, 32);
        return; }
    case 85: case 92: {                                          /* AllocNamedColor, LookupColor */
        static const struct { const char *n; uint32_t rgb; } col[] = { { "black", 0 }, { "white", 0xFFFFFF }, { "red", 0xFF0000 }, { "green", 0x00FF00 },
            { "blue", 0x0000FF }, { "gray", 0xBEBEBE }, { "grey", 0xBEBEBE }, { "yellow", 0xFFFF00 } };
        char s[64]; uint16_t L = r16(p + 8); unsigned i; uint32_t rgb = 0; int found = 0;
        if (L > 63) L = 63;
        memcpy(s, p + 12, L); s[L] = 0;
        for (i = 0; i < sizeof col / sizeof col[0]; i++) if (!strcasecmp(s, col[i].n)) { rgb = col[i].rgb; found = 1; }
        if (!found) { xerror(c, 15, 0, op, 0); return; }
        if (op == 85) { w32(b + 8, rgb); w16(b + 12, (rgb >> 16 & 255) * 0x101u); w16(b + 14, (rgb >> 8 & 255) * 0x101u); w16(b + 16, (rgb & 255) * 0x101u);
            w16(b + 18, (rgb >> 16 & 255) * 0x101u); w16(b + 20, (rgb >> 8 & 255) * 0x101u); w16(b + 22, (rgb & 255) * 0x101u); }
        else { w16(b + 8, (rgb >> 16 & 255) * 0x101u); w16(b + 10, (rgb >> 8 & 255) * 0x101u); w16(b + 12, (rgb & 255) * 0x101u);
            w16(b + 14, (rgb >> 16 & 255) * 0x101u); w16(b + 16, (rgb >> 8 & 255) * 0x101u); w16(b + 18, (rgb & 255) * 0x101u); }
        reply(c, b, 32);
        return; }
    case 86: case 87: xerror(c, 11, 0, op, 0); return;           /* AllocColorCells/Planes: TrueColor */
    case 88: case 89: case 90: return;                           /* FreeColors, StoreColors, StoreNamedColor */
    case 91: {                                                   /* QueryColors(cmap, pixels) */
        int k = (int)((n - 8) / 4), i; uint8_t *r; size_t rn = 32 + (size_t)k * 8;
        if (!(r = (uint8_t *)calloc(1, rn))) return;
        w16(r + 8, (uint32_t)k);
        for (i = 0; i < k; i++) { uint32_t px = r32(p + 8 + 4 * i); w16(r + 32 + 8 * i, (px >> 16 & 255) * 0x101u); w16(r + 34 + 8 * i, (px >> 8 & 255) * 0x101u); w16(r + 36 + 8 * i, (px & 255) * 0x101u); }
        reply(c, r, rn); free(r);
        return; }
    case 93: case 94: if (!res_add(a1, R_CURSOR, c->idx, NULL)) xerror(c, 14, a1, op, 0); return;   /* CreateCursor, CreateGlyphCursor */
    case 95: res_del(a1); return;
    case 96: return;
    case 97: w16(b + 8, r16(p + 8)); w16(b + 10, r16(p + 10)); reply(c, b, 32); return;   /* QueryBestSize */
    case 98: {                                                   /* QueryExtension */
        uint16_t L = r16(p + 4);
        if (L == 12 && !memcmp(p + 8, "BIG-REQUESTS", 12)) { b[8] = 1; b[9] = 128; }
        reply(c, b, 32);
        return; }
    case 99: {                                                   /* ListExtensions */
        uint8_t r[48] = { 0 }; r[1] = 1; r[32] = 12; memcpy(r + 33, "BIG-REQUESTS", 12); reply(c, r, 48); return; }
    case 100: case 102: case 104: case 105: case 107: case 109: case 110: case 111: case 112: case 113: case 114: case 115: case 127: return;
    case 101: {                                                  /* GetKeyboardMapping(first, count) */
        int first = p[4], cnt = p[5], i; uint8_t *r; size_t rn = 32 + (size_t)cnt * 8;
        if (!(r = (uint8_t *)calloc(1, rn))) return;
        r[1] = 2;
        for (i = 0; i < cnt; i++) { uint32_t a, b2; keysyms(first + i, &a, &b2); w32(r + 32 + 8 * i, a); w32(r + 36 + 8 * i, b2); }
        reply(c, r, rn); free(r);
        return; }
    case 103: { uint8_t r[52] = { 0 }; r[1] = 1; w32(r + 8, 0); r[12] = 50; r[13] = 100; w16(r + 14, 400); w16(r + 16, 100); reply(c, r, 52); return; }   /* GetKeyboardControl */
    case 106: w16(b + 8, 2); w16(b + 10, 1); w16(b + 12, 4); reply(c, b, 32); return;   /* GetPointerControl */
    case 108: w16(b + 8, 600); w16(b + 10, 600); reply(c, b, 32); return;   /* GetScreenSaver */
    case 116: reply(c, b, 32); return;                           /* SetPointerMapping: Success */
    case 117: { uint8_t r[40] = { 0 }; r[1] = 5; r[32] = 1; r[33] = 2; r[34] = 3; r[35] = 4; r[36] = 5; reply(c, r, 40); return; }   /* GetPointerMapping */
    case 118: reply(c, b, 32); return;                           /* SetModifierMapping: Success */
    case 119: {                                                  /* GetModifierMapping: two keycodes a modifier */
        static const uint8_t mods[16] = { 50, 62, 66, 0, 37, 105, 64, 108, 0, 0, 0, 0, 133, 134, 0, 0 };
        uint8_t r[48] = { 0 }; r[1] = 2; memcpy(r + 32, mods, 16); reply(c, r, 48); return; }
    case 128: {                                                  /* BIG-REQUESTS Enable */
        if (p[1] == 0) { c->bigreq = 1; w32(b + 8, 4194303); reply(c, b, 32); }
        return; }
    default:
        if (getenv("QRX_XSRV_TRACE")) fprintf(stderr, "[qrx-xsrv] request %u not served\n", op);
        xerror(c, 1, 0, op, 0);                                  /* BadRequest */
        return;
    }
}

/* ---- connections */
qxs *qxs_new(void)
{
    int i; qxs *c;
    server_init();
    for (i = 0; i < XS_MAXCLIENT && g_cl[i]; i++) ;
    if (i == XS_MAXCLIENT || !(c = (qxs *)calloc(1, sizeof *c))) return NULL;
    c->idx = i; g_cl[i] = c;
    return c;
}
void qxs_free(qxs *c)
{
    unsigned k;
    int i;
    if (!c) return;
    c->closing = 1;
    for (k = 0; k < XS_RES; k++) if (g_res[k].type != R_FREE && g_res[k].owner == c->idx) {   /* its resources go */
        res *r = &g_res[k];
        if (r->type == R_WIN) { win *w = (win *)r->p; if (w->mapped) unmap_win(w); win_destroy(w, 1); }
        else if (r->type == R_PIX) { pixmap *px = (pixmap *)r->p; free(px->px); free(px); r->type = R_FREE; }
        else if (r->type == R_GC) { xgc *g = (xgc *)r->p; free(g->clip); free(g); r->type = R_FREE; }
        else r->type = R_FREE;
    }
    {   win *w; for (w = g_root.child; w; w = w->next) sel_set(w, c->idx, 0); sel_set(&g_root, c->idx, 0); }
    for (i = 0; i < g_nsel; i++) if (g_sels[i].owner == c->idx) { g_sels[i].owner_win = 0; g_sels[i].owner = -1; }
    g_cl[c->idx] = NULL;
    free(c->in); free(c->out); free(c);
}
int qxs_write(qxs *c, const void *data, size_t n)
{
    size_t k = 0;
    if (!grow(&c->in, &c->ci, c->ni + n)) return -1;
    memcpy(c->in + c->ni, data, n); c->ni += n;
    if (!c->setup) {
        size_t an, ad, need;
        if (c->ni < 12) return (int)n;
        if (c->in[0] != 'l') { uint8_t f[8] = { 0, 23, 11, 0, 0, 0, 6, 0 }; out(c, f, 8); out(c, "big-endian clients\0\0", 20); return -1; }
        an = r16(c->in + 6); ad = r16(c->in + 8);
        need = 12 + ((an + 3) & ~3u) + ((ad + 3) & ~3u);
        if (c->ni < need) return (int)n;
        c->setup = 1; k = need;
        setup_reply(c);
    }
    while (c->ni - k >= 4) {
        size_t len = (size_t)r16(c->in + k + 2) * 4, hdr = 4;
        if (!len && c->bigreq) { if (c->ni - k < 8) break; len = (size_t)r32(c->in + k + 4) * 4; hdr = 8; }
        if (len < hdr) { c->seq++; xerror(c, 16, 0, c->in[k], 0); k += 4; continue; }
        if (c->ni - k < len) break;
        c->seq++;
        if (hdr == 8) {                                          /* a big request: the same layout without the extra word */
            uint8_t *t = (uint8_t *)malloc(len - 4);
            if (t) { memcpy(t, c->in + k, 4); memcpy(t + 4, c->in + k + 8, len - 8); request(c, t, len - 4); free(t); }
        } else request(c, c->in + k, len);
        k += len;
    }
    memmove(c->in, c->in + k, c->ni - k); c->ni -= k;
    return (int)n;
}
int qxs_read(qxs *c, void *data, size_t n)
{
    if (!c->no) return 0;
    if (n > c->no) n = c->no;
    memcpy(data, c->out, n);
    memmove(c->out, c->out + n, c->no - n); c->no -= n;
    return (int)n;
}
int qxs_ready(qxs *c) { qxs_pump(); return (int)c->no; }
