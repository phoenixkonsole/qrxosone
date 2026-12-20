/* QRXDarwin: Quartz 2D (CoreGraphics drawing) as a software renderer.
 *
 * Contexts draw into PowerPC memory: bitmap contexts (CGBitmapContextCreate) and the pixel maps of
 * QuickDraw ports (QDBeginCGContext, CreateCGContextForPort). Paths are kept in device space (the
 * CTM applies when a point is added, as in Quartz), curves and arcs are flattened, fills are
 * rasterised with anti-aliasing (exact horizontal coverage, 4 sub-scanlines) under the non-zero or
 * even-odd rule, strokes become polygons. Clipping is a coverage mask. Sources: solid colours,
 * images (nearest or bilinear), axial and radial shadings (the program's CGFunction sampled into a
 * table) and coloured patterns (the cell drawn once into a tile by the program's callback).
 *
 * Calling convention (Darwin PowerPC): CGFloat is float, passed in f1..f13 and taking a word slot
 * each; CGPoint/CGSize/CGRect by value are passed as words in GPRs; structures are returned through
 * a hidden pointer in r3. */
#include "qd.h"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define A(i) qd_arg(q, i)
#define F(i) ((float)qd_farg(q, i))
#define RET(v) qd_ret(q, (uint32_t)(v))
#define FOURCC(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

enum { noErr = 0, paramErr = -50 };
static float wf(uint32_t w) { float f; memcpy(&f, &w, 4); return f; }
static uint32_t fw(float f) { uint32_t w; memcpy(&w, &f, 4); return w; }
static float rdf(qd_t *q, uint32_t a) { return wf(qd_r32(q, a)); }
static void wrf(qd_t *q, uint32_t a, float f) { qd_w32(q, a, fw(f)); }

/* ---- objects: a PowerPC block { magic, kind, index } pointing at a host record ---- */
#define CG_MAGIC FOURCC('Q', 'C', 'G', 'O')
enum { K_CTX = 1, K_PATH, K_CS, K_IMAGE, K_PROVIDER, K_FUNCTION, K_SHADING, K_PATTERN, K_FONT, K_COLOR };
#define MAXOBJ 8192
static void *objs[MAXOBJ];
static uint8_t kinds[MAXOBJ];

static uint32_t new_handle(qd_t *q, int kind, void *rec)
{
    int i;
    for (i = 1; i < MAXOBJ && objs[i]; i++) ;
    if (i == MAXOBJ) {
        static int told;
        if (!told++) {                       /* once: which kind fills the table */
            int n[16] = { 0 };
            for (int k = 1; k < MAXOBJ; k++) n[kinds[k] & 15]++;
            fprintf(stderr, "qrx-darwin: CG object table full (ctx %d path %d cs %d image %d provider %d function %d shading %d pattern %d font %d color %d)\n",
                    n[K_CTX], n[K_PATH], n[K_CS], n[K_IMAGE], n[K_PROVIDER], n[K_FUNCTION], n[K_SHADING], n[K_PATTERN], n[K_FONT], n[K_COLOR]);
        }
        return 0;
    }
    objs[i] = rec;
    kinds[i] = (uint8_t)kind;
    uint32_t h = qd_malloc(q, 16);
    qd_w32(q, h, CG_MAGIC);
    qd_w32(q, h + 4, (uint32_t)kind);
    qd_w32(q, h + 8, (uint32_t)i);
    qd_w32(q, h + 12, 1);
    return h;
}
static void *get(qd_t *q, uint32_t h, int kind)
{
    if (!h || h >= QD_SPACE - 16 || qd_r32(q, h) != CG_MAGIC) return NULL;
    uint32_t i = qd_r32(q, h + 8);
    if (i >= MAXOBJ || kinds[i] != kind) return NULL;
    return objs[i];
}
static void drop(qd_t *q, uint32_t h)
{
    if (!h || h >= QD_SPACE - 16 || qd_r32(q, h) != CG_MAGIC) return;
    uint32_t i = qd_r32(q, h + 8);
    if (i < MAXOBJ) { objs[i] = NULL; kinds[i] = 0; }
    qd_w32(q, h, 0);
    qd_free(q, h);
}
static int retain_count(qd_t *q, uint32_t h, int d)
{
    if (!h || h >= QD_SPACE - 16 || qd_r32(q, h) != CG_MAGIC) return 1;
    int n = (int)qd_r32(q, h + 12) + d;
    qd_w32(q, h + 12, (uint32_t)n);
    return n;
}

/* ---- transforms ---- */
typedef struct { double a, b, c, d, tx, ty; } xf_t;
static const xf_t ident = { 1, 0, 0, 1, 0, 0 };
static xf_t xf_mul(xf_t m, xf_t n)      /* m then n */
{
    xf_t r = { m.a * n.a + m.b * n.c, m.a * n.b + m.b * n.d, m.c * n.a + m.d * n.c, m.c * n.b + m.d * n.d,
               m.tx * n.a + m.ty * n.c + n.tx, m.tx * n.b + m.ty * n.d + n.ty };
    return r;
}
static void xf_apply(const xf_t *m, double x, double y, double *ox, double *oy)
{
    *ox = m->a * x + m->c * y + m->tx;
    *oy = m->b * x + m->d * y + m->ty;
}
static int xf_invert(xf_t m, xf_t *r)
{
    double det = m.a * m.d - m.b * m.c;
    if (fabs(det) < 1e-12) return 0;
    r->a = m.d / det; r->b = -m.b / det; r->c = -m.c / det; r->d = m.a / det;
    r->tx = -(m.tx * r->a + m.ty * r->c);
    r->ty = -(m.tx * r->b + m.ty * r->d);
    return 1;
}
static xf_t xf_read(qd_t *q, uint32_t a)
{
    xf_t m = { rdf(q, a), rdf(q, a + 4), rdf(q, a + 8), rdf(q, a + 12), rdf(q, a + 16), rdf(q, a + 20) };
    return m;
}
static void xf_write(qd_t *q, uint32_t a, xf_t m)
{
    if (!a) return;
    wrf(q, a, (float)m.a); wrf(q, a + 4, (float)m.b); wrf(q, a + 8, (float)m.c);
    wrf(q, a + 12, (float)m.d); wrf(q, a + 16, (float)m.tx); wrf(q, a + 20, (float)m.ty);
}

/* ---- paths: flattened sub-paths of points ---- */
typedef struct { double x, y; } pt_t;
typedef struct {
    pt_t *p; int n, cap;
    int *start; int ns, scap;          /* sub-path starts */
    uint8_t *closed;
    double cx, cy, sx, sy; int has_cur;
} path_t;
static void path_clear(path_t *p) { p->n = 0; p->ns = 0; p->has_cur = 0; }
static void path_free(path_t *p) { free(p->p); free(p->start); free(p->closed); memset(p, 0, sizeof *p); }
static void path_pt(path_t *p, double x, double y)
{
    if (p->n == p->cap) { p->cap = p->cap ? p->cap * 2 : 64; p->p = realloc(p->p, sizeof(pt_t) * p->cap); }
    p->p[p->n].x = x; p->p[p->n].y = y; p->n++;
    p->cx = x; p->cy = y; p->has_cur = 1;
}
static void path_move(path_t *p, double x, double y)
{
    if (p->ns && p->start[p->ns - 1] == p->n - 1 && p->n) {   /* a lone moveto is replaced */
        p->n--;
    } else {
        if (p->ns == p->scap) {
            p->scap = p->scap ? p->scap * 2 : 16;
            p->start = realloc(p->start, sizeof(int) * p->scap);
            p->closed = realloc(p->closed, p->scap);
        }
        p->ns++;
    }
    p->start[p->ns - 1] = p->n;
    p->closed[p->ns - 1] = 0;
    path_pt(p, x, y);
    p->sx = x; p->sy = y;
}
static void path_line(path_t *p, double x, double y)
{
    if (!p->has_cur || !p->ns) path_move(p, x, y);
    else path_pt(p, x, y);
}
static void path_close(path_t *p)
{
    if (!p->ns) return;
    p->closed[p->ns - 1] = 1;
    p->cx = p->sx; p->cy = p->sy;
    /* the next segment starts a new sub-path at the start point */
    path_move(p, p->sx, p->sy);
}
static int flat_steps(double len) { int n = (int)(len / 2.0) + 2; return n > 256 ? 256 : n; }
static void path_curve(path_t *p, double x1, double y1, double x2, double y2, double x3, double y3)
{
    if (!p->has_cur) path_move(p, x1, y1);
    double x0 = p->cx, y0 = p->cy;
    double len = hypot(x1 - x0, y1 - y0) + hypot(x2 - x1, y2 - y1) + hypot(x3 - x2, y3 - y2);
    int n = flat_steps(len);
    for (int i = 1; i <= n; i++) {
        double t = (double)i / n, u = 1 - t;
        double x = u * u * u * x0 + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3;
        double y = u * u * u * y0 + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3;
        path_pt(p, x, y);
    }
}
static void path_quad(path_t *p, double x1, double y1, double x2, double y2)
{
    if (!p->has_cur) path_move(p, x1, y1);
    double x0 = p->cx, y0 = p->cy;
    path_curve(p, x0 + 2.0 / 3 * (x1 - x0), y0 + 2.0 / 3 * (y1 - y0), x2 + 2.0 / 3 * (x1 - x2), y2 + 2.0 / 3 * (y1 - y2), x2, y2);
}
/* an arc in user space through the transform m */
static void path_arc(path_t *p, const xf_t *m, double cx, double cy, double r, double a0, double a1, int clockwise)
{
    double sweep = a1 - a0;
    if (clockwise) { while (sweep > 0) sweep -= 2 * M_PI; if (sweep < -2 * M_PI) sweep = -2 * M_PI; }
    else { while (sweep < 0) sweep += 2 * M_PI; if (sweep > 2 * M_PI) sweep = 2 * M_PI; }
    double scale = sqrt(fabs(m->a * m->d - m->b * m->c));
    int n = flat_steps(fabs(sweep) * r * scale);
    for (int i = 0; i <= n; i++) {
        double a = a0 + sweep * i / n, x, y;
        xf_apply(m, cx + r * cos(a), cy + r * sin(a), &x, &y);
        if (i == 0) path_line(p, x, y); else path_pt(p, x, y);
    }
}
static void path_append(path_t *dst, const path_t *src, const xf_t *m)
{
    for (int s = 0; s < src->ns; s++) {
        int a = src->start[s], b = s + 1 < src->ns ? src->start[s + 1] : src->n;
        for (int i = a; i < b; i++) {
            double x, y;
            xf_apply(m, src->p[i].x, src->p[i].y, &x, &y);
            if (i == a) path_move(dst, x, y); else path_pt(dst, x, y);
        }
        if (src->closed[s]) dst->closed[dst->ns - 1] = 1;
    }
}
static void path_rect(path_t *p, const xf_t *m, double x, double y, double w, double h)
{
    double px, py;
    xf_apply(m, x, y, &px, &py); path_move(p, px, py);
    xf_apply(m, x + w, y, &px, &py); path_pt(p, px, py);
    xf_apply(m, x + w, y + h, &px, &py); path_pt(p, px, py);
    xf_apply(m, x, y + h, &px, &py); path_pt(p, px, py);
    path_close(p);
}

/* ---- colour spaces, functions, shadings, patterns, images ---- */
typedef struct { int ncomp; int pattern; } cs_t;
typedef struct { uint32_t info, evaluate, release; int in, out; float lut[256][4]; int sampled; float d0, d1; } fn_t;
typedef struct { int radial; double x0, y0, r0, x1, y1, r1; uint32_t fn; int ext0, ext1; int ncomp; } shading_t;
typedef struct { uint32_t info, draw; xf_t m; double bx, by, bw, bh, xs, ys; int colored;
                 uint8_t *tile; int tw, th; } pattern_t;
typedef struct { uint32_t info, data, size, release, get_bytes, direct; int pos64; } provider_t;
typedef struct {
    int w, h, bpc, bpp, bpr; uint32_t info; int ncomp; int mask; int interp;
    uint8_t *pix;      /* converted to premultiplied RGBA, 4 bytes per pixel */
    uint32_t provider;
    uint32_t live;     /* caller-owned bytes (CGDataProviderCreateWithData): Quartz reads them at draw time */
    uint64_t sum;      /* their hash at the last conversion */
    int dumped;
} image_t;

/* ---- graphics state and contexts ---- */
typedef struct { float r, g, b, a; } rgba_t;
typedef struct {
    xf_t ctm;
    rgba_t fill, stroke;
    int fill_ncomp, stroke_ncomp;
    uint32_t fill_pattern, stroke_pattern;     /* handles */
    double line_width, alpha;
    int cap, join;
    uint8_t *clip;                             /* NULL: whole bitmap; else w*h coverage */
    int interp;
    /* text */
    double font_size, char_spacing, tx, ty; xf_t text_matrix; uint32_t font; int text_mode;
    int antialias;
} gstate_t;
typedef struct {
    uint8_t *base_host;     /* host address of the first byte (PowerPC memory) */
    uint32_t base;          /* PowerPC address */
    int w, h, bpr, bpp;     /* bytes per pixel 4, 2 or 1 */
    int ao, ro, go, bo;     /* byte offsets in a 4-byte pixel, -1 for none */
    int has_alpha, premul, gray;
    int owns;               /* buffer allocated here */
    uint32_t port;          /* QuickDraw port, for QDEndCGContext */
    gstate_t gs;
    gstate_t *stack; int nstack, cstack;
    path_t path;
    int dirty;
} ctx_t;

static void gs_copy(gstate_t *d, const gstate_t *s, int w, int h)
{
    *d = *s;
    if (s->clip) { d->clip = malloc((size_t)w * h); memcpy(d->clip, s->clip, (size_t)w * h); }
}
static void gs_init(gstate_t *g)
{
    memset(g, 0, sizeof *g);
    g->ctm = ident;
    g->fill.a = g->stroke.a = 1;
    g->fill_ncomp = g->stroke_ncomp = 3;
    g->line_width = 1;
    g->alpha = 1;
    g->text_matrix = ident;
    g->font_size = 12;
    g->antialias = 1;
    g->interp = 1;
}

/* bitmapInfo: alpha info in the low bits, byte order in 0x7000 */
static void set_format(ctx_t *c, int bpc, int bpp, uint32_t info, int ncomp)
{
    int alpha = info & 0x1F, order = (info >> 12) & 7;
    c->bpp = bpp / 8;
    c->ao = c->ro = c->go = c->bo = -1;
    c->gray = ncomp == 1;
    if (c->bpp == 1) { c->gray = 1; c->has_alpha = alpha == 7; return; }   /* gray or alpha-only */
    if (c->bpp == 2) { c->ro = 0; return; }                                /* 16-bit xRGB 1555 */
    int first = alpha == 2 || alpha == 4 || alpha == 6;                    /* PremultipliedFirst, First, NoneSkipFirst */
    c->has_alpha = alpha >= 1 && alpha <= 4;
    c->premul = alpha == 1 || alpha == 2;
    int o[4];
    if (first) { o[0] = 0; o[1] = 1; o[2] = 2; o[3] = 3; } else { o[0] = 3; o[1] = 0; o[2] = 1; o[3] = 2; }  /* A,R,G,B */
    if (order == 2) for (int i = 0; i < 4; i++) o[i] = 3 - o[i];                                         /* 32Little */
    c->ao = o[0]; c->ro = o[1]; c->go = o[2]; c->bo = o[3];
    (void)bpc;
}

/* read/write a pixel as premultiplied floats */
static inline void px_get(const ctx_t *c, uint8_t *p, float *r, float *g, float *b, float *a)
{
    if (c->bpp == 4) {
        float al = c->ao >= 0 && c->has_alpha ? p[c->ao] / 255.f : 1.f;
        *r = p[c->ro] / 255.f; *g = p[c->go] / 255.f; *b = p[c->bo] / 255.f; *a = al;
        if (c->has_alpha && !c->premul) { *r *= al; *g *= al; *b *= al; }
    } else if (c->bpp == 2) {
        unsigned v = (unsigned)p[0] << 8 | p[1];
        *r = ((v >> 10) & 31) / 31.f; *g = ((v >> 5) & 31) / 31.f; *b = (v & 31) / 31.f; *a = 1;
    } else {
        if (c->has_alpha) { *a = p[0] / 255.f; *r = *g = *b = 0; }
        else { *r = *g = *b = p[0] / 255.f; *a = 1; }
    }
}
static inline uint8_t u8(float v) { return v <= 0 ? 0 : v >= 1 ? 255 : (uint8_t)(v * 255.f + 0.5f); }
static inline void px_put(const ctx_t *c, uint8_t *p, float r, float g, float b, float a)
{
    if (c->bpp == 4) {
        if (c->has_alpha) {
            if (!c->premul && a > 0) { r /= a; g /= a; b /= a; }
            p[c->ao] = u8(a);
        } else if (c->ao >= 0) p[c->ao] = 255;
        p[c->ro] = u8(r); p[c->go] = u8(g); p[c->bo] = u8(b);
    } else if (c->bpp == 2) {
        unsigned v = (unsigned)(u8(r) >> 3) << 10 | (unsigned)(u8(g) >> 3) << 5 | (u8(b) >> 3) | 0x8000;
        p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v;
    } else {
        if (c->has_alpha) p[0] = u8(a);
        else p[0] = u8(0.299f * r + 0.587f * g + 0.114f * b);
    }
}

/* ---- sources ---- */
typedef struct {
    int kind;            /* 0 solid, 1 image, 2 shading, 3 pattern tile */
    rgba_t col;          /* premultiplied */
    image_t *img; xf_t inv; int interp;
    shading_t *sh; fn_t *fn;
    pattern_t *pat;
    double alpha;
} src_t;
static void src_sample(const src_t *s, double x, double y, float o[4])
{
    switch (s->kind) {
    case 0: o[0] = s->col.r; o[1] = s->col.g; o[2] = s->col.b; o[3] = s->col.a; return;
    case 1: {
        double u, v;
        xf_apply(&s->inv, x, y, &u, &v);       /* image unit square, v up */
        const image_t *im = s->img;
        double fx = u * im->w - 0.5, fy = (1 - v) * im->h - 0.5;
        if (!s->interp) {
            int ix = (int)floor(fx + 0.5), iy = (int)floor(fy + 0.5);
            if (ix < 0) ix = 0; if (iy < 0) iy = 0; if (ix >= im->w) ix = im->w - 1; if (iy >= im->h) iy = im->h - 1;
            const uint8_t *p = im->pix + ((size_t)iy * im->w + ix) * 4;
            for (int k = 0; k < 4; k++) o[k] = p[k] / 255.f;
        } else {
            int x0 = (int)floor(fx), y0 = (int)floor(fy);
            double ax = fx - x0, ay = fy - y0;
            float acc[4] = { 0, 0, 0, 0 };
            for (int j = 0; j < 2; j++)
                for (int i = 0; i < 2; i++) {
                    int xi = x0 + i, yi = y0 + j;
                    if (xi < 0) xi = 0; if (yi < 0) yi = 0; if (xi >= im->w) xi = im->w - 1; if (yi >= im->h) yi = im->h - 1;
                    double wgt = (i ? ax : 1 - ax) * (j ? ay : 1 - ay);
                    const uint8_t *p = im->pix + ((size_t)yi * im->w + xi) * 4;
                    for (int k = 0; k < 4; k++) acc[k] += (float)(p[k] * wgt);
                }
            for (int k = 0; k < 4; k++) o[k] = acc[k] / 255.f;
        }
        return;
    }
    case 2: {
        const shading_t *sh = s->sh;
        double u, v, t;
        xf_apply(&s->inv, x, y, &u, &v);
        if (!sh->radial) {
            double dx = sh->x1 - sh->x0, dy = sh->y1 - sh->y0, l2 = dx * dx + dy * dy;
            t = l2 > 0 ? ((u - sh->x0) * dx + (v - sh->y0) * dy) / l2 : 0;
        } else {
            double d = hypot(u - sh->x1, v - sh->y1), d0 = hypot(u - sh->x0, v - sh->y0);
            double rr = sh->r1 - sh->r0;
            t = sh->r1 > 0 ? (d - sh->r0) / (rr ? rr : 1) : 0;
            (void)d0;
        }
        if ((t < 0 && !sh->ext0) || (t > 1 && !sh->ext1)) { o[0] = o[1] = o[2] = o[3] = 0; return; }
        if (t < 0) t = 0; if (t > 1) t = 1;
        const float *c = s->fn->lut[(int)(t * 255 + 0.5)];
        o[3] = c[3]; o[0] = c[0] * c[3]; o[1] = c[1] * c[3]; o[2] = c[2] * c[3];
        return;
    }
    case 3: {
        const pattern_t *pt = s->pat;
        double u, v;
        xf_apply(&s->inv, x, y, &u, &v);       /* pattern space */
        double fx = fmod(u - pt->bx, pt->xs ? pt->xs : pt->bw), fy = fmod(v - pt->by, pt->ys ? pt->ys : pt->bh);
        if (fx < 0) fx += pt->xs ? pt->xs : pt->bw;
        if (fy < 0) fy += pt->ys ? pt->ys : pt->bh;
        int ix = (int)(fx * pt->tw / (pt->bw > 0 ? pt->bw : 1)), iy = pt->th - 1 - (int)(fy * pt->th / (pt->bh > 0 ? pt->bh : 1));
        if (ix < 0 || iy < 0 || ix >= pt->tw || iy >= pt->th || !pt->tile) { o[0] = o[1] = o[2] = o[3] = 0; return; }
        const uint8_t *p = pt->tile + ((size_t)iy * pt->tw + ix) * 4;
        for (int k = 0; k < 4; k++) o[k] = p[k] / 255.f;
        return;
    }
    }
}

/* ---- rasteriser ---- */
typedef struct { double x0, y0, x1, y1; int dir; } edge_t;
#define SUB 4
static int edge_cmp(const void *a, const void *b)
{
    double d = ((const edge_t *)a)->y0 - ((const edge_t *)b)->y0;
    return d < 0 ? -1 : d > 0;
}
static int dbl_cmp(const void *a, const void *b)
{
    double d = *(const double *)a - *(const double *)b;
    return d < 0 ? -1 : d > 0;
}
/* coverage of the path in device space (y up) as a w*h mask (y down rows) */
typedef void (*span_fn)(ctx_t *c, int y, int x0, int x1, const float *cov, void *arg);
static void raster(ctx_t *c, const path_t *p, int evenodd, span_fn fn, void *arg)
{
    int W = c->w, H = c->h;
    if (!p->n || W <= 0 || H <= 0) return;
    int ne = 0, cap = p->n + p->ns + 4;
    edge_t *e = malloc(sizeof(edge_t) * cap);
    double miny = 1e30, maxy = -1e30, minx = 1e30, maxx = -1e30;
    for (int s = 0; s < p->ns; s++) {
        int a = p->start[s], b = s + 1 < p->ns ? p->start[s + 1] : p->n;
        if (b - a < 2) continue;
        for (int i = a; i < b; i++) {
            const pt_t *u = &p->p[i], *v = &p->p[i + 1 < b ? i + 1 : a];   /* fills close implicitly */
            double y0 = H - u->y, y1 = H - v->y;
            if (u->x < minx) minx = u->x; if (u->x > maxx) maxx = u->x;
            if (y0 == y1) continue;
            if (ne == cap) { cap *= 2; e = realloc(e, sizeof(edge_t) * cap); }
            if (y0 < y1) { e[ne].x0 = u->x; e[ne].y0 = y0; e[ne].x1 = v->x; e[ne].y1 = y1; e[ne].dir = 1; }
            else { e[ne].x0 = v->x; e[ne].y0 = y1; e[ne].x1 = u->x; e[ne].y1 = y0; e[ne].dir = -1; }
            if (e[ne].y0 < miny) miny = e[ne].y0;
            if (e[ne].y1 > maxy) maxy = e[ne].y1;
            ne++;
        }
    }
    if (!ne) { free(e); return; }
    qsort(e, ne, sizeof *e, edge_cmp);
    int ya = (int)floor(miny), yb = (int)ceil(maxy);
    if (ya < 0) ya = 0; if (yb > H) yb = H;
    int xa = (int)floor(minx), xb = (int)ceil(maxx) + 1;
    if (xa < 0) xa = 0; if (xb > W) xb = W;
    if (xa >= xb) { free(e); return; }
    float *cov = calloc((size_t)W + 2, sizeof(float));
    float *dlt = calloc((size_t)W + 2, sizeof(float));
    int *act = malloc(sizeof(int) * ne), nact = 0, next = 0;
    double *xs = malloc(sizeof(double) * ne * 2);
    int *ds = malloc(sizeof(int) * ne * 2);
    for (int y = ya; y < yb; y++) {
        int any = 0;
        for (int sub = 0; sub < SUB; sub++) {
            double sy = y + (sub + 0.5) / SUB;
            while (next < ne && e[next].y0 <= sy) act[nact++] = next++;
            int nx = 0;
            for (int i = 0; i < nact; i++) {
                edge_t *g = &e[act[i]];
                if (g->y1 <= sy) { act[i--] = act[--nact]; continue; }
                if (g->y0 > sy) continue;
                xs[nx] = g->x0 + (g->x1 - g->x0) * (sy - g->y0) / (g->y1 - g->y0);
                ds[nx] = g->dir;
                nx++;
            }
            if (nx < 2) continue;
            /* sort crossings with their directions */
            for (int i = 1; i < nx; i++) {
                double xv = xs[i]; int dv = ds[i], j = i - 1;
                while (j >= 0 && xs[j] > xv) { xs[j + 1] = xs[j]; ds[j + 1] = ds[j]; j--; }
                xs[j + 1] = xv; ds[j + 1] = dv;
            }
            int wind = 0;
            for (int i = 0; i < nx - 1; i++) {
                wind += ds[i];
                int in = evenodd ? (wind & 1) : wind != 0;
                if (!in) continue;
                double x0 = xs[i], x1 = xs[i + 1];
                if (x0 < 0) x0 = 0; if (x1 > W) x1 = W;
                if (x1 <= x0) continue;
                const float k = 1.f / SUB;
                int i0 = (int)x0, i1 = (int)x1;
                if (i0 == i1) cov[i0] += (float)(x1 - x0) * k;
                else {
                    cov[i0] += (float)(i0 + 1 - x0) * k;
                    dlt[i0 + 1] += k;
                    dlt[i1] -= k;
                    if (i1 < W) cov[i1] += (float)(x1 - i1) * k;
                }
                any = 1;
            }
        }
        if (!any) continue;
        float run = 0;
        for (int x = xa; x < xb; x++) { run += dlt[x]; cov[x] += run; dlt[x] = 0; }
        dlt[xb] = 0; dlt[xb + 1 < W + 2 ? xb + 1 : W + 1] = 0;
        if (!c->gs.antialias)
            for (int x = xa; x < xb; x++) cov[x] = cov[x] >= 0.5f ? 1.f : 0.f;
        fn(c, y, xa, xb, cov, arg);
        memset(cov + xa, 0, sizeof(float) * (xb - xa));
    }
    free(cov); free(dlt); free(act); free(xs); free(ds); free(e);
}

/* painting spans through the clip with a source */
static void paint_span(ctx_t *c, int y, int x0, int x1, const float *cov, void *arg)
{
    const src_t *s = arg;
    uint8_t *row = c->base_host + (size_t)y * c->bpr;
    const uint8_t *clip = c->gs.clip ? c->gs.clip + (size_t)y * c->w : NULL;
    float alpha = (float)s->alpha;
    for (int x = x0; x < x1; x++) {
        float k = cov[x];
        if (k <= 0) continue;
        if (k > 1) k = 1;
        if (clip) { k *= clip[x] / 255.f; if (k <= 0) continue; }
        k *= alpha;
        float sc[4] = { 0, 0, 0, 0 };
        src_sample(s, x + 0.5, c->h - (y + 0.5), sc);
        if (sc[3] <= 0 && s->kind != 0) continue;
        uint8_t *p = row + (size_t)x * c->bpp;
        float r, g, b, a;
        px_get(c, p, &r, &g, &b, &a);
        float sa = sc[3] * k, inv = 1 - sa;
        r = sc[0] * k + r * inv; g = sc[1] * k + g * inv; b = sc[2] * k + b * inv; a = sa + a * inv;
        px_put(c, p, r, g, b, a);
    }
    c->dirty = 1;
}
/* clipping: the new clip is the old one times the coverage */
typedef struct { uint8_t *m; } clip_arg_t;
static void clip_span(ctx_t *c, int y, int x0, int x1, const float *cov, void *arg)
{
    uint8_t *m = ((clip_arg_t *)arg)->m + (size_t)y * c->w;
    for (int x = x0; x < x1; x++) { float k = cov[x]; m[x] = u8(k > 1 ? 1 : k); }
}
static void clip_to_path(ctx_t *c, const path_t *p, int evenodd)
{
    size_t n = (size_t)c->w * c->h;
    clip_arg_t ca = { calloc(n, 1) };
    raster(c, p, evenodd, clip_span, &ca);
    if (c->gs.clip) {
        for (size_t i = 0; i < n; i++) ca.m[i] = (uint8_t)((ca.m[i] * c->gs.clip[i] + 127) / 255);
        free(c->gs.clip);
    }
    c->gs.clip = ca.m;
}

/* strokes: each segment a quad, each joint a small polygon, all with positive winding */
static void add_poly(path_t *o, const double *xy, int n)
{
    double area = 0;
    for (int i = 0; i < n; i++) { int j = (i + 1) % n; area += xy[2 * i] * xy[2 * j + 1] - xy[2 * j] * xy[2 * i + 1]; }
    path_move(o, xy[area >= 0 ? 0 : 2 * (n - 1)], xy[area >= 0 ? 1 : 2 * (n - 1) + 1]);
    for (int k = 1; k < n; k++) { int i = area >= 0 ? k : n - 1 - k; path_pt(o, xy[2 * i], xy[2 * i + 1]); }
    o->closed[o->ns - 1] = 1;
    o->has_cur = 0;
}
static void stroke_path(ctx_t *c, const path_t *p, path_t *o)
{
    double hw = c->gs.line_width * sqrt(fabs(c->gs.ctm.a * c->gs.ctm.d - c->gs.ctm.b * c->gs.ctm.c)) / 2;
    if (hw < 0.5) hw = 0.5;
    for (int s = 0; s < p->ns; s++) {
        int a = p->start[s], b = s + 1 < p->ns ? p->start[s + 1] : p->n;
        int n = b - a, closed = p->closed[s];
        if (n < 2) continue;
        int segs = closed ? n : n - 1;
        for (int i = 0; i < segs; i++) {
            const pt_t *u = &p->p[a + i], *v = &p->p[a + (i + 1) % n];
            double dx = v->x - u->x, dy = v->y - u->y, l = hypot(dx, dy);
            if (l < 1e-9) continue;
            double nx = -dy / l * hw, ny = dx / l * hw;
            double ex = 0, ey = 0;
            if (c->gs.cap == 2 && !closed) { ex = dx / l * hw; ey = dy / l * hw; }   /* square caps */
            double sx0 = (i == 0) ? ex : 0, sy0 = (i == 0) ? ey : 0;
            double sx1 = (i == segs - 1) ? ex : 0, sy1 = (i == segs - 1) ? ey : 0;
            double q4[8] = { u->x + nx - sx0, u->y + ny - sy0, v->x + nx + sx1, v->y + ny + sy1,
                             v->x - nx + sx1, v->y - ny + sy1, u->x - nx - sx0, u->y - ny - sy0 };
            add_poly(o, q4, 4);
            int joint = closed || i < segs - 1;
            if (joint || c->gs.cap == 1) {
                if (!joint && i != segs - 1 && i != 0) continue;
                /* round joint/cap at v (and at u for the first segment with round caps) */
                for (int end = 0; end < 2; end++) {
                    const pt_t *at = end ? v : u;
                    if (end == 0 && !(i == 0 && c->gs.cap == 1 && !closed)) continue;
                    if (end == 1 && !joint && c->gs.cap != 1) continue;
                    double oc[16];
                    for (int k = 0; k < 8; k++) {
                        double ang = k * M_PI / 4;
                        oc[2 * k] = at->x + hw * cos(ang);
                        oc[2 * k + 1] = at->y + hw * sin(ang);
                    }
                    add_poly(o, oc, 8);
                }
            }
        }
    }
}

/* ---- contexts ---- */
static ctx_t *ctx_new(uint8_t *host, uint32_t base, int w, int h, int bpr)
{
    ctx_t *c = calloc(1, sizeof *c);
    c->base_host = host; c->base = base; c->w = w; c->h = h; c->bpr = bpr;
    gs_init(&c->gs);
    return c;
}
static void ctx_free(ctx_t *c)
{
    free(c->gs.clip);
    for (int i = 0; i < c->nstack; i++) free(c->stack[i].clip);
    free(c->stack);
    path_free(&c->path);
    free(c);
}
static ctx_t *C(qd_t *q, uint32_t h) { return get(q, h, K_CTX); }

static void fill_with(ctx_t *c, const path_t *p, int evenodd, src_t *s) { raster(c, p, evenodd, paint_span, s); }
static void solid(src_t *s, const rgba_t *col, double alpha)
{
    memset(s, 0, sizeof *s);
    s->col.r = col->r * col->a; s->col.g = col->g * col->a; s->col.b = col->b * col->a; s->col.a = col->a;
    s->alpha = alpha;
}
static void pattern_tile(qd_t *q, pattern_t *pt, const ctx_t *c);
static void source_for(qd_t *q, ctx_t *c, int stroke, src_t *s)
{
    uint32_t ph = stroke ? c->gs.stroke_pattern : c->gs.fill_pattern;
    pattern_t *pt = ph ? get(q, ph, K_PATTERN) : NULL;
    if (pt) {
        memset(s, 0, sizeof *s);
        s->kind = 3; s->pat = pt; s->alpha = c->gs.alpha;
        pattern_tile(q, pt, c);
        /* pattern space -> device: the pattern matrix (base space is the default user space) */
        xf_t m = pt->m;
        if (!xf_invert(m, &s->inv)) s->kind = 0;
        return;
    }
    solid(s, stroke ? &c->gs.stroke : &c->gs.fill, c->gs.alpha);
}

/* ---- the API ---- */
/* CGColorSpace */
static uint32_t cs_rgb, cs_gray;
static uint32_t new_cs(qd_t *q, int ncomp, int pattern)
{
    cs_t *s = calloc(1, sizeof *s);
    s->ncomp = ncomp; s->pattern = pattern;
    return new_handle(q, K_CS, s);
}
static void f_CGColorSpaceCreateDeviceRGB(qd_t *q) { if (!cs_rgb) cs_rgb = new_cs(q, 3, 0); RET(cs_rgb); }
static void f_CGColorSpaceCreateDeviceGray(qd_t *q) { if (!cs_gray) cs_gray = new_cs(q, 1, 0); RET(cs_gray); }
static void f_CGColorSpaceCreateWithName(qd_t *q)
{
    const char *n = qd_cf_cstr(q, A(0));
    if (n && strstr(n, "Gray")) f_CGColorSpaceCreateDeviceGray(q); else f_CGColorSpaceCreateDeviceRGB(q);
}
static void f_CGColorSpaceCreatePattern(qd_t *q) { RET(new_cs(q, 0, 1)); }
static void f_CGColorSpaceGetNumberOfComponents(qd_t *q) { cs_t *s = get(q, A(0), K_CS); RET(s ? s->ncomp : 3); }
static void f_CGColorSpaceRelease(qd_t *q) { (void)q; }
static void f_CGColorSpaceRetain(qd_t *q) { RET(A(0)); }

/* CGBitmapContextCreate(data, width, height, bitsPerComponent, bytesPerRow, colorspace, bitmapInfo) */
static void f_CGBitmapContextCreate(qd_t *q)
{
    uint32_t data = A(0), w = A(1), h = A(2), bpc = A(3), bpr = A(4), info = A(6);
    cs_t *cs = get(q, A(5), K_CS);
    int ncomp = cs ? cs->ncomp : 0;                         /* NULL colour space: alpha only */
    if (!w || !h || w > 16384 || h > 16384) { RET(0); return; }
    int bpp = ncomp == 1 && (info & 0x1F) == 0 ? 8 : ncomp == 0 ? 8 : (int)(bpc == 5 ? 16 : 32);
    if (!bpr) bpr = (w * bpp / 8 + 15) & ~15u;
    int owns = 0;
    if (!data) { data = qd_malloc(q, bpr * h); memset(qd_ptr(q, data), 0, bpr * h); owns = 1; }
    ctx_t *c = ctx_new(qd_ptr(q, data), data, (int)w, (int)h, (int)bpr);
    c->owns = owns;
    if (ncomp == 0) info = 7;                               /* kCGImageAlphaOnly */
    set_format(c, (int)bpc, bpp, info, ncomp);
    RET(new_handle(q, K_CTX, c));
}
static void f_CGBitmapContextGetData(qd_t *q) { ctx_t *c = C(q, A(0)); RET(c ? c->base : 0); }
static void f_CGBitmapContextGetWidth(qd_t *q) { ctx_t *c = C(q, A(0)); RET(c ? c->w : 0); }
static void f_CGBitmapContextGetHeight(qd_t *q) { ctx_t *c = C(q, A(0)); RET(c ? c->h : 0); }
static void f_CGBitmapContextGetBytesPerRow(qd_t *q) { ctx_t *c = C(q, A(0)); RET(c ? c->bpr : 0); }
static void f_CGBitmapContextGetBitsPerPixel(qd_t *q) { ctx_t *c = C(q, A(0)); RET(c ? c->bpp * 8 : 0); }
static void f_CGBitmapContextGetBitsPerComponent(qd_t *q) { ctx_t *c = C(q, A(0)); RET(c ? (c->bpp == 2 ? 5 : 8) : 0); }

static int trace_ui = -1;
#define TUI (trace_ui < 0 ? (trace_ui = getenv("QRX_DARWIN_TRACE_UI") != NULL) : trace_ui)
#define TRECT(nm, c, X_, Y_, W_, H_) do { if (TUI) fprintf(stderr, "qrx-darwin: %s %g,%g %gx%g ctm %g %g %g %g %g %g dev %dx%d\n", nm, X_, Y_, W_, H_, \
        (c)->gs.ctm.a, (c)->gs.ctm.b, (c)->gs.ctm.c, (c)->gs.ctm.d, (c)->gs.ctm.tx, (c)->gs.ctm.ty, (c)->w, (c)->h); } while (0)
/* QuickDraw ports: a context over the port's pixel map, origin at its bottom left */
int qd_port_size(qd_t *q, uint32_t port, int *w, int *h);
int qd_port_rect(qd_t *q, uint32_t port, int *t, int *l, int *b, int *r);
static uint32_t ctx_for_port(qd_t *q, uint32_t port)
{
    int w, h;
    if (!qd_port_size(q, port, &w, &h) || w <= 0 || h <= 0) return 0;
    uint32_t pmh = qd_r32(q, port + 4), pm = pmh ? qd_r32(q, pmh) : 0;
    if (!pm) return 0;
    uint32_t base = qd_r32(q, pm);
    int bpr = qd_r16(q, pm + 4) & 0x3FFF, depth = qd_r16(q, pm + 32);
    if (!base) return 0;
    ctx_t *c = ctx_new(qd_ptr(q, base), base, w, h, bpr);
    if (TUI) fprintf(stderr, "qrx-darwin: port ctx %x %dx%d bpr %d\n", port, w, h, bpr);
    set_format(c, 8, depth == 16 ? 16 : 32, 6 /* NoneSkipFirst: xRGB */, 3);
    /* the port's origin (SetOrigin) moves the drawing as it moves QuickDraw's: user space keeps its
     * origin at local (0, height), so local y = height - y; the pixels start at the port rectangle */
    int pt, pl, pb, pr;
    if (!getenv("QRX_DARWIN_NO_ORIGIN") && qd_port_rect(q, port, &pt, &pl, &pb, &pr)) { c->gs.ctm.tx = -pl; c->gs.ctm.ty = pt; }
    c->port = port;
    return new_handle(q, K_CTX, c);
}
uint32_t qd_cg_context_for_port(qd_t *q, uint32_t port) { return ctx_for_port(q, port); }
void qd_port_dirty(qd_t *q, uint32_t port);
static void ctx_release(qd_t *q, uint32_t h)
{
    ctx_t *c = C(q, h);
    if (!c) return;
    if (retain_count(q, h, -1) > 0) return;
    if (c->port && c->dirty) qd_port_dirty(q, c->port);
    ctx_free(c);
    drop(q, h);
}
/* QDBeginCGContext(port, CGContextRef *) / QDEndCGContext(port, CGContextRef *) */
static void f_QDBeginCGContext(qd_t *q)
{
    uint32_t c = ctx_for_port(q, A(0));
    if (A(1)) qd_w32(q, A(1), c);
    RET(c ? noErr : paramErr);
}
static void f_QDEndCGContext(qd_t *q)
{
    if (A(1)) { ctx_release(q, qd_r32(q, A(1))); qd_w32(q, A(1), 0); }
    RET(noErr);
}
static void f_CreateCGContextForPort(qd_t *q) { f_QDBeginCGContext(q); }
static void f_CGContextRelease(qd_t *q) { ctx_release(q, A(0)); }
static void f_CGContextRetain(qd_t *q) { retain_count(q, A(0), 1); RET(A(0)); }
/* font rendering switches: our glyphs are always antialiased and whole-pixel positioned */
static void f_CGContextSetShouldAntialiasFonts(qd_t *q) { (void)q; }
static void f_CGContextSetShouldSubpixelPositionFonts(qd_t *q) { (void)q; }
static void f_CGContextSetShouldSubpixelQuantizeFonts(qd_t *q) { (void)q; }
static void f_CGContextSetAllowsFontSmoothing(qd_t *q) { (void)q; }
static void f_CGContextSetAllowsFontSubpixelPositioning(qd_t *q) { (void)q; }
static void f_CGContextSetAllowsFontSubpixelQuantization(qd_t *q) { (void)q; }
/* kCGContextTypeWindow (3) for window ports, kCGContextTypeBitmap (4) otherwise */
static void f_CGContextGetType(qd_t *q) { ctx_t *c = C(q, A(0)); RET(c ? (c->port ? 3 : 4) : 0); }
static void f_CGContextFlush(qd_t *q) { ctx_t *c = C(q, A(0)); if (c && c->port && c->dirty) { qd_port_dirty(q, c->port); c->dirty = 0; } }
static void f_CGContextSynchronize(qd_t *q) { f_CGContextFlush(q); }
static void f_QDFlushPortBuffer(qd_t *q) { qd_port_dirty(q, A(0)); }

/* graphics state */
static void f_CGContextSaveGState(qd_t *q)
{
    ctx_t *c = C(q, A(0));
    if (!c) return;
    if (c->nstack == c->cstack) { c->cstack = c->cstack ? c->cstack * 2 : 8; c->stack = realloc(c->stack, sizeof(gstate_t) * c->cstack); }
    gs_copy(&c->stack[c->nstack++], &c->gs, c->w, c->h);
}
static void f_CGContextRestoreGState(qd_t *q)
{
    ctx_t *c = C(q, A(0));
    if (!c || !c->nstack) return;
    free(c->gs.clip);
    c->gs = c->stack[--c->nstack];
}
static void f_CGContextTranslateCTM(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    xf_t t = { 1, 0, 0, 1, F(0), F(1) };
    c->gs.ctm = xf_mul(t, c->gs.ctm);
}
static void f_CGContextScaleCTM(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    xf_t t = { F(0), 0, 0, F(1), 0, 0 };
    c->gs.ctm = xf_mul(t, c->gs.ctm);
}
static void f_CGContextRotateCTM(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    double a = F(0);
    xf_t t = { cos(a), sin(a), -sin(a), cos(a), 0, 0 };
    c->gs.ctm = xf_mul(t, c->gs.ctm);
}
/* CGContextConcatCTM(ctx, CGAffineTransform) - six floats as words 1..6 */
static xf_t xf_words(qd_t *q, int i)
{
    xf_t m = { wf(A(i)), wf(A(i + 1)), wf(A(i + 2)), wf(A(i + 3)), wf(A(i + 4)), wf(A(i + 5)) };
    return m;
}
static void f_CGContextConcatCTM(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) c->gs.ctm = xf_mul(xf_words(q, 1), c->gs.ctm); }
static void f_CGContextGetCTM(qd_t *q)    /* (ret *, ctx) */
{
    ctx_t *c = C(q, A(1));
    xf_write(q, A(0), c ? c->gs.ctm : ident);
}
/* user space to device space: device space is y-up in pixels too, so it is the CTM (hidden result pointer) */
static void f_CGContextGetUserSpaceToDeviceSpaceTransform(qd_t *q) { f_CGContextGetCTM(q); }
static void f_CGContextSetLineWidth(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) c->gs.line_width = F(0); }
static void f_CGContextSetLineCap(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) c->gs.cap = (int)A(1); }
static void f_CGContextSetLineJoin(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) c->gs.join = (int)A(1); }
static void f_CGContextSetAlpha(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) { double a = F(0); c->gs.alpha = a < 0 ? 0 : a > 1 ? 1 : a; } }
/* compositing operations other than source-over are not modelled; image export is not available */
static void f_CGContextSetCompositeOperation(qd_t *q) { (void)q; }
static void f_CGImageDestinationCreateWithData(qd_t *q) { RET(0); }
static void f_CGImageDestinationAddImage(qd_t *q) { (void)q; }
static void f_CGImageDestinationFinalize(qd_t *q) { RET(0); }
static void f_CGContextSetShouldAntialias(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) c->gs.antialias = (A(1) & 0xFF) != 0; }
static void f_CGContextSetInterpolationQuality(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) c->gs.interp = A(1) != 1; }   /* kCGInterpolationNone */

/* colours */
static void set_rgba(rgba_t *c, float r, float g, float b, float a) { c->r = r; c->g = g; c->b = b; c->a = a; }
static void f_CGContextSetRGBFillColor(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) { set_rgba(&c->gs.fill, F(0), F(1), F(2), F(3)); c->gs.fill_pattern = 0; } }
static void f_CGContextSetRGBStrokeColor(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) { set_rgba(&c->gs.stroke, F(0), F(1), F(2), F(3)); c->gs.stroke_pattern = 0; } }
static void f_CGContextSetGrayFillColor(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) { set_rgba(&c->gs.fill, F(0), F(0), F(0), F(1)); c->gs.fill_pattern = 0; } }
static void f_CGContextSetGrayStrokeColor(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) { set_rgba(&c->gs.stroke, F(0), F(0), F(0), F(1)); c->gs.stroke_pattern = 0; } }
static void cmyk(rgba_t *o, float cc, float m, float y, float k, float a) { set_rgba(o, (1 - cc) * (1 - k), (1 - m) * (1 - k), (1 - y) * (1 - k), a); }
static void f_CGContextSetCMYKFillColor(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) cmyk(&c->gs.fill, F(0), F(1), F(2), F(3), F(4)); }
static void f_CGContextSetCMYKStrokeColor(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) cmyk(&c->gs.stroke, F(0), F(1), F(2), F(3), F(4)); }
static void comps(qd_t *q, uint32_t a, int n, rgba_t *o)
{
    if (!a) return;
    if (n == 1) set_rgba(o, rdf(q, a), rdf(q, a), rdf(q, a), rdf(q, a + 4));
    else set_rgba(o, rdf(q, a), rdf(q, a + 4), rdf(q, a + 8), rdf(q, a + 12));
}
static void f_CGContextSetFillColorSpace(qd_t *q)
{
    ctx_t *c = C(q, A(0)); cs_t *s = get(q, A(1), K_CS);
    if (!c) return;
    c->gs.fill_ncomp = s ? (s->pattern ? 0 : s->ncomp) : 3;
    set_rgba(&c->gs.fill, 0, 0, 0, 1);
    c->gs.fill_pattern = 0;
}
static void f_CGContextSetStrokeColorSpace(qd_t *q)
{
    ctx_t *c = C(q, A(0)); cs_t *s = get(q, A(1), K_CS);
    if (!c) return;
    c->gs.stroke_ncomp = s ? (s->pattern ? 0 : s->ncomp) : 3;
    set_rgba(&c->gs.stroke, 0, 0, 0, 1);
    c->gs.stroke_pattern = 0;
}
static void f_CGContextSetFillColor(qd_t *q) { ctx_t *c = C(q, A(0)); if (c && c->gs.fill_ncomp) comps(q, A(1), c->gs.fill_ncomp, &c->gs.fill); }
static void f_CGContextSetStrokeColor(qd_t *q) { ctx_t *c = C(q, A(0)); if (c && c->gs.stroke_ncomp) comps(q, A(1), c->gs.stroke_ncomp, &c->gs.stroke); }
static void f_CGContextSetFillPattern(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) c->gs.fill_pattern = A(1); }
static void f_CGContextSetStrokePattern(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) c->gs.stroke_pattern = A(1); }
static void f_CGContextSetPatternPhase(qd_t *q) { (void)q; }

/* CGColor (10.3+): components kept in a small record */
typedef struct { rgba_t c; uint32_t mem; } color_t;   /* mem: the components as guest floats */
static void f_CGColorCreate(qd_t *q)
{
    cs_t *s = get(q, A(0), K_CS);
    color_t *k = calloc(1, sizeof *k);
    comps(q, A(1), s ? s->ncomp : 3, &k->c);
    RET(new_handle(q, K_COLOR, k));
}
static uint32_t color_make(qd_t *q, double r, double g, double b, double a)
{
    color_t *k = calloc(1, sizeof *k);
    k->c.r = r; k->c.g = g; k->c.b = b; k->c.a = a;
    return new_handle(q, K_COLOR, k);
}
/* CGColorCreateGenericRGB(r, g, b, a) / CGColorCreateGenericGray(gray, a) (10.5) */
static void f_CGColorCreateGenericRGB(qd_t *q) { RET(color_make(q, qd_farg(q, 0), qd_farg(q, 1), qd_farg(q, 2), qd_farg(q, 3))); }
static void f_CGColorCreateGenericGray(qd_t *q) { double g = qd_farg(q, 0); RET(color_make(q, g, g, g, qd_farg(q, 1))); }
/* CGColorGetConstantColor(kCGColorWhite / kCGColorBlack / kCGColorClear) */
static void f_CGColorGetConstantColor(qd_t *q)
{
    static uint32_t white, black, clear;
    const char *n = qd_cf_cstr(q, A(0));
    if (!n) { RET(0); return; }
    if (!strcmp(n, "kCGColorWhite")) { if (!white) retain_count(q, white = color_make(q, 1, 1, 1, 1), 1 << 30); RET(white); }
    else if (!strcmp(n, "kCGColorClear")) { if (!clear) retain_count(q, clear = color_make(q, 0, 0, 0, 0), 1 << 30); RET(clear); }
    else { if (!black) retain_count(q, black = color_make(q, 0, 0, 0, 1), 1 << 30); RET(black); }
}
static void f_CGColorGetAlpha(qd_t *q) { color_t *k = get(q, A(0), K_COLOR); qd_fret(q, k ? k->c.a : 1); }
/* CGColorGetComponents: r g b a as CGFloats (floats on 32-bit PowerPC) the color keeps */
static void f_CGColorGetComponents(qd_t *q)
{
    color_t *k = get(q, A(0), K_COLOR);
    if (!k) { RET(0); return; }
    if (!k->mem) k->mem = qd_malloc(q, 16);
    float v[4] = { k->c.r, k->c.g, k->c.b, k->c.a };
    for (int i = 0; i < 4; i++) { uint32_t w; memcpy(&w, &v[i], 4); qd_w32(q, k->mem + 4 * i, w); }
    RET(k->mem);
}
static void f_CGColorGetNumberOfComponents(qd_t *q) { RET(get(q, A(0), K_COLOR) ? 4 : 0); }
static void f_CGColorGetColorSpace(qd_t *q) { f_CGColorSpaceCreateDeviceRGB(q); }
static void f_CGColorEqualToColor(qd_t *q)
{
    color_t *a = get(q, A(0), K_COLOR), *b = get(q, A(1), K_COLOR);
    RET(a && b ? a->c.r == b->c.r && a->c.g == b->c.g && a->c.b == b->c.b && a->c.a == b->c.a : A(0) == A(1));
}
/* CGColorCreateCopyWithAlpha(color, alpha in f1) */
static void f_CGColorCreateCopyWithAlpha(qd_t *q)
{
    color_t *k = get(q, A(0), K_COLOR);
    RET(k ? color_make(q, k->c.r, k->c.g, k->c.b, qd_farg(q, 0)) : 0);
}
/* CGColorRelease / CFRelease: the record and its slot go with the last reference */
static void color_release(qd_t *q, uint32_t h)
{
    color_t *k = get(q, h, K_COLOR);
    if (!k || retain_count(q, h, -1) > 0) return;
    if (k->mem) qd_free(q, k->mem);
    free(k);
    drop(q, h);
}
static void f_CGColorRelease(qd_t *q) { color_release(q, A(0)); }
static void f_CGColorRetain(qd_t *q) { if (get(q, A(0), K_COLOR)) retain_count(q, A(0), 1); RET(A(0)); }
static void f_CGColorCreateCopy(qd_t *q) { color_t *k = get(q, A(0), K_COLOR); RET(k ? color_make(q, k->c.r, k->c.g, k->c.b, k->c.a) : 0); }
static void kcol_init(qd_t *q, uint32_t a, const char *n) { qd_w32(q, a, qd_cf_string(q, n)); }
static void kcol_white(qd_t *q, uint32_t a) { kcol_init(q, a, "kCGColorWhite"); }
static void kcol_black(qd_t *q, uint32_t a) { kcol_init(q, a, "kCGColorBlack"); }
static void kcol_clear(qd_t *q, uint32_t a) { kcol_init(q, a, "kCGColorClear"); }
static void f_CGContextSetFillColorWithColor(qd_t *q) { ctx_t *c = C(q, A(0)); color_t *k = get(q, A(1), K_COLOR); if (c && k) { c->gs.fill = k->c; c->gs.fill_pattern = 0; } }
static void f_CGContextSetStrokeColorWithColor(qd_t *q) { ctx_t *c = C(q, A(0)); color_t *k = get(q, A(1), K_COLOR); if (c && k) { c->gs.stroke = k->c; c->gs.stroke_pattern = 0; } }

/* the context's path */
static void f_CGContextBeginPath(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) path_clear(&c->path); }
static void f_CGContextMoveToPoint(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    double x, y; xf_apply(&c->gs.ctm, F(0), F(1), &x, &y); path_move(&c->path, x, y);
}
static void f_CGContextAddLineToPoint(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    double x, y; xf_apply(&c->gs.ctm, F(0), F(1), &x, &y); path_line(&c->path, x, y);
}
static void f_CGContextAddCurveToPoint(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    double p[6];
    for (int i = 0; i < 3; i++) xf_apply(&c->gs.ctm, F(2 * i), F(2 * i + 1), &p[2 * i], &p[2 * i + 1]);
    path_curve(&c->path, p[0], p[1], p[2], p[3], p[4], p[5]);
}
static void f_CGContextAddQuadCurveToPoint(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    double p[4];
    for (int i = 0; i < 2; i++) xf_apply(&c->gs.ctm, F(2 * i), F(2 * i + 1), &p[2 * i], &p[2 * i + 1]);
    path_quad(&c->path, p[0], p[1], p[2], p[3]);
}
static void f_CGContextClosePath(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) path_close(&c->path); }
static void f_CGContextAddRect(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    path_rect(&c->path, &c->gs.ctm, wf(A(1)), wf(A(2)), wf(A(3)), wf(A(4)));
}
static void f_CGContextAddRects(qd_t *q)     /* (ctx, const CGRect *, count) */
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    for (uint32_t i = 0, a = A(1); i < A(2); i++, a += 16)
        path_rect(&c->path, &c->gs.ctm, rdf(q, a), rdf(q, a + 4), rdf(q, a + 8), rdf(q, a + 12));
}
static void f_CGContextAddLines(qd_t *q)     /* (ctx, const CGPoint *, count) */
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    for (uint32_t i = 0, a = A(1); i < A(2); i++, a += 8) {
        double x, y;
        xf_apply(&c->gs.ctm, rdf(q, a), rdf(q, a + 4), &x, &y);
        if (i == 0) path_move(&c->path, x, y); else path_line(&c->path, x, y);
    }
}
/* CGContextAddArc(ctx, x, y, radius, startAngle, endAngle, int clockwise) */
static void f_CGContextAddArc(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    path_arc(&c->path, &c->gs.ctm, F(0), F(1), F(2), F(3), F(4), (int)A(6));
}
static void f_CGContextAddEllipseInRect(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    double x = wf(A(1)), y = wf(A(2)), w = wf(A(3)), h = wf(A(4));
    xf_t m = { w / 2, 0, 0, h / 2, x + w / 2, y + h / 2 };
    m = xf_mul(m, c->gs.ctm);
    path_arc(&c->path, &m, 0, 0, 1, 0, 2 * M_PI, 0);
    path_close(&c->path);
}
static void f_CGContextIsPathEmpty(qd_t *q) { ctx_t *c = C(q, A(0)); RET(!c || c->path.n == 0); }

static void do_fill(qd_t *q, ctx_t *c, int evenodd)
{
    src_t s;
    source_for(q, c, 0, &s);
    fill_with(c, &c->path, evenodd, &s);
    path_clear(&c->path);
}
static void do_stroke(qd_t *q, ctx_t *c)
{
    path_t o = { 0 };
    stroke_path(c, &c->path, &o);
    src_t s;
    source_for(q, c, 1, &s);
    fill_with(c, &o, 0, &s);
    path_free(&o);
    path_clear(&c->path);
}
static void f_CGContextFillPath(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) do_fill(q, c, 0); }
static void f_CGContextEOFillPath(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) do_fill(q, c, 1); }
static void f_CGContextStrokePath(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) do_stroke(q, c); }
static void f_CGContextDrawPath(qd_t *q)   /* kCGPathFill 0, EOFill 1, Stroke 2, FillStroke 3, EOFillStroke 4 */
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    int m = (int)A(1);
    if (m == 2) { do_stroke(q, c); return; }
    path_t keep = { 0 };
    if (m >= 3) path_append(&keep, &c->path, &ident);
    do_fill(q, c, m == 1 || m == 4);
    if (m >= 3) { path_append(&c->path, &keep, &ident); do_stroke(q, c); }
    path_free(&keep);
}
static void f_CGContextFillRect(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    path_t p = { 0 };
    TRECT("fillrect", c, wf(A(1)), wf(A(2)), wf(A(3)), wf(A(4)));
    if (TUI) fprintf(stderr, "qrx-darwin:   fill %.2f %.2f %.2f %.2f\n", c->gs.fill.r, c->gs.fill.g, c->gs.fill.b, c->gs.fill.a);
    path_rect(&p, &c->gs.ctm, wf(A(1)), wf(A(2)), wf(A(3)), wf(A(4)));
    src_t s; source_for(q, c, 0, &s);
    fill_with(c, &p, 0, &s);
    path_free(&p);
}
static void f_CGContextFillRects(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    path_t p = { 0 };
    for (uint32_t i = 0, a = A(1); i < A(2); i++, a += 16)
        path_rect(&p, &c->gs.ctm, rdf(q, a), rdf(q, a + 4), rdf(q, a + 8), rdf(q, a + 12));
    src_t s; source_for(q, c, 0, &s);
    fill_with(c, &p, 0, &s);
    path_free(&p);
}
static void f_CGContextFillEllipseInRect(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    path_clear(&c->path);
    f_CGContextAddEllipseInRect(q);
    do_fill(q, c, 0);
}
static void f_CGContextStrokeEllipseInRect(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    path_clear(&c->path);
    f_CGContextAddEllipseInRect(q);
    do_stroke(q, c);
}
static void f_CGContextStrokeRect(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    path_clear(&c->path);
    path_rect(&c->path, &c->gs.ctm, wf(A(1)), wf(A(2)), wf(A(3)), wf(A(4)));
    do_stroke(q, c);
}
static void f_CGContextStrokeRectWithWidth(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    double lw = c->gs.line_width;
    c->gs.line_width = F(0);
    f_CGContextStrokeRect(q);
    c->gs.line_width = lw;
}
static void f_CGContextStrokeLineSegments(qd_t *q)   /* (ctx, const CGPoint *, count) */
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    path_clear(&c->path);
    for (uint32_t i = 0, a = A(1); i + 1 < A(2); i += 2, a += 16) {
        double x, y;
        xf_apply(&c->gs.ctm, rdf(q, a), rdf(q, a + 4), &x, &y); path_move(&c->path, x, y);
        xf_apply(&c->gs.ctm, rdf(q, a + 8), rdf(q, a + 12), &x, &y); path_pt(&c->path, x, y);
    }
    do_stroke(q, c);
}
/* ClearRect: transparent (or, without alpha, black is what Quartz does on opaque bitmaps: white for windows) */
static void f_CGContextClearRect(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    path_t p = { 0 };
    path_rect(&p, &c->gs.ctm, wf(A(1)), wf(A(2)), wf(A(3)), wf(A(4)));
    double minx = 1e30, maxx = -1e30, miny = 1e30, maxy = -1e30;
    for (int i = 0; i < p.n; i++) {
        if (p.p[i].x < minx) minx = p.p[i].x; if (p.p[i].x > maxx) maxx = p.p[i].x;
        if (p.p[i].y < miny) miny = p.p[i].y; if (p.p[i].y > maxy) maxy = p.p[i].y;
    }
    path_free(&p);
    int x0 = (int)floor(minx + 0.5), x1 = (int)floor(maxx + 0.5), y0 = c->h - (int)floor(maxy + 0.5), y1 = c->h - (int)floor(miny + 0.5);
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0; if (x1 > c->w) x1 = c->w; if (y1 > c->h) y1 = c->h;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            uint8_t *px = c->base_host + (size_t)y * c->bpr + (size_t)x * c->bpp;
            if (c->has_alpha || c->bpp != 4) memset(px, 0, c->bpp);
            else px_put(c, px, 1, 1, 1, 1);
        }
    c->dirty = 1;
}
/* clipping */
static void f_CGContextClip(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) { clip_to_path(c, &c->path, 0); path_clear(&c->path); } }
static void f_CGContextEOClip(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) { clip_to_path(c, &c->path, 1); path_clear(&c->path); } }
static void f_CGContextClipToRect(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    path_t p = { 0 };
    TRECT("cliprect", c, wf(A(1)), wf(A(2)), wf(A(3)), wf(A(4)));
    path_rect(&p, &c->gs.ctm, wf(A(1)), wf(A(2)), wf(A(3)), wf(A(4)));
    clip_to_path(c, &p, 0);
    path_free(&p);
}
static void f_CGContextClipToRects(qd_t *q)
{
    ctx_t *c = C(q, A(0)); if (!c) return;
    path_t p = { 0 };
    for (uint32_t i = 0, a = A(1); i < A(2); i++, a += 16)
        path_rect(&p, &c->gs.ctm, rdf(q, a), rdf(q, a + 4), rdf(q, a + 8), rdf(q, a + 12));
    clip_to_path(c, &p, 0);
    path_free(&p);
}
static void f_CGContextGetClipBoundingBox(qd_t *q)   /* (ret *, ctx) */
{
    ctx_t *c = C(q, A(1));
    uint32_t r = A(0);
    if (!r) return;
    xf_t inv = ident;
    if (c) xf_invert(c->gs.ctm, &inv);
    double x0, y0, x1, y1;
    xf_apply(&inv, 0, 0, &x0, &y0);
    xf_apply(&inv, c ? c->w : 0, c ? c->h : 0, &x1, &y1);
    wrf(q, r, (float)fmin(x0, x1)); wrf(q, r + 4, (float)fmin(y0, y1));
    wrf(q, r + 8, (float)fabs(x1 - x0)); wrf(q, r + 12, (float)fabs(y1 - y0));
}

/* CGPath objects (path coordinates; transform pointer optional) */
static path_t *P(qd_t *q, uint32_t h) { return get(q, h, K_PATH); }
static void f_CGPathCreateMutable(qd_t *q) { RET(new_handle(q, K_PATH, calloc(1, sizeof(path_t)))); }
static void f_CGPathCreateCopy(qd_t *q)
{
    path_t *s = P(q, A(0)), *d = calloc(1, sizeof(path_t));
    if (s) path_append(d, s, &ident);
    RET(new_handle(q, K_PATH, d));
}
static void f_CGPathRelease(qd_t *q)
{
    path_t *p = P(q, A(0));
    if (!p || retain_count(q, A(0), -1) > 0) return;
    path_free(p); free(p); drop(q, A(0));
}
static void f_CGPathRetain(qd_t *q) { retain_count(q, A(0), 1); RET(A(0)); }
static xf_t path_m(qd_t *q, uint32_t a) { return a ? xf_read(q, a) : ident; }
static void f_CGPathMoveToPoint(qd_t *q) { path_t *p = P(q, A(0)); xf_t m = path_m(q, A(1)); double x, y; if (!p) return; xf_apply(&m, F(0), F(1), &x, &y); path_move(p, x, y); }
static void f_CGPathAddLineToPoint(qd_t *q) { path_t *p = P(q, A(0)); xf_t m = path_m(q, A(1)); double x, y; if (!p) return; xf_apply(&m, F(0), F(1), &x, &y); path_line(p, x, y); }
static void f_CGPathAddCurveToPoint(qd_t *q)
{
    path_t *p = P(q, A(0)); xf_t m = path_m(q, A(1)); double v[6];
    if (!p) return;
    for (int i = 0; i < 3; i++) xf_apply(&m, F(2 * i), F(2 * i + 1), &v[2 * i], &v[2 * i + 1]);
    path_curve(p, v[0], v[1], v[2], v[3], v[4], v[5]);
}
static void f_CGPathAddQuadCurveToPoint(qd_t *q)
{
    path_t *p = P(q, A(0)); xf_t m = path_m(q, A(1)); double v[4];
    if (!p) return;
    for (int i = 0; i < 2; i++) xf_apply(&m, F(2 * i), F(2 * i + 1), &v[2 * i], &v[2 * i + 1]);
    path_quad(p, v[0], v[1], v[2], v[3]);
}
static void f_CGPathCloseSubpath(qd_t *q) { path_t *p = P(q, A(0)); if (p) path_close(p); }
/* CGPathAddRect(path, const CGAffineTransform *, CGRect) */
static void f_CGPathAddRect(qd_t *q) { path_t *p = P(q, A(0)); xf_t m = path_m(q, A(1)); if (p) path_rect(p, &m, wf(A(2)), wf(A(3)), wf(A(4)), wf(A(5))); }
static void f_CGPathAddArc(qd_t *q)   /* (path, m, x, y, r, start, end, bool clockwise) */
{
    path_t *p = P(q, A(0)); xf_t m = path_m(q, A(1));
    if (p) path_arc(p, &m, F(0), F(1), F(2), F(3), F(4), (int)(A(7) & 0xFF));
}
static void f_CGPathAddEllipseInRect(qd_t *q)
{
    path_t *p = P(q, A(0)); xf_t m = path_m(q, A(1));
    if (!p) return;
    double x = wf(A(2)), y = wf(A(3)), w = wf(A(4)), h = wf(A(5));
    xf_t e = { w / 2, 0, 0, h / 2, x + w / 2, y + h / 2 };
    e = xf_mul(e, m);
    path_arc(p, &e, 0, 0, 1, 0, 2 * M_PI, 0);
    path_close(p);
}
static void f_CGPathAddPath(qd_t *q) { path_t *d = P(q, A(0)), *s = P(q, A(2)); xf_t m = path_m(q, A(1)); if (d && s) path_append(d, s, &m); }
static void f_CGPathIsEmpty(qd_t *q) { path_t *p = P(q, A(0)); RET(!p || !p->n); }
static void f_CGContextAddPath(qd_t *q) { ctx_t *c = C(q, A(0)); path_t *p = P(q, A(1)); if (c && p) path_append(&c->path, p, &c->gs.ctm); }

/* affine transforms */
static void f_CGAffineTransformMakeScale(qd_t *q) { xf_t m = { F(0), 0, 0, F(1), 0, 0 }; xf_write(q, A(0), m); }
static void f_CGAffineTransformMakeTranslation(qd_t *q) { xf_t m = { 1, 0, 0, 1, F(0), F(1) }; xf_write(q, A(0), m); }
static void f_CGAffineTransformMakeRotation(qd_t *q) { double a = F(0); xf_t m = { cos(a), sin(a), -sin(a), cos(a), 0, 0 }; xf_write(q, A(0), m); }
static void f_CGAffineTransformMake(qd_t *q) { xf_t m = { F(0), F(1), F(2), F(3), F(4), F(5) }; xf_write(q, A(0), m); }
/* struct-in, struct-out: (ret *, CGAffineTransform t (words 1..6), ...) */
static void f_CGAffineTransformConcat(qd_t *q) { xf_write(q, A(0), xf_mul(xf_words(q, 1), xf_words(q, 7))); }
static void f_CGAffineTransformInvert(qd_t *q) { xf_t r; if (!xf_invert(xf_words(q, 1), &r)) r = xf_words(q, 1); xf_write(q, A(0), r); }
static void f_CGAffineTransformScale(qd_t *q) { xf_t s = { F(0), 0, 0, F(1), 0, 0 }; xf_write(q, A(0), xf_mul(s, xf_words(q, 1))); }
static void f_CGAffineTransformTranslate(qd_t *q) { xf_t s = { 1, 0, 0, 1, F(0), F(1) }; xf_write(q, A(0), xf_mul(s, xf_words(q, 1))); }
static void f_CGAffineTransformRotate(qd_t *q) { double a = F(0); xf_t s = { cos(a), sin(a), -sin(a), cos(a), 0, 0 }; xf_write(q, A(0), xf_mul(s, xf_words(q, 1))); }
static void f_CGAffineTransformIsIdentity(qd_t *q)
{
    xf_t m = xf_words(q, 0);
    RET(m.a == 1 && m.b == 0 && m.c == 0 && m.d == 1 && m.tx == 0 && m.ty == 0);
}
static void f_CGPointApplyAffineTransform(qd_t *q)   /* (ret *, CGPoint p (1,2), t (3..8)) */
{
    xf_t m = xf_words(q, 3);
    double x, y;
    xf_apply(&m, wf(A(1)), wf(A(2)), &x, &y);
    if (A(0)) { wrf(q, A(0), (float)x); wrf(q, A(0) + 4, (float)y); }
}
static void f_CGSizeApplyAffineTransform(qd_t *q)
{
    xf_t m = xf_words(q, 3);
    double w = wf(A(1)), h = wf(A(2));
    if (A(0)) { wrf(q, A(0), (float)(m.a * w + m.c * h)); wrf(q, A(0) + 4, (float)(m.b * w + m.d * h)); }
}
static void f_CGRectApplyAffineTransform(qd_t *q)   /* (ret *, CGRect r (1..4), t (5..10)): the bounding box of the corners */
{
    xf_t m = xf_words(q, 5);
    double x = wf(A(1)), y = wf(A(2)), w = wf(A(3)), h = wf(A(4)), x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
    for (int i = 0; i < 4; i++) {
        double px, py;
        xf_apply(&m, x + (i & 1 ? w : 0), y + (i & 2 ? h : 0), &px, &py);
        if (px < x0) x0 = px;
        if (px > x1) x1 = px;
        if (py < y0) y0 = py;
        if (py > y1) y1 = py;
    }
    if (A(0)) { wrf(q, A(0), (float)x0); wrf(q, A(0) + 4, (float)y0); wrf(q, A(0) + 8, (float)(x1 - x0)); wrf(q, A(0) + 12, (float)(y1 - y0)); }
}
static void identity_init(qd_t *q, uint32_t a) { xf_write(q, a, ident); }
static void zero_init(qd_t *q, uint32_t a) { (void)q; (void)a; }

/* data providers */
static provider_t *PR(qd_t *q, uint32_t h) { return get(q, h, K_PROVIDER); }
/* CGDataProviderCreateWithData(info, data, size, releaseData) */
static void f_CGDataProviderCreateWithData(qd_t *q)
{
    provider_t *p = calloc(1, sizeof *p);
    p->info = A(0); p->data = A(1); p->size = A(2); p->release = A(3);
    RET(new_handle(q, K_PROVIDER, p));
}
/* CGDataProviderCreateDirectAccess(info, size, const CGDataProviderDirectAccessCallbacks *):
 * {getBytePointer, releaseBytePointer, getBytes, releaseProvider} */
static void f_CGDataProviderCreateDirectAccess(qd_t *q)
{
    provider_t *p = calloc(1, sizeof *p);
    p->info = A(0); p->size = A(1);
    if (A(2)) { p->direct = qd_r32(q, A(2)); p->get_bytes = qd_r32(q, A(2) + 8); p->release = qd_r32(q, A(2) + 12); }
    RET(new_handle(q, K_PROVIDER, p));
}
/* CGDataProviderCreateDirect(info, off_t size, const CGDataProviderDirectCallbacks *) (10.5):
 * {version, getBytePointer, releaseBytePointer, getBytesAtPosition(info, buf, off_t pos, count),
 * releaseInfo}; the 64-bit size takes two GPR words (A(1), A(2)) */
static void f_CGDataProviderCreateDirect(qd_t *q)
{
    provider_t *p = calloc(1, sizeof *p);
    p->info = A(0); p->size = A(1) ? 0xFFFFFFFFu : A(2);
    uint32_t cb = A(3);
    if (cb) {
        p->direct = qd_r32(q, cb + 4); p->get_bytes = qd_r32(q, cb + 12); p->release = qd_r32(q, cb + 16);
        p->pos64 = 1;
    }
    RET(new_handle(q, K_PROVIDER, p));
}
static void f_CGDataProviderCreateWithCFData(qd_t *q)
{
    provider_t *p = calloc(1, sizeof *p);
    /* our CFData: bytes pointer at +8, length at +12 */
    p->data = qd_r32(q, A(0) + 8); p->size = qd_r32(q, A(0) + 12);
    RET(new_handle(q, K_PROVIDER, p));
}
static void f_CGDataProviderRelease(qd_t *q)
{
    provider_t *p = PR(q, A(0));
    if (!p || retain_count(q, A(0), -1) > 0) return;
    if (p->release && !p->direct && !p->get_bytes) { uint32_t a[3] = { p->info, p->data, p->size }; qd_call(q, p->release, 3, a); }
    else if (p->release && (p->direct || p->get_bytes)) { uint32_t a[1] = { p->info }; qd_call(q, p->release, 1, a); }
    free(p); drop(q, A(0));
}
static void f_CGDataProviderRetain(qd_t *q) { retain_count(q, A(0), 1); RET(A(0)); }
/* the provider's bytes (PowerPC address); a direct provider is asked for its pointer */
static uint32_t provider_bytes(qd_t *q, provider_t *p, uint32_t need, int *temp)
{
    *temp = 0;
    if (p->data) return p->data;
    if (p->direct) { uint32_t a[1] = { p->info }; return qd_call(q, p->direct, 1, a); }
    if (p->get_bytes) {
        uint32_t buf = qd_malloc(q, need ? need : 1);
        uint32_t a[5] = { p->info, buf, 0, need, 0 };
        if (p->pos64) { a[3] = 0; a[4] = need; }      /* off_t position: two words */
        qd_call(q, p->get_bytes, p->pos64 ? 5 : 4, a);
        *temp = 1;
        return buf;
    }
    return 0;
}

/* a provider's bytes copied to the host (ImageIO's CGImageSourceCreateWithDataProvider); 0 if none */
uint32_t qd_cg_provider_copy(qd_t *q, uint32_t h, uint8_t **out)
{
    provider_t *p = PR(q, h);
    *out = NULL;
    if (!p || !p->size || p->size == 0xFFFFFFFFu) return 0;
    int temp;
    uint32_t a = provider_bytes(q, p, p->size, &temp);
    if (!a) return 0;
    *out = malloc(p->size);
    memcpy(*out, qd_ptr(q, a), p->size);
    if (temp) qd_free(q, a);
    return p->size;
}

/* images: converted once to premultiplied RGBA */
static image_t *IM(qd_t *q, uint32_t h) { return get(q, h, K_IMAGE); }
static void convert_image(qd_t *q, image_t *im, uint32_t src, const float *decode)
{
    im->pix = calloc((size_t)im->w * im->h, 4);
    if (!src) return;
    int alpha = im->info & 0x1F, order = (im->info >> 12) & 7;
    for (int y = 0; y < im->h; y++) {
        const uint8_t *row = qd_ptr(q, src + (uint32_t)y * im->bpr);
        uint8_t *o = im->pix + (size_t)y * im->w * 4;
        for (int x = 0; x < im->w; x++, o += 4) {
            float r = 0, g = 0, b = 0, a = 1;
            if (im->mask) {                                         /* image masks: 1 = paint */
                int v = im->bpc == 1 ? (row[x >> 3] >> (7 - (x & 7))) & 1 : row[x] > 127;
                if (decode && decode[0] > decode[1]) v = !v;
                a = v ? 0 : 1;                                       /* sample 0 paints by default */
            } else if (im->ncomp == 1) {
                if (im->bpp == 8) r = g = b = row[x] / 255.f;
                else if (im->bpp == 16) { r = g = b = row[2 * x] / 255.f; a = row[2 * x + 1] / 255.f; }
                else if (im->bpp == 1) r = g = b = (float)((row[x >> 3] >> (7 - (x & 7))) & 1);
            } else if (im->bpp == 32) {
                uint8_t p4[4];
                memcpy(p4, row + 4 * x, 4);
                if (order == 2) { uint8_t t = p4[0]; p4[0] = p4[3]; p4[3] = t; t = p4[1]; p4[1] = p4[2]; p4[2] = t; }
                int first = alpha == 2 || alpha == 4 || alpha == 6;
                const uint8_t *c = first ? p4 + 1 : p4;
                r = c[0] / 255.f; g = c[1] / 255.f; b = c[2] / 255.f;
                if (alpha >= 1 && alpha <= 4) {
                    a = (first ? p4[0] : p4[3]) / 255.f;
                    if (alpha == 1 || alpha == 2) { if (a > 0) { r /= a; g /= a; b /= a; } }
                }
            } else if (im->bpp == 24) {
                r = row[3 * x] / 255.f; g = row[3 * x + 1] / 255.f; b = row[3 * x + 2] / 255.f;
            } else if (im->bpp == 16) {
                unsigned v = (unsigned)row[2 * x] << 8 | row[2 * x + 1];
                r = ((v >> 10) & 31) / 31.f; g = ((v >> 5) & 31) / 31.f; b = (v & 31) / 31.f;
            }
            o[0] = u8(r * a); o[1] = u8(g * a); o[2] = u8(b * a); o[3] = u8(a);
        }
    }
}
static uint64_t bytes_hash(qd_t *q, uint32_t src, size_t n)
{
    const uint8_t *b = qd_ptr(q, src);
    uint64_t h = 1469598103934665603ULL, w;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) { memcpy(&w, b + i, 8); h = (h ^ w) * 1099511628211ULL; }
    for (; i < n; i++) h = (h ^ b[i]) * 1099511628211ULL;
    return h;
}
/* the program may still change the bytes behind the image (Opera fills its bitmaps after creating the
 * CGImage): convert again when they changed since the last time */
static void image_refresh(qd_t *q, image_t *im)
{
    if (!im->live || im->mask) return;
    uint64_t h = bytes_hash(q, im->live, (size_t)im->bpr * im->h);
    if (h == im->sum) return;
    free(im->pix);
    convert_image(q, im, im->live, NULL);
    im->sum = h;
}
/* CGImageCreate(w, h, bpc, bpp, bpr, cs, bitmapInfo, provider, const float *decode, bool interpolate, intent) */
static void f_CGImageCreate(qd_t *q)
{
    image_t *im = calloc(1, sizeof *im);
    im->w = (int)A(0); im->h = (int)A(1); im->bpc = (int)A(2); im->bpp = (int)A(3); im->bpr = (int)A(4);
    cs_t *cs = get(q, A(5), K_CS);
    im->ncomp = cs ? cs->ncomp : 3;
    im->info = A(6); im->provider = A(7); im->interp = (A(9) & 0xFF) != 0;
    provider_t *p = PR(q, im->provider);
    if (im->w <= 0 || im->h <= 0 || im->w > 16384 || im->h > 16384) { free(im); RET(0); return; }
    int temp = 0;
    uint32_t src = p ? provider_bytes(q, p, (uint32_t)im->bpr * im->h, &temp) : 0;
    convert_image(q, im, src, NULL);
    if (temp) qd_free(q, src);
    else if (p && p->data && src == p->data && p->size >= (uint32_t)im->bpr * im->h) {
        im->live = src; im->sum = bytes_hash(q, src, (size_t)im->bpr * im->h);
    }
    RET(new_handle(q, K_IMAGE, im));
}
/* a CGImage from straight (not premultiplied) RGBA pixels: for ImageIO and NSImage */
uint32_t qd_cg_image_rgba(qd_t *q, const uint8_t *rgba, int w, int h)
{
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384) return 0;
    image_t *im = calloc(1, sizeof *im);
    im->w = w; im->h = h; im->bpc = 8; im->bpp = 32; im->bpr = w * 4; im->ncomp = 3;
    im->info = 3;                                   /* kCGImageAlphaLast */
    im->interp = 1;
    im->pix = malloc((size_t)w * h * 4);
    for (size_t i = 0; i < (size_t)w * h; i++) {
        unsigned a = rgba[4 * i + 3];
        im->pix[4 * i] = (uint8_t)(rgba[4 * i] * a / 255);
        im->pix[4 * i + 1] = (uint8_t)(rgba[4 * i + 1] * a / 255);
        im->pix[4 * i + 2] = (uint8_t)(rgba[4 * i + 2] * a / 255);
        im->pix[4 * i + 3] = (uint8_t)a;
    }
    return new_handle(q, K_IMAGE, im);
}
/* CGImageCreateWithImageInRect(image, CGRect in A(1..4)): a copy of the part inside the rect (in pixels,
 * from the top-left, made integral as Quartz does) */
static void f_CGImageCreateWithImageInRect(qd_t *q)
{
    image_t *src = IM(q, A(0));
    if (!src) { RET(0); return; }
    image_refresh(q, src);
    double rx = wf(A(1)), ry = wf(A(2)), rw = wf(A(3)), rh = wf(A(4));
    int x0 = (int)floor(rx), y0 = (int)floor(ry), x1 = (int)ceil(rx + rw), y1 = (int)ceil(ry + rh);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > src->w) x1 = src->w;
    if (y1 > src->h) y1 = src->h;
    if (x1 <= x0 || y1 <= y0 || !src->pix) { RET(0); return; }
    image_t *im = calloc(1, sizeof *im);
    *im = *src;
    im->w = x1 - x0; im->h = y1 - y0; im->bpr = im->w * 4;
    im->live = 0; im->sum = 0; im->provider = 0; im->dumped = 0;
    im->pix = malloc((size_t)im->w * im->h * 4);
    for (int y = 0; y < im->h; y++)
        memcpy(im->pix + (size_t)y * im->w * 4, src->pix + ((size_t)(y0 + y) * src->w + x0) * 4, (size_t)im->w * 4);
    RET(new_handle(q, K_IMAGE, im));
}
/* CGImageMaskCreate(w, h, bpc, bpp, bpr, provider, decode, interpolate) */
static void f_CGImageMaskCreate(qd_t *q)
{
    image_t *im = calloc(1, sizeof *im);
    im->w = (int)A(0); im->h = (int)A(1); im->bpc = (int)A(2); im->bpp = (int)A(3); im->bpr = (int)A(4);
    im->mask = 1; im->ncomp = 1; im->provider = A(5);
    provider_t *p = PR(q, im->provider);
    int temp = 0;
    uint32_t src = p ? provider_bytes(q, p, (uint32_t)im->bpr * im->h, &temp) : 0;
    float dec[2] = { 0, 1 };
    if (A(6)) { dec[0] = rdf(q, A(6)); dec[1] = rdf(q, A(6) + 4); }
    convert_image(q, im, src, dec);
    if (temp) qd_free(q, src);
    RET(new_handle(q, K_IMAGE, im));
}
static void f_CGBitmapContextCreateImage(qd_t *q)
{
    ctx_t *c = C(q, A(0));
    if (!c) { RET(0); return; }
    image_t *im = calloc(1, sizeof *im);
    im->w = c->w; im->h = c->h; im->bpc = 8; im->bpp = 32; im->ncomp = 3; im->interp = 1;
    im->pix = malloc((size_t)c->w * c->h * 4);
    for (int y = 0; y < c->h; y++)
        for (int x = 0; x < c->w; x++) {
            float r, g, b, a;
            px_get(c, c->base_host + (size_t)y * c->bpr + (size_t)x * c->bpp, &r, &g, &b, &a);
            uint8_t *o = im->pix + ((size_t)y * c->w + x) * 4;
            o[0] = u8(r); o[1] = u8(g); o[2] = u8(b); o[3] = u8(a);
        }
    RET(new_handle(q, K_IMAGE, im));
}
static void f_CGImageRelease(qd_t *q)
{
    image_t *im = IM(q, A(0));
    if (!im || retain_count(q, A(0), -1) > 0) return;
    free(im->pix); free(im); drop(q, A(0));
}
static void f_CGImageRetain(qd_t *q) { retain_count(q, A(0), 1); RET(A(0)); }
int qd_cg_image_dims(qd_t *q, uint32_t cg, int *w, int *h)
{
    image_t *im = cg ? IM(q, cg) : NULL;
    if (!im) return 0;
    *w = im->w; *h = im->h;
    return 1;
}
static void f_CGImageGetWidth(qd_t *q) { image_t *im = IM(q, A(0)); RET(im ? im->w : 0); }
static void f_CGImageGetHeight(qd_t *q) { image_t *im = IM(q, A(0)); RET(im ? im->h : 0); }
static void f_CGImageGetAlphaInfo(qd_t *q) { image_t *im = IM(q, A(0)); RET(im ? im->info & 0x1F : 0); }
static void f_CGImageGetBitsPerComponent(qd_t *q) { image_t *im = IM(q, A(0)); RET(im ? im->bpc : 0); }
static void f_CGImageGetBitsPerPixel(qd_t *q) { image_t *im = IM(q, A(0)); RET(im ? im->bpp : 0); }
static void f_CGImageGetBytesPerRow(qd_t *q) { image_t *im = IM(q, A(0)); RET(im ? im->bpr : 0); }
static void f_CGImageIsMask(qd_t *q) { image_t *im = IM(q, A(0)); RET(im && im->mask); }
static void f_CGImageGetColorSpace(qd_t *q) { f_CGColorSpaceCreateDeviceRGB(q); }
static void f_CGImageGetDataProvider(qd_t *q) { image_t *im = IM(q, A(0)); RET(im ? im->provider : 0); }
/* CGContextDrawImage(ctx, CGRect, image): the image fills the rectangle */
static void f_CGContextDrawImage(qd_t *q)
{
    ctx_t *c = C(q, A(0)); image_t *im = IM(q, A(5));
    if (!c || !im) return;
    double x = wf(A(1)), y = wf(A(2)), w = wf(A(3)), h = wf(A(4));
    TRECT("drawimage", c, x, y, w, h);
    image_refresh(q, im);
    if (getenv("QRX_DARWIN_DUMP_IMAGES") && !im->dumped) {     /* debug: each image once as PAM */
        static int n; char fn[512]; im->dumped = 1;
        snprintf(fn, sizeof fn, "%s/img%04d_%dx%d.pam", getenv("QRX_DARWIN_DUMP_IMAGES"), n++, im->w, im->h);
        FILE *f = fopen(fn, "wb");
        if (f) { fprintf(f, "P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", im->w, im->h);
                 fwrite(im->pix, 4, (size_t)im->w * im->h, f); fclose(f); }
    }
    if (TUI) fprintf(stderr, "qrx-darwin:   image %dx%d mask %d info %x bpp %d live %d\n", im->w, im->h, im->mask, im->info, im->bpp, im->live != 0);
    path_t p = { 0 };
    path_rect(&p, &c->gs.ctm, x, y, w, h);
    src_t s;
    memset(&s, 0, sizeof s);
    s.alpha = c->gs.alpha;
    /* device -> unit square: inverse of (unit -> rect -> CTM) */
    xf_t m = { w, 0, 0, h, x, y };
    m = xf_mul(m, c->gs.ctm);
    if (!xf_invert(m, &s.inv)) { path_free(&p); return; }
    if (im->mask) {
        /* a mask paints the fill colour where it is opaque */
        image_t tmp = *im;
        size_t n = (size_t)im->w * im->h;
        tmp.pix = malloc(n * 4);
        rgba_t f = c->gs.fill;
        for (size_t i = 0; i < n; i++) {
            float a = im->pix[4 * i + 3] / 255.f * f.a;
            tmp.pix[4 * i] = u8(f.r * a); tmp.pix[4 * i + 1] = u8(f.g * a); tmp.pix[4 * i + 2] = u8(f.b * a); tmp.pix[4 * i + 3] = u8(a);
        }
        s.kind = 1; s.img = &tmp; s.interp = c->gs.interp && im->interp;
        fill_with(c, &p, 0, &s);
        free(tmp.pix);
    } else {
        s.kind = 1; s.img = im;
        /* exact device-size copies stay sharp */
        s.interp = c->gs.interp && !(fabs(fabs(m.a) - im->w) < 0.01 && fabs(fabs(m.d) - im->h) < 0.01 && m.b == 0 && m.c == 0);
        fill_with(c, &p, 0, &s);
    }
    path_free(&p);
}
/* CGContextClipToMask(ctx, CGRect, mask image) */
static void f_CGContextClipToMask(qd_t *q)
{
    ctx_t *c = C(q, A(0)); image_t *im = IM(q, A(5));
    if (!c || !im) return;
    double x = wf(A(1)), y = wf(A(2)), w = wf(A(3)), h = wf(A(4));
    xf_t m = { w, 0, 0, h, x, y }, inv;
    m = xf_mul(m, c->gs.ctm);
    if (!xf_invert(m, &inv)) return;
    size_t n = (size_t)c->w * c->h;
    uint8_t *mk = calloc(n, 1);
    for (int py = 0; py < c->h; py++)
        for (int px = 0; px < c->w; px++) {
            double u, v;
            xf_apply(&inv, px + 0.5, c->h - (py + 0.5), &u, &v);
            if (u < 0 || v < 0 || u >= 1 || v >= 1) continue;
            int ix = (int)(u * im->w), iy = (int)((1 - v) * im->h);
            const uint8_t *s = im->pix + ((size_t)iy * im->w + ix) * 4;
            /* an image mask clips to where it paints; a gray image by its value */
            uint8_t val = im->mask ? s[3] : (uint8_t)((s[0] + s[1] + s[2]) / 3);
            mk[(size_t)py * c->w + px] = val;
        }
    if (c->gs.clip) { for (size_t i = 0; i < n; i++) mk[i] = (uint8_t)((mk[i] * c->gs.clip[i] + 127) / 255); free(c->gs.clip); }
    c->gs.clip = mk;
}

/* functions and shadings */
/* CGFunctionCreate(info, domainDimension, const float *domain, rangeDimension, const float *range,
 *                  const CGFunctionCallbacks *{version, evaluate, releaseInfo}) */
static void f_CGFunctionCreate(qd_t *q)
{
    fn_t *f = calloc(1, sizeof *f);
    f->info = A(0); f->in = (int)A(1); f->out = (int)A(3);
    f->d0 = 0; f->d1 = 1;
    if (A(2)) { f->d0 = rdf(q, A(2)); f->d1 = rdf(q, A(2) + 4); }
    if (A(5)) { f->evaluate = qd_r32(q, A(5) + 4); f->release = qd_r32(q, A(5) + 8); }
    RET(new_handle(q, K_FUNCTION, f));
}
static void f_CGFunctionRelease(qd_t *q)
{
    fn_t *f = get(q, A(0), K_FUNCTION);
    if (!f || retain_count(q, A(0), -1) > 0) return;
    if (f->release) { uint32_t a[1] = { f->info }; qd_call(q, f->release, 1, a); }
    free(f); drop(q, A(0));
}
static void sample_function(qd_t *q, fn_t *f, int ncomp)
{
    if (f->sampled) return;
    f->sampled = 1;
    uint32_t in = qd_malloc(q, 8), out = qd_malloc(q, 64);
    for (int i = 0; i < 256; i++) {
        wrf(q, in, f->d0 + (f->d1 - f->d0) * i / 255.f);
        memset(qd_ptr(q, out), 0, 64);
        if (f->evaluate) { uint32_t a[3] = { f->info, in, out }; qd_call(q, f->evaluate, 3, a); }
        float v[5];
        for (int k = 0; k < 5; k++) v[k] = rdf(q, out + 4 * k);
        int n = f->out ? f->out : ncomp + 1;
        if (ncomp == 1 || n <= 2) { f->lut[i][0] = f->lut[i][1] = f->lut[i][2] = v[0]; f->lut[i][3] = n >= 2 ? v[1] : 1; }
        else { f->lut[i][0] = v[0]; f->lut[i][1] = v[1]; f->lut[i][2] = v[2]; f->lut[i][3] = n >= 4 ? v[3] : 1; }
    }
    qd_free(q, in); qd_free(q, out);
}
/* CGShadingCreateAxial(cs, CGPoint start, CGPoint end, function, bool extendStart, bool extendEnd) */
static void f_CGShadingCreateAxial(qd_t *q)
{
    shading_t *s = calloc(1, sizeof *s);
    cs_t *cs = get(q, A(0), K_CS);
    s->ncomp = cs ? cs->ncomp : 3;
    s->x0 = wf(A(1)); s->y0 = wf(A(2)); s->x1 = wf(A(3)); s->y1 = wf(A(4));
    s->fn = A(5); s->ext0 = (A(6) & 0xFF) != 0; s->ext1 = (A(7) & 0xFF) != 0;
    RET(new_handle(q, K_SHADING, s));
}
/* CGShadingCreateRadial(cs, CGPoint start, float startRadius, CGPoint end, float endRadius, fn, ext0, ext1) */
static void f_CGShadingCreateRadial(qd_t *q)
{
    shading_t *s = calloc(1, sizeof *s);
    cs_t *cs = get(q, A(0), K_CS);
    s->radial = 1;
    s->ncomp = cs ? cs->ncomp : 3;
    s->x0 = wf(A(1)); s->y0 = wf(A(2)); s->r0 = F(0); s->x1 = wf(A(4)); s->y1 = wf(A(5)); s->r1 = F(1);
    s->fn = A(7); s->ext0 = (A(8) & 0xFF) != 0; s->ext1 = (A(9) & 0xFF) != 0;
    RET(new_handle(q, K_SHADING, s));
}
static void f_CGShadingRelease(qd_t *q)
{
    shading_t *s = get(q, A(0), K_SHADING);
    if (!s || retain_count(q, A(0), -1) > 0) return;
    free(s); drop(q, A(0));
}
static void f_CGContextDrawShading(qd_t *q)
{
    ctx_t *c = C(q, A(0)); shading_t *sh = get(q, A(1), K_SHADING);
    if (!c || !sh) return;
    fn_t *f = get(q, sh->fn, K_FUNCTION);
    if (!f) return;
    sample_function(q, f, sh->ncomp);
    src_t s;
    memset(&s, 0, sizeof s);
    s.kind = 2; s.sh = sh; s.fn = f; s.alpha = c->gs.alpha;
    if (!xf_invert(c->gs.ctm, &s.inv)) return;
    path_t p = { 0 };
    path_move(&p, 0, 0); path_pt(&p, c->w, 0); path_pt(&p, c->w, c->h); path_pt(&p, 0, c->h); path_close(&p);
    fill_with(c, &p, 0, &s);
    path_free(&p);
}

/* patterns: CGPatternCreate(info, CGRect bounds, CGAffineTransform matrix, xStep, yStep, tiling,
 *                           bool isColored, const CGPatternCallbacks *{version, drawPattern, release}) */
static void f_CGPatternCreate(qd_t *q)
{
    pattern_t *p = calloc(1, sizeof *p);
    p->info = A(0);
    p->bx = wf(A(1)); p->by = wf(A(2)); p->bw = wf(A(3)); p->bh = wf(A(4));
    p->m = xf_words(q, 5);
    p->xs = F(0); p->ys = F(1);
    p->colored = (A(14) & 0xFF) != 0;
    uint32_t cb = A(15);
    if (cb) p->draw = qd_r32(q, cb + 4);
    RET(new_handle(q, K_PATTERN, p));
}
static void f_CGPatternRelease(qd_t *q)
{
    pattern_t *p = get(q, A(0), K_PATTERN);
    if (!p || retain_count(q, A(0), -1) > 0) return;
    free(p->tile); free(p); drop(q, A(0));
}
static void pattern_tile(qd_t *q, pattern_t *pt, const ctx_t *c)
{
    (void)c;
    if (pt->tile || !pt->draw) return;
    int tw = (int)ceil(pt->bw), th = (int)ceil(pt->bh);
    if (tw <= 0 || th <= 0 || tw > 2048 || th > 2048) return;
    uint32_t data = qd_malloc(q, (uint32_t)(tw * th * 4));
    memset(qd_ptr(q, data), 0, (size_t)tw * th * 4);
    ctx_t *tc = ctx_new(qd_ptr(q, data), data, tw, th, tw * 4);
    set_format(tc, 8, 32, 1 /* PremultipliedLast: RGBA */, 3);
    xf_t t = { 1, 0, 0, 1, -pt->bx, -pt->by };
    tc->gs.ctm = t;
    uint32_t h = new_handle(q, K_CTX, tc);
    uint32_t a[2] = { pt->info, h };
    qd_call(q, pt->draw, 2, a);
    pt->tw = tw; pt->th = th;
    pt->tile = malloc((size_t)tw * th * 4);
    memcpy(pt->tile, qd_ptr(q, data), (size_t)tw * th * 4);
    if (C(q, h)) { ctx_free(tc); drop(q, h); }
    qd_free(q, data);
}

/* text in a context (CGFont is handled by ATSUI/the font module): state only */
static void f_CGContextSetFontSize(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) c->gs.font_size = F(0); }
static void f_CGContextSetCharacterSpacing(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) c->gs.char_spacing = F(0); }
static void f_CGContextSetTextPosition(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) { c->gs.tx = F(0); c->gs.ty = F(1); } }
static void f_CGContextGetTextPosition(qd_t *q)   /* (ret *, ctx) */
{
    ctx_t *c = C(q, A(1));
    if (A(0)) { wrf(q, A(0), c ? (float)c->gs.tx : 0); wrf(q, A(0) + 4, c ? (float)c->gs.ty : 0); }
}
/* the text position is the translation of the text matrix: setting one sets the other */
static void f_CGContextSetTextMatrix(qd_t *q)
{
    ctx_t *c = C(q, A(0));
    if (!c) return;
    c->gs.text_matrix = xf_words(q, 1);
    c->gs.tx = c->gs.text_matrix.tx; c->gs.ty = c->gs.text_matrix.ty;
}
static void f_CGContextGetTextMatrix(qd_t *q)
{
    ctx_t *c = C(q, A(1));
    xf_t m = c ? c->gs.text_matrix : ident;
    if (c) { m.tx = c->gs.tx; m.ty = c->gs.ty; }
    xf_write(q, A(0), m);
}
static void f_CGContextSetTextDrawingMode(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) c->gs.text_mode = (int)A(1); }
static void f_CGContextSetFont(qd_t *q) { ctx_t *c = C(q, A(0)); if (c) c->gs.font = A(1); }

/* ---- for the text module: a coverage bitmap painted with the fill colour ---- */
typedef struct { const uint8_t *m; int mw, mh, ox, oy; } mask_arg_t;
/* (ox, oy): device pixel of the mask's top-left, rows going down */
int qd_cg_draw_coverage(qd_t *q, uint32_t ctxh, const uint8_t *mask, int mw, int mh, int ox, int oy, const float rgba[4])
{
    ctx_t *c = C(q, ctxh);
    if (!c) return 0;
    rgba_t col = { rgba[0], rgba[1], rgba[2], rgba[3] };
    if (!rgba[3] && !rgba[0] && !rgba[1] && !rgba[2]) col = c->gs.fill;
    src_t s;
    solid(&s, &col, c->gs.alpha);
    float *cov = malloc(sizeof(float) * (c->w + 2));
    for (int j = 0; j < mh; j++) {
        int y = oy + j;
        if (y < 0 || y >= c->h) continue;
        int x0 = ox < 0 ? 0 : ox, x1 = ox + mw > c->w ? c->w : ox + mw;
        if (x1 <= x0) continue;
        for (int x = x0; x < x1; x++) cov[x] = mask[(size_t)j * mw + (x - ox)] / 255.f;
        paint_span(c, y, x0, x1, cov, &s);
    }
    free(cov);
    return 1;
}
/* the device position of a user-space point (y down, pixels), and the context's CTM scale */
int qd_cg_user_to_device(qd_t *q, uint32_t ctxh, double x, double y, double *dx, double *dy, double m[4])
{
    ctx_t *c = C(q, ctxh);
    if (!c) return 0;
    double px, py;
    xf_apply(&c->gs.ctm, x, y, &px, &py);
    *dx = px; *dy = c->h - py;
    if (m) { m[0] = c->gs.ctm.a; m[1] = c->gs.ctm.b; m[2] = c->gs.ctm.c; m[3] = c->gs.ctm.d; }
    return 1;
}
int qd_cg_is_context(qd_t *q, uint32_t h) { return C(q, h) != NULL; }
/* text state for the text module: font, size, text matrix (a b c d tx ty), position, character spacing */
/* for CoreText (qd_coretext.c): a CGColor's components, a path's bounding box */
int qd_cg_color_rgba(qd_t *q, uint32_t h, float rgba[4])
{
    color_t *k = get(q, h, K_COLOR);
    if (!k) return 0;
    rgba[0] = k->c.r; rgba[1] = k->c.g; rgba[2] = k->c.b; rgba[3] = k->c.a;
    return 1;
}
int qd_cg_path_bounds(qd_t *q, uint32_t h, double r[4])
{
    path_t *p = get(q, h, K_PATH);
    if (!p || !p->n) return 0;
    double x0 = p->p[0].x, y0 = p->p[0].y, x1 = x0, y1 = y0;
    for (int i = 1; i < p->n; i++) {
        if (p->p[i].x < x0) x0 = p->p[i].x;
        if (p->p[i].x > x1) x1 = p->p[i].x;
        if (p->p[i].y < y0) y0 = p->p[i].y;
        if (p->p[i].y > y1) y1 = p->p[i].y;
    }
    r[0] = x0; r[1] = y0; r[2] = x1 - x0; r[3] = y1 - y0;
    return 1;
}
int qd_cg_text_state(qd_t *q, uint32_t ctxh, uint32_t *font, double *size, double tm[6], double *tx, double *ty, double *spacing)
{
    ctx_t *c = C(q, ctxh);
    if (!c) return 0;
    *font = c->gs.font; *size = c->gs.font_size; *tx = c->gs.tx; *ty = c->gs.ty; *spacing = c->gs.char_spacing;
    xf_t m = c->gs.text_matrix;
    tm[0] = m.a; tm[1] = m.b; tm[2] = m.c; tm[3] = m.d; tm[4] = m.tx; tm[5] = m.ty;
    return 1;
}
void qd_cg_set_text_position(qd_t *q, uint32_t ctxh, double tx, double ty)
{
    ctx_t *c = C(q, ctxh);
    if (c) { c->gs.tx = tx; c->gs.ty = ty; }
}
void qd_cg_set_font(qd_t *q, uint32_t ctxh, uint32_t font, double size)
{
    ctx_t *c = C(q, ctxh);
    if (c) { c->gs.font = font; c->gs.font_size = size; }
}
/* CFRetain/CFRelease on Quartz objects; the last release frees contexts, paths and images */
int qd_cg_refcount(qd_t *q, uint32_t h, int delta)
{
    if (!h || h >= QD_SPACE - 16 || qd_r32(q, h) != CG_MAGIC) return -1;
    int kind = (int)qd_r32(q, h + 4);
    if (delta > 0) return retain_count(q, h, delta);
    switch (kind) {
    case K_CTX: ctx_release(q, h); break;
    case K_PATH: { uint32_t a = h; q->p.cpu.gpr[3] = a; f_CGPathRelease(q); break; }
    case K_IMAGE: q->p.cpu.gpr[3] = h; f_CGImageRelease(q); break;
    case K_COLOR: color_release(q, h); break;
    default: retain_count(q, h, -1); break;
    }
    return 0;
}
/* ---- Appearance Manager / HITheme: a free, Aqua-like look drawn with the renderer above.
 * HIThemeDraw* take a CGContext; the older DrawTheme* draw into the current QuickDraw port. ---- */
void qd_rgn_rect(qd_t *q, uint32_t rgn, int t, int l, int b, int r);
uint32_t qd_current_port(void);
typedef struct { float r, g, b; } tc_t;
static const tc_t TC_BORDER = { .48f, .48f, .50f }, TC_LIGHT = { .99f, .99f, .99f }, TC_MID = { .86f, .86f, .87f },
                  TC_BLUE_T = { .64f, .80f, .98f }, TC_BLUE_B = { .25f, .53f, .90f }, TC_BLUE_E = { .18f, .33f, .60f },
                  TC_PRESS_T = { .70f, .72f, .76f }, TC_PRESS_B = { .80f, .82f, .86f };
enum { TS_INACTIVE = 0, TS_ACTIVE = 1, TS_PRESSED = 2, TS_UNAVAIL = 7, TS_UNAVAIL_INACTIVE = 8 };

static void th_fill(ctx_t *c, path_t *p, tc_t k, float a)
{
    rgba_t col; set_rgba(&col, k.r, k.g, k.b, a);
    src_t s; solid(&s, &col, c->gs.alpha);
    fill_with(c, p, 0, &s);
    path_free(p);
}
static void th_rect(ctx_t *c, double x, double y, double w, double h, tc_t k, float a)
{
    if (w <= 0 || h <= 0) return;
    path_t p = { 0 }; path_rect(&p, &c->gs.ctm, x, y, w, h); th_fill(c, &p, k, a);
}
static void th_rrect_path(path_t *p, const xf_t *m, double x, double y, double w, double h, double r)
{
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    if (r <= 0.01) { path_rect(p, m, x, y, w, h); return; }
    double px, py;
    xf_apply(m, x + w - r, y, &px, &py); path_move(p, px, py);
    path_arc(p, m, x + w - r, y + r, r, -M_PI / 2, 0, 0);
    path_arc(p, m, x + w - r, y + h - r, r, 0, M_PI / 2, 0);
    path_arc(p, m, x + r, y + h - r, r, M_PI / 2, M_PI, 0);
    path_arc(p, m, x + r, y + r, r, M_PI, 1.5 * M_PI, 0);
    path_close(p);
}
static void th_rrect(ctx_t *c, double x, double y, double w, double h, double r, tc_t k, float a)
{
    if (w <= 0 || h <= 0) return;
    path_t p = { 0 }; th_rrect_path(&p, &c->gs.ctm, x, y, w, h, r); th_fill(c, &p, k, a);
}
static void th_ellipse(ctx_t *c, double x, double y, double w, double h, tc_t k, float a)
{
    if (w <= 0 || h <= 0) return;
    path_t p = { 0 };
    xf_t m = { w / 2, 0, 0, h / 2, x + w / 2, y + h / 2 };
    m = xf_mul(m, c->gs.ctm);
    double px, py; xf_apply(&m, 1, 0, &px, &py); path_move(&p, px, py);
    path_arc(&p, &m, 0, 0, 1, 0, 2 * M_PI, 0);
    path_close(&p);
    th_fill(c, &p, k, a);
}
/* user space "top": flipped (HIView) contexts grow downwards */
static int th_flipped(const ctx_t *c) { return c->gs.ctm.d < 0; }
static double th_row(const ctx_t *c, double y, double h, double d, double sh) { return th_flipped(c) ? y + d : y + h - d - sh; }
/* a vertical gradient (top -> bottom) clipped to a rounded rectangle, in horizontal strips */
static void th_grad(ctx_t *c, double x, double y, double w, double h, double r, tc_t top, tc_t bot, float a)
{
    if (w <= 0 || h <= 0) return;
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    int n = (int)ceil(h); if (n < 1) n = 1;
    double sh = h / n;
    for (int i = 0; i < n; i++) {
        double d = (i + 0.5) * sh, in = 0, e = d < r ? r - d : (d > h - r ? d - (h - r) : 0);
        if (e > 0) in = r - sqrt(fmax(0, r * r - e * e));
        float t = n > 1 ? (float)i / (n - 1) : 0;
        tc_t k = { top.r + (bot.r - top.r) * t, top.g + (bot.g - top.g) * t, top.b + (bot.b - top.b) * t };
        th_rect(c, x + in, th_row(c, y, h, i * sh, sh), w - 2 * in, sh, k, a);
    }
}
/* an outlined rounded box with a gradient inside */
static void th_box(ctx_t *c, double x, double y, double w, double h, double r, tc_t edge, tc_t top, tc_t bot, float a)
{
    th_rrect(c, x, y, w, h, r, edge, a);
    th_grad(c, x + 1, y + 1, w - 2, h - 2, r > 1 ? r - 1 : 0, top, bot, a);
}
/* a thick line as a quad */
static void th_line(ctx_t *c, double x0, double y0, double x1, double y1, double lw, tc_t k, float a)
{
    double dx = x1 - x0, dy = y1 - y0, l = hypot(dx, dy);
    if (l <= 0) return;
    double nx = -dy / l * lw / 2, ny = dx / l * lw / 2, px, py;
    path_t p = { 0 };
    xf_apply(&c->gs.ctm, x0 + nx, y0 + ny, &px, &py); path_move(&p, px, py);
    xf_apply(&c->gs.ctm, x1 + nx, y1 + ny, &px, &py); path_pt(&p, px, py);
    xf_apply(&c->gs.ctm, x1 - nx, y1 - ny, &px, &py); path_pt(&p, px, py);
    xf_apply(&c->gs.ctm, x0 - nx, y0 - ny, &px, &py); path_pt(&p, px, py);
    path_close(&p);
    th_fill(c, &p, k, a);
}
static void th_tri(ctx_t *c, double x0, double y0, double x1, double y1, double x2, double y2, tc_t k, float a)
{
    double px, py;
    path_t p = { 0 };
    xf_apply(&c->gs.ctm, x0, y0, &px, &py); path_move(&p, px, py);
    xf_apply(&c->gs.ctm, x1, y1, &px, &py); path_pt(&p, px, py);
    xf_apply(&c->gs.ctm, x2, y2, &px, &py); path_pt(&p, px, py);
    path_close(&p);
    th_fill(c, &p, k, a);
}
/* a small arrow centred in (cx, cy): dir 0 up, 1 down, 2 left, 3 right (screen sense) */
static void th_arrow(ctx_t *c, double cx, double cy, double s, int dir, tc_t k, float a)
{
    double u = th_flipped(c) ? -1 : 1;   /* user-space y of "up" */
    switch (dir) {
    case 0: th_tri(c, cx - s, cy - u * s / 2, cx + s, cy - u * s / 2, cx, cy + u * s / 2, k, a); break;
    case 1: th_tri(c, cx - s, cy + u * s / 2, cx + s, cy + u * s / 2, cx, cy - u * s / 2, k, a); break;
    case 2: th_tri(c, cx + s / 2, cy - s, cx + s / 2, cy + s, cx - s / 2, cy, k, a); break;
    default: th_tri(c, cx - s / 2, cy - s, cx - s / 2, cy + s, cx + s / 2, cy, k, a); break;
    }
}
static float th_alpha(int state) { return state == TS_UNAVAIL || state == TS_UNAVAIL_INACTIVE ? .5f : 1.f; }

/* button kinds */
enum { BK_PUSH = 0, BK_CHECK = 1, BK_RADIO = 2, BK_BEVEL = 3, BK_ARROW = 4, BK_POPUP = 5, BK_DISCLOSURE = 6, BK_INCDEC = 7,
       BK_LISTHEADER = 10, BK_CHECK_SMALL = 13, BK_RADIO_SMALL = 14, BK_COMBO = 16, BK_COMBO_SMALL = 17, BK_COMBO_MINI = 18,
       BK_CHECK_MINI = 19, BK_RADIO_MINI = 20 };
/* draws a button; returns the label rectangle */
static void th_button(ctx_t *c, double x, double y, double w, double h, int kind, int state, int value, int adorn, double lab[4])
{
    float a = th_alpha(state);
    int pressed = state == TS_PRESSED, def = (adorn & 1) && state != TS_INACTIVE;
    tc_t top = pressed ? TC_PRESS_T : TC_LIGHT, bot = pressed ? TC_PRESS_B : TC_MID, edge = TC_BORDER;
    if (def && !pressed) { top = TC_BLUE_T; bot = TC_BLUE_B; edge = TC_BLUE_E; }
    lab[0] = x + 8; lab[1] = y; lab[2] = w - 16; lab[3] = h;
    int fl = th_flipped(c);
    switch (kind) {
    case BK_CHECK: case BK_CHECK_SMALL: case BK_CHECK_MINI:
    case BK_RADIO: case BK_RADIO_SMALL: case BK_RADIO_MINI: {
        int radio = kind == BK_RADIO || kind == BK_RADIO_SMALL || kind == BK_RADIO_MINI;
        double s = kind == BK_CHECK || kind == BK_RADIO ? 14 : kind == BK_CHECK_SMALL || kind == BK_RADIO_SMALL ? 12 : 10;
        if (s > h) s = h;
        double bx = x + 1, by = y + (h - s) / 2;
        tc_t t2 = value ? TC_BLUE_T : top, b2 = value ? TC_BLUE_B : bot;
        if (radio) {
            th_ellipse(c, bx, by, s, s, value ? TC_BLUE_E : edge, a);
            th_ellipse(c, bx + 1, by + 1, s - 2, s - 2, t2, a);
            th_grad(c, bx + 2, by + 2, s - 4, s - 4, (s - 4) / 2, t2, b2, a);
            if (value == 1) th_ellipse(c, bx + s / 2 - s / 7, by + s / 2 - s / 7, 2 * s / 7, 2 * s / 7, (tc_t){ .08f, .08f, .12f }, a);
        } else {
            th_box(c, bx, by, s, s, 2.5, value ? TC_BLUE_E : edge, t2, b2, a);
            tc_t ink = { .08f, .08f, .12f };
            if (value == 1) {   /* a tick */
                double u = fl ? 1 : -1, cy = by + s / 2;
                th_line(c, bx + s * .22, cy, bx + s * .44, cy + u * s * .26, s * .14, ink, a);
                th_line(c, bx + s * .44, cy + u * s * .26, bx + s * .80, cy - u * s * .34, s * .14, ink, a);
            } else if (value == 2) th_rect(c, bx + s * .25, by + s * .44, s * .5, s * .14, ink, a);
        }
        lab[0] = bx + s + 4; lab[2] = x + w - lab[0];
        break;
    }
    case BK_DISCLOSURE: {
        double s = h < 13 ? h : 13, cx = x + s / 2 + 1, cy = y + h / 2;
        th_arrow(c, cx, cy, s * .3, value ? 1 : 3, (tc_t){ .35f, .35f, .37f }, a);
        lab[0] = x + s + 4; lab[2] = x + w - lab[0];
        break;
    }
    case BK_LISTHEADER: {
        tc_t t = value ? TC_BLUE_T : (tc_t){ .97f, .97f, .97f }, b = value ? TC_BLUE_B : (tc_t){ .87f, .87f, .88f };
        th_grad(c, x, y, w, h, 0, t, b, a);
        th_rect(c, x, th_row(c, y, h, h - 1, 1), w, 1, (tc_t){ .55f, .55f, .57f }, a);
        th_rect(c, x + w - 1, y + 3, 1, h - 6, (tc_t){ .68f, .68f, .70f }, a);
        lab[0] = x + 4; lab[2] = w - 8;
        if (value) th_arrow(c, x + w - 10, y + h / 2, 3.5, adorn & 0x80 ? 0 : 1, (tc_t){ .15f, .15f, .2f }, a);
        break;
    }
    case BK_ARROW:
        th_box(c, x, y, w, h, 3, edge, top, bot, a);
        th_arrow(c, x + w / 2, y + h / 2, 3.5, 1, (tc_t){ .15f, .15f, .2f }, a);
        break;
    case BK_INCDEC: {
        double hh = h / 2;
        th_box(c, x, y, w, h, 4, edge, top, bot, a);
        th_rect(c, x + 1, y + hh, w - 2, 1, edge, a);
        th_arrow(c, x + w / 2, th_row(c, y, h, hh / 2, 0), 3, 0, (tc_t){ .15f, .15f, .2f }, a);
        th_arrow(c, x + w / 2, th_row(c, y, h, hh + hh / 2, 0), 3, 1, (tc_t){ .15f, .15f, .2f }, a);
        break;
    }
    case BK_POPUP: case BK_COMBO: case BK_COMBO_SMALL: case BK_COMBO_MINI: {
        double cap = h < 18 ? 16 : 20;
        if (kind == BK_POPUP) th_box(c, x, y, w, h, 4, edge, top, bot, a);
        else {   /* combo: a white field plus the cap */
            th_rect(c, x, y, w - cap + 1, h, (tc_t){ .55f, .55f, .57f }, a);
            th_rect(c, x + 1, y + 1, w - cap - 1, h - 2, TC_LIGHT, a);
        }
        th_box(c, x + w - cap, y, cap, h, 4, TC_BLUE_E, pressed ? TC_BLUE_B : TC_BLUE_T, pressed ? TC_BLUE_E : TC_BLUE_B, a);
        tc_t wh = { 1, 1, 1 };
        if (kind == BK_POPUP) {
            th_arrow(c, x + w - cap / 2, th_row(c, y, h, h / 2 - 3.5, 0), 3, 0, wh, a);
            th_arrow(c, x + w - cap / 2, th_row(c, y, h, h / 2 + 3.5, 0), 3, 1, wh, a);
        } else th_arrow(c, x + w - cap / 2, y + h / 2, 3.5, 1, wh, a);
        lab[0] = x + 8; lab[2] = w - cap - 12;
        break;
    }
    default: {   /* push, bevel, round and textured variants */
        double r = kind == BK_PUSH ? (h > 12 ? 6 : h / 2) : kind == 11 || kind == 12 ? h / 2 : 3;
        if (kind == BK_PUSH && h > 6) {   /* Aqua push buttons sit inside their bounds with a drop shadow */
            th_rrect(c, x + 1, th_flipped(c) ? y + 2 : y, w - 2, h - 2, r, (tc_t){ 0, 0, 0 }, a * .12f);
            th_box(c, x + 1, th_flipped(c) ? y + 1 : y + 1, w - 2, h - 3, r, edge, top, bot, a);
        } else th_box(c, x, y, w, h, r, edge, top, bot, a);
        if (value == 1 && kind != BK_PUSH) th_rrect(c, x + 1, y + 1, w - 2, h - 2, r, (tc_t){ 0, 0, 0 }, a * .15f);
        break;
    }
    }
}
static void th_focus(ctx_t *c, double x, double y, double w, double h, double r)
{
    tc_t k = { .35f, .58f, .95f };
    for (int i = 1; i <= 3; i++) {
        float a = i == 1 ? .75f : i == 2 ? .45f : .2f;
        th_rect(c, x - i, y - i, w + 2 * i, 1, k, a);
        th_rect(c, x - i, y + h + i - 1, w + 2 * i, 1, k, a);
        th_rect(c, x - i, y - i + 1, 1, h + 2 * i - 2, k, a);
        th_rect(c, x + w + i - 1, y - i + 1, 1, h + 2 * i - 2, k, a);
    }
    (void)r;
}
/* text fields and list boxes: a 1-pixel frame, darker at the top */
static void th_frame(ctx_t *c, double x, double y, double w, double h, int state, int focused)
{
    float a = th_alpha(state);
    tc_t side = { .62f, .62f, .64f }, topc = { .45f, .45f, .47f };
    th_rect(c, x, th_row(c, y, h, 0, 1), w, 1, topc, a);
    th_rect(c, x, th_row(c, y, h, h - 1, 1), w, 1, side, a);
    th_rect(c, x, y + 1, 1, h - 2, side, a);
    th_rect(c, x + w - 1, y + 1, 1, h - 2, side, a);
    if (focused) th_focus(c, x, y, w, h, 0);
}
static void th_header(ctx_t *c, double x, double y, double w, double h, int state)
{
    th_grad(c, x, y, w, h, 0, (tc_t){ .94f, .94f, .94f }, (tc_t){ .83f, .83f, .84f }, th_alpha(state) * (state == TS_INACTIVE ? .7f : 1));
    th_rect(c, x, th_row(c, y, h, h - 1, 1), w, 1, (tc_t){ .55f, .55f, .57f }, 1);
}
static void th_placard(ctx_t *c, double x, double y, double w, double h, int state)
{
    th_box(c, x, y, w, h, 0, (tc_t){ .6f, .6f, .62f }, (tc_t){ .97f, .97f, .97f }, (tc_t){ .87f, .87f, .88f }, th_alpha(state));
}
static void th_groupbox(ctx_t *c, double x, double y, double w, double h, int secondary)
{
    th_rrect(c, x, y, w, h, 4, (tc_t){ 0, 0, 0 }, secondary ? .10f : .16f);
    th_rrect(c, x + 1, y + 1, w - 2, h - 2, 3, (tc_t){ .91f, .91f, .91f }, 1);
    th_rrect(c, x + 1, y + 1, w - 2, h - 2, 3, (tc_t){ 0, 0, 0 }, secondary ? .02f : .05f);
}
static void th_tabpane(ctx_t *c, double x, double y, double w, double h, int state)
{
    th_rrect(c, x, y, w, h, 4, (tc_t){ .58f, .58f, .60f }, th_alpha(state));
    th_rrect(c, x + 1, y + 1, w - 2, h - 2, 3, (tc_t){ .93f, .93f, .93f }, 1);
}
/* tab styles: NonFront 0, NonFrontPressed 1, NonFrontInactive 2, Front 3, FrontInactive 4, NonFrontUnavailable 5, FrontUnavailable 6 */
static void th_tab(ctx_t *c, double x, double y, double w, double h, int style)
{
    int front = style == 3 || style == 4 || style == 6;
    float a = style >= 5 ? .5f : 1;
    if (front && style == 3) th_box(c, x, y, w, h, 3, TC_BLUE_E, TC_BLUE_T, TC_BLUE_B, a);
    else if (style == 1) th_box(c, x, y, w, h, 3, TC_BORDER, TC_PRESS_T, TC_PRESS_B, a);
    else th_box(c, x, y, w, h, 3, TC_BORDER, TC_LIGHT, TC_MID, a * (style == 2 || style == 4 ? .7f : 1));
}
/* tracks (scroll bars, sliders, progress bars) */
typedef struct { int kind, horiz; double x, y, w, h; int32_t min, max, value, view; int enable, press; } track_t;
enum { TK_SCROLL = 0, TK_SCROLL_SMALL = 1, TK_SLIDER = 2, TK_PROGRESS = 3, TK_INDET = 4, TK_RELEVANCE = 5, TK_INDET_L = 6, TK_PROGRESS_L = 7 };
static int track_is_scroll(int k) { return k == TK_SCROLL || k == TK_SCROLL_SMALL || k == 8 || k == 10; }
/* along-axis geometry: arrow length, thumb start and length (from the start edge of the track) */
static void track_geom(const track_t *t, double *arrow, double *tpos, double *tlen)
{
    double len = t->horiz ? t->w : t->h, thick = t->horiz ? t->h : t->w;
    double ar = track_is_scroll(t->kind) ? (thick < 13 ? 11 : 15) : 0;
    if (len < 2 * ar + 8) ar = 0;
    double avail = len - 2 * ar, range = (double)t->max - t->min;
    double tl = track_is_scroll(t->kind) ? (range > 0 ? avail * t->view / (range + t->view) : avail) : thick;
    if (tl < 16) tl = 16;
    if (tl > avail) tl = avail;
    double frac = range > 0 ? ((double)t->value - t->min) / range : 0;
    if (frac < 0) frac = 0; if (frac > 1) frac = 1;
    *arrow = ar; *tlen = tl; *tpos = ar + frac * (avail - tl);
}
/* a segment along the track, from 'from' (screen top/left) for 'len' */
static void track_seg(const ctx_t *c, const track_t *t, double from, double len, double *sx, double *sy, double *sw, double *sh)
{
    if (t->horiz) { *sx = t->x + from; *sy = t->y; *sw = len; *sh = t->h; }
    else { *sx = t->x; *sw = t->w; *sh = len; *sy = th_row(c, t->y, t->h, from, len); }
}
static void th_track(ctx_t *c, const track_t *t)
{
    float a = t->enable ? 1 : .5f;
    double sx, sy, sw, sh, ar, tp, tl;
    track_geom(t, &ar, &tp, &tl);
    double len = t->horiz ? t->w : t->h;
    if (track_is_scroll(t->kind)) {
        tc_t g0 = { .80f, .80f, .82f }, g1 = { .96f, .96f, .96f };
        if (t->horiz) th_grad(c, t->x, t->y, t->w, t->h, 0, g0, g1, a);
        else th_rect(c, t->x, t->y, t->w, t->h, g1, a), th_rect(c, t->x, t->y, 1, t->h, g0, a);
        tc_t ink = { .25f, .25f, .3f };
        if (ar > 0) {
            for (int e = 0; e < 2; e++) {
                track_seg(c, t, e ? len - ar : 0, ar, &sx, &sy, &sw, &sh);
                th_box(c, sx, sy, sw, sh, 0, (tc_t){ .62f, .62f, .64f }, TC_LIGHT, TC_MID, a);
                th_arrow(c, sx + sw / 2, sy + sh / 2, 3, t->horiz ? (e ? 3 : 2) : (e ? 1 : 0), ink, a);
            }
        }
        if (t->max > t->min && t->enable) {
            track_seg(c, t, tp, tl, &sx, &sy, &sw, &sh);
            double r = (t->horiz ? sh : sw) / 2 - 1;
            th_box(c, sx + 1, sy + 1, sw - 2, sh - 2, r, TC_BLUE_E, TC_BLUE_T, TC_BLUE_B, a);
        }
    } else if (t->kind == TK_SLIDER || t->kind == 9 || t->kind == 11) {
        double thick = t->horiz ? t->h : t->w, g = 5;
        if (t->horiz) th_rrect(c, t->x + 2, t->y + (thick - g) / 2, t->w - 4, g, 2.5, (tc_t){ .6f, .6f, .62f }, a);
        else th_rrect(c, t->x + (thick - g) / 2, t->y + 2, g, t->h - 4, 2.5, (tc_t){ .6f, .6f, .62f }, a);
        track_seg(c, t, tp, tl, &sx, &sy, &sw, &sh);
        th_ellipse(c, sx + 1, sy + 1, sw - 2, sh - 2, TC_BLUE_E, a);
        th_ellipse(c, sx + 2, sy + 2, sw - 4, sh - 4, TC_BLUE_T, a);
    } else {   /* progress bars */
        th_box(c, t->x, t->y, t->w, t->h, 2, (tc_t){ .5f, .5f, .52f }, (tc_t){ .90f, .90f, .92f }, (tc_t){ .97f, .97f, .97f }, a);
        double range = (double)t->max - t->min, frac = range > 0 ? ((double)t->value - t->min) / range : 0;
        if (t->kind == TK_INDET || t->kind == TK_INDET_L) frac = 1;
        if (frac > 1) frac = 1;
        if (frac > 0) {
            if (t->horiz) th_grad(c, t->x + 1, t->y + 1, (t->w - 2) * frac, t->h - 2, 1, TC_BLUE_T, TC_BLUE_B, a);
            else { track_seg(c, t, (len - 2) * (1 - frac) + 1, (len - 2) * frac, &sx, &sy, &sw, &sh); th_rect(c, sx + 1, sy, sw - 2, sh, TC_BLUE_B, a); }
        }
    }
}
static void th_chasing(ctx_t *c, double x, double y, double w, double h, int idx)
{
    double cx = x + w / 2, cy = y + h / 2, r = (w < h ? w : h) / 2;
    for (int i = 0; i < 12; i++) {
        double an = i * M_PI / 6;
        float k = .25f + .75f * (float)((i - idx + 12) % 12) / 12;
        th_line(c, cx + cos(an) * r * .45, cy + sin(an) * r * .45, cx + cos(an) * r * .95, cy + sin(an) * r * .95, r * .16, (tc_t){ .4f, .4f, .4f }, 1 - k + .2f);
    }
}

/* HITheme: (const HIRect *, const info *, CGContextRef, orientation [, HIRect *out]) */
static int hirect(qd_t *q, uint32_t a, double r[4])
{
    if (!a) return 0;
    for (int i = 0; i < 4; i++) r[i] = rdf(q, a + 4 * i);
    return 1;
}
static void put_hirect(qd_t *q, uint32_t a, const double r[4]) { if (a) for (int i = 0; i < 4; i++) qd_w32(q, a + 4 * i, fw((float)r[i])); }
static void f_HIThemeDrawButton(qd_t *q)
{
    double r[4], lab[4];
    ctx_t *c = C(q, A(2));
    if (!hirect(q, A(0), r)) { RET(paramErr); return; }
    uint32_t in = A(1);
    int state = in ? qd_r32(q, in + 4) : 1, kind = in ? qd_r16(q, in + 8) : 0, value = in ? qd_r16(q, in + 10) : 0, adorn = in ? qd_r16(q, in + 12) : 0;
    lab[0] = r[0]; lab[1] = r[1]; lab[2] = r[2]; lab[3] = r[3];
    if (getenv("QRX_DARWIN_TRACE_UI"))
        fprintf(stderr, "qrx-darwin: theme button kind %d state %d value %d at %g,%g %gx%g ctm %g %g %g %g %g %g\n", kind, state, value, r[0], r[1], r[2], r[3],
                c ? c->gs.ctm.a : 0, c ? c->gs.ctm.b : 0, c ? c->gs.ctm.c : 0, c ? c->gs.ctm.d : 0, c ? c->gs.ctm.tx : 0, c ? c->gs.ctm.ty : 0);
    if (c) th_button(c, r[0], r[1], r[2], r[3], kind, state, value, adorn, lab);
    else { lab[0] = r[0] + 8; lab[2] = r[2] - 16; }
    put_hirect(q, A(4), lab);
    RET(noErr);
}
static void f_HIThemeGetButtonContentBounds(qd_t *q)   /* (const HIRect *, const info *, HIRect *out) */
{
    double r[4];
    if (!hirect(q, A(0), r)) { RET(paramErr); return; }
    int kind = A(1) ? qd_r16(q, A(1) + 8) : 0;
    double inset = kind == BK_CHECK || kind == BK_RADIO ? 18 : kind == BK_CHECK_SMALL || kind == BK_RADIO_SMALL ? 16 : 8;
    double o[4] = { r[0] + inset, r[1], r[2] - inset - (kind == BK_POPUP ? 20 : kind <= BK_RADIO || kind == BK_CHECK_SMALL || kind == BK_RADIO_SMALL ? 0 : 8), r[3] };
    put_hirect(q, A(2), o);
    RET(noErr);
}
static void f_HIThemeGetButtonBackgroundBounds(qd_t *q) { double r[4]; if (hirect(q, A(0), r)) put_hirect(q, A(2), r); RET(noErr); }
static void f_HIThemeDrawHeader(qd_t *q)
{
    double r[4]; ctx_t *c = C(q, A(2));
    if (c && hirect(q, A(0), r)) th_header(c, r[0], r[1], r[2], r[3], A(1) ? qd_r32(q, A(1) + 4) : 1);
    RET(noErr);
}
static void f_HIThemeDrawPlacard(qd_t *q)
{
    double r[4]; ctx_t *c = C(q, A(2));
    if (c && hirect(q, A(0), r)) th_placard(c, r[0], r[1], r[2], r[3], A(1) ? qd_r32(q, A(1) + 4) : 1);
    RET(noErr);
}
/* HIThemeBackgroundDrawInfo { version, state, kind }: TabPane 1, Placard 2, WindowHeader 3, ListViewWindowHeader 4, SecondaryGroupBox 5, Metal 6 */
static void f_HIThemeDrawBackground(qd_t *q)
{
    double r[4]; ctx_t *c = C(q, A(2));
    if (!c || !hirect(q, A(0), r)) { RET(noErr); return; }
    int state = A(1) ? qd_r32(q, A(1) + 4) : 1, kind = A(1) ? qd_r32(q, A(1) + 8) : 1;
    switch (kind) {
    case 2: th_placard(c, r[0], r[1], r[2], r[3], state); break;
    case 3: case 4: th_header(c, r[0], r[1], r[2], r[3], state); break;
    case 5: th_rect(c, r[0], r[1], r[2], r[3], (tc_t){ .88f, .88f, .88f }, 1); break;
    case 6: th_grad(c, r[0], r[1], r[2], r[3], 0, (tc_t){ .85f, .85f, .86f }, (tc_t){ .66f, .66f, .68f }, 1); break;
    default: th_rect(c, r[0], r[1], r[2], r[3], (tc_t){ .93f, .93f, .93f }, 1); break;
    }
    RET(noErr);
}
/* HIThemeFrameDrawInfo { version, kind, state, Boolean isFocused } */
static void f_HIThemeDrawFrame(qd_t *q)
{
    double r[4]; ctx_t *c = C(q, A(2));
    if (c && hirect(q, A(0), r)) th_frame(c, r[0], r[1], r[2], r[3], A(1) ? qd_r32(q, A(1) + 8) : 1, A(1) ? q->mem[A(1) + 12] : 0);
    RET(noErr);
}
static void f_HIThemeDrawFocusRect(qd_t *q)   /* (const HIRect *, Boolean, ctx, orientation) */
{
    double r[4]; ctx_t *c = C(q, A(2));
    if (c && (A(1) & 0xFF) && hirect(q, A(0), r)) th_focus(c, r[0], r[1], r[2], r[3], 0);
    RET(noErr);
}
static void f_HIThemeDrawGenericWell(qd_t *q)
{
    double r[4]; ctx_t *c = C(q, A(2));
    if (c && hirect(q, A(0), r)) {
        th_rect(c, r[0], r[1], r[2], r[3], (tc_t){ .55f, .55f, .57f }, 1);
        th_rect(c, r[0] + 1, r[1] + 1, r[2] - 2, r[3] - 2, (tc_t){ .97f, .97f, .97f }, 1);
    }
    RET(noErr);
}
/* HIThemeGroupBoxDrawInfo { version, state, kind: primary 0, secondary 1 } */
static void f_HIThemeDrawGroupBox(qd_t *q)
{
    double r[4]; ctx_t *c = C(q, A(2));
    if (c && hirect(q, A(0), r)) th_groupbox(c, r[0], r[1], r[2], r[3], A(1) ? qd_r32(q, A(1) + 8) == 1 : 0);
    RET(noErr);
}
static void f_HIThemeDrawTabPane(qd_t *q)
{
    double r[4]; ctx_t *c = C(q, A(2));
    if (c && hirect(q, A(0), r)) th_tabpane(c, r[0], r[1], r[2], r[3], A(1) ? qd_r32(q, A(1) + 4) : 1);
    RET(noErr);
}
/* HIThemeTabDrawInfo { version, ThemeTabStyle style, direction, size, adornment, kind, position } */
static void f_HIThemeDrawTab(qd_t *q)
{
    double r[4]; ctx_t *c = C(q, A(2));
    if (!hirect(q, A(0), r)) { RET(paramErr); return; }
    if (c) th_tab(c, r[0], r[1], r[2], r[3], A(1) ? (int)qd_r32(q, A(1) + 4) : 3);
    double lab[4] = { r[0] + 6, r[1], r[2] - 12, r[3] };
    put_hirect(q, A(4), lab);
    RET(noErr);
}
static void f_HIThemeDrawSeparator(qd_t *q)
{
    double r[4]; ctx_t *c = C(q, A(2));
    if (c && hirect(q, A(0), r)) {
        if (r[2] >= r[3]) th_rect(c, r[0], r[1] + r[3] / 2 - .5, r[2], 1, (tc_t){ .6f, .6f, .62f }, 1);
        else th_rect(c, r[0] + r[2] / 2 - .5, r[1], 1, r[3], (tc_t){ .6f, .6f, .62f }, 1);
    }
    RET(noErr);
}
/* HIThemePopupArrowDrawInfo { version, state, orientation: down 0 up 1 left 2 right 3, size } */
static void f_HIThemeDrawPopupArrow(qd_t *q)
{
    double r[4]; ctx_t *c = C(q, A(2));
    if (c && hirect(q, A(0), r)) {
        int o = A(1) ? qd_r16(q, A(1) + 8) : 0;
        th_arrow(c, r[0] + r[2] / 2, r[1] + r[3] / 2, (r[2] < r[3] ? r[2] : r[3]) / 3, o == 1 ? 0 : o == 2 ? 2 : o == 3 ? 3 : 1, (tc_t){ .1f, .1f, .12f }, 1);
    }
    RET(noErr);
}
static void f_HIThemeDrawChasingArrows(qd_t *q)   /* info { version, UInt32 index, state } */
{
    double r[4]; ctx_t *c = C(q, A(2));
    if (c && hirect(q, A(0), r)) th_chasing(c, r[0], r[1], r[2], r[3], A(1) ? qd_r32(q, A(1) + 4) : 0);
    RET(noErr);
}
static void f_HIThemeDrawMenuBackground(qd_t *q)
{
    double r[4]; ctx_t *c = C(q, A(2));
    if (c && hirect(q, A(0), r)) th_rect(c, r[0], r[1], r[2], r[3], (tc_t){ .97f, .97f, .97f }, .97f);
    RET(noErr);
}
/* HIThemeTrackDrawInfo { version, ThemeTrackKind kind (16), HIRect bounds @8, min @24, max @28, value @32, reserved,
 *   attributes (16) @40, enableState (8) @42, filler, union { viewsize @44, pressState @48 } } */
static void hitrack(qd_t *q, uint32_t a, track_t *t)
{
    memset(t, 0, sizeof *t);
    t->kind = qd_r16(q, a + 4);
    t->x = rdf(q, a + 8); t->y = rdf(q, a + 12); t->w = rdf(q, a + 16); t->h = rdf(q, a + 20);
    t->min = qd_r32(q, a + 24); t->max = qd_r32(q, a + 28); t->value = qd_r32(q, a + 32);
    t->horiz = qd_r16(q, a + 40) & 1;
    t->enable = q->mem[a + 42] != 0;
    t->view = qd_r32(q, a + 44);
}
static void f_HIThemeDrawTrack(qd_t *q)   /* (const info *, const HIRect *ghost, ctx, orientation) */
{
    ctx_t *c = C(q, A(2));
    if (c && A(0)) { track_t t; hitrack(q, A(0), &t); th_track(c, &t); }
    RET(noErr);
}
static void f_HIThemeGetTrackThumbShape(qd_t *q) { (void)q; RET(-50); }
static void f_HIThemeGetTrackBounds(qd_t *q)   /* (const info *, HIRect *) */
{
    track_t t; if (!A(0)) { RET(paramErr); return; }
    hitrack(q, A(0), &t);
    double ar, tp, tl, o[4] = { t.x, t.y, t.w, t.h };
    track_geom(&t, &ar, &tp, &tl);
    if (t.horiz) { o[0] += ar; o[2] -= 2 * ar; } else { o[1] += ar; o[3] -= 2 * ar; }
    put_hirect(q, A(1), o);
    RET(noErr);
}
static void f_HIThemeDrawTextBox(qd_t *q) { (void)q; RET(noErr); }

/* the older Appearance Manager calls draw into the current port: a context over it, QD rectangles mapped
 * to its bottom-left origin */
typedef struct { uint32_t h; ctx_t *c; int pt, pl, ph; } qdth_t;
static int qdth_begin(qd_t *q, qdth_t *s)
{
    uint32_t port = qd_current_port();
    int t, l, b, r;
    memset(s, 0, sizeof *s);
    if (!port || !qd_port_rect(q, port, &t, &l, &b, &r)) return 0;
    s->h = ctx_for_port(q, port);
    s->c = s->h ? C(q, s->h) : NULL;
    if (s->c) { s->c->gs.ctm.tx = 0; s->c->gs.ctm.ty = 0; }     /* qdth_rect places relative to the port */
    s->pt = t; s->pl = l; s->ph = b - t;
    return s->c != NULL;
}
static void qdth_end(qd_t *q, qdth_t *s) { if (s->h) ctx_release(q, s->h); }
static void qdth_rect(qd_t *q, const qdth_t *s, uint32_t a, double r[4])
{
    int t = (int16_t)qd_r16(q, a), l = (int16_t)qd_r16(q, a + 2), b = (int16_t)qd_r16(q, a + 4), rr = (int16_t)qd_r16(q, a + 6);
    r[0] = l - s->pl; r[1] = s->ph - (b - s->pt); r[2] = rr - l; r[3] = b - t;
}
/* DrawThemeButton(const Rect *, ThemeButtonKind, const ThemeButtonDrawInfo * { state, value, adornment }, prev, erase, label, refcon) */
static void f_DrawThemeButton(qd_t *q)
{
    qdth_t s; double r[4], lab[4];
    if (!A(0) || !qdth_begin(q, &s)) { RET(noErr); return; }
    qdth_rect(q, &s, A(0), r);
    uint32_t in = A(2);
    th_button(s.c, r[0], r[1], r[2], r[3], (int)A(1), in ? qd_r32(q, in) : 1, in ? qd_r16(q, in + 4) : 0, in ? qd_r16(q, in + 6) : 0, lab);
    qdth_end(q, &s);
    RET(noErr);
}
static void f_DrawThemeWindowHeader(qd_t *q)   /* (const Rect *, state) */
{
    qdth_t s; double r[4];
    if (A(0) && qdth_begin(q, &s)) { qdth_rect(q, &s, A(0), r); th_header(s.c, r[0], r[1], r[2], r[3], A(1)); qdth_end(q, &s); }
    RET(noErr);
}
static void f_DrawThemePlacard(qd_t *q)
{
    qdth_t s; double r[4];
    if (A(0) && qdth_begin(q, &s)) { qdth_rect(q, &s, A(0), r); th_placard(s.c, r[0], r[1], r[2], r[3], A(1)); qdth_end(q, &s); }
    RET(noErr);
}
static void f_DrawThemeEditTextFrame(qd_t *q)
{
    qdth_t s; double r[4];
    if (A(0) && qdth_begin(q, &s)) { qdth_rect(q, &s, A(0), r); th_frame(s.c, r[0] - 1, r[1] - 1, r[2] + 2, r[3] + 2, A(1), 0); qdth_end(q, &s); }
    RET(noErr);
}
static void f_DrawThemeFocusRect(qd_t *q)   /* (const Rect *, Boolean) */
{
    qdth_t s; double r[4];
    if (A(0) && (A(1) & 0xFF) && qdth_begin(q, &s)) { qdth_rect(q, &s, A(0), r); th_focus(s.c, r[0], r[1], r[2], r[3], 0); qdth_end(q, &s); }
    RET(noErr);
}
static void f_DrawThemePrimaryGroup(qd_t *q)
{
    qdth_t s; double r[4];
    if (A(0) && qdth_begin(q, &s)) { qdth_rect(q, &s, A(0), r); th_groupbox(s.c, r[0], r[1], r[2], r[3], 0); qdth_end(q, &s); }
    RET(noErr);
}
static void f_DrawThemeGenericWell(qd_t *q)   /* (const Rect *, state, Boolean fillCenter) */
{
    qdth_t s; double r[4];
    if (A(0) && qdth_begin(q, &s)) {
        qdth_rect(q, &s, A(0), r);
        th_rect(s.c, r[0], r[1], r[2], r[3], (tc_t){ .55f, .55f, .57f }, 1);
        if (A(2) & 0xFF) th_rect(s.c, r[0] + 1, r[1] + 1, r[2] - 2, r[3] - 2, (tc_t){ .97f, .97f, .97f }, 1);
        qdth_end(q, &s);
    }
    RET(noErr);
}
static void f_DrawThemeTabPane(qd_t *q)
{
    qdth_t s; double r[4];
    if (A(0) && qdth_begin(q, &s)) { qdth_rect(q, &s, A(0), r); th_tabpane(s.c, r[0], r[1], r[2], r[3], A(1)); qdth_end(q, &s); }
    RET(noErr);
}
static void f_DrawThemeTab(qd_t *q)   /* (const Rect *, ThemeTabStyle, direction, labelProc, refcon) */
{
    qdth_t s; double r[4];
    if (A(0) && qdth_begin(q, &s)) { qdth_rect(q, &s, A(0), r); th_tab(s.c, r[0], r[1], r[2], r[3], A(1)); qdth_end(q, &s); }
    RET(noErr);
}
static void f_DrawThemePopupArrow(qd_t *q)   /* (const Rect *, orientation, size, state, erase, refcon) */
{
    qdth_t s; double r[4];
    if (A(0) && qdth_begin(q, &s)) {
        qdth_rect(q, &s, A(0), r);
        int o = A(1);
        th_arrow(s.c, r[0] + r[2] / 2, r[1] + r[3] / 2, (r[2] < r[3] ? r[2] : r[3]) / 3, o == 1 ? 0 : o == 2 ? 2 : o == 3 ? 3 : 1, (tc_t){ .1f, .1f, .12f }, 1);
        qdth_end(q, &s);
    }
    RET(noErr);
}
static void f_DrawThemeChasingArrows(qd_t *q)   /* (const Rect *, index, state, erase, refcon) */
{
    qdth_t s; double r[4];
    if (A(0) && qdth_begin(q, &s)) { qdth_rect(q, &s, A(0), r); th_chasing(s.c, r[0], r[1], r[2], r[3], A(1)); qdth_end(q, &s); }
    RET(noErr);
}
static void f_DrawThemeFocusRegion(qd_t *q)   /* (RgnHandle, Boolean): its bounding box */
{
    qdth_t s; double r[4];
    uint32_t p = A(0) ? qd_r32(q, A(0)) : 0;
    if (p && (A(1) & 0xFF) && qdth_begin(q, &s)) { qdth_rect(q, &s, p + 2, r); th_focus(s.c, r[0], r[1], r[2], r[3], 0); qdth_end(q, &s); }
    RET(noErr);
}
/* ThemeTrackDrawInfo (mac68k alignment) { kind (16) @0, Rect bounds @2, min @10, max @14, value @18, reserved @22,
 *   attributes (16) @26, enableState (8) @28, filler @29, union { viewsize @30, pressState @34 } } — in QD coordinates */
static void qdtrack(qd_t *q, uint32_t a, track_t *t, int *bt, int *bl)
{
    memset(t, 0, sizeof *t);
    t->kind = qd_r16(q, a);
    int tt = (int16_t)qd_r16(q, a + 2), l = (int16_t)qd_r16(q, a + 4), b = (int16_t)qd_r16(q, a + 6), r = (int16_t)qd_r16(q, a + 8);
    t->x = l; t->y = tt; t->w = r - l; t->h = b - tt;
    t->min = qd_r32(q, a + 10); t->max = qd_r32(q, a + 14); t->value = qd_r32(q, a + 18);
    t->horiz = qd_r16(q, a + 26) & 1;
    t->enable = q->mem[a + 28] != 0;
    t->view = qd_r32(q, a + 30);
    if (bt) *bt = tt; if (bl) *bl = l;
}
static void f_DrawThemeTrack(qd_t *q)
{
    qdth_t s; track_t t;
    if (!A(0) || !qdth_begin(q, &s)) { RET(noErr); return; }
    qdtrack(q, A(0), &t, NULL, NULL);
    t.x -= s.pl; t.y = s.ph - (t.y + t.h - s.pt);
    th_track(s.c, &t);
    qdth_end(q, &s);
    RET(noErr);
}
static void f_DrawThemeListBoxFrame(qd_t *q) { f_DrawThemeEditTextFrame(q); }
/* part codes: up/left button 20, down/right 21, page up 22, page down 23, indicator 129 */
static int track_hit(const track_t *t, double px, double py)   /* point relative to the track's top-left, screen sense */
{
    if (px < 0 || py < 0 || px >= t->w || py >= t->h) return 0;
    double ar, tp, tl, len = t->horiz ? t->w : t->h, d = t->horiz ? px : py;
    track_geom(t, &ar, &tp, &tl);
    if (ar > 0 && d < ar) return 20;
    if (ar > 0 && d >= len - ar) return 21;
    if (d < tp) return 22;
    if (d >= tp + tl) return 23;
    return 129;
}
static void f_HitTestThemeTrack(qd_t *q)   /* (const ThemeTrackDrawInfo *, Point, AppearancePartCode *) -> Boolean */
{
    track_t t; int bt, bl;
    if (!A(0)) { RET(0); return; }
    qdtrack(q, A(0), &t, &bt, &bl);
    int v = (int16_t)(A(1) >> 16), h = (int16_t)(A(1) & 0xFFFF);
    int part = track_hit(&t, h - bl, v - bt);
    if (A(2)) qd_w16(q, A(2), (uint16_t)part);
    RET(part != 0);
}
/* (const Rect *bounds, enableState, pressState, Boolean horiz, Point, Rect *trackBounds, ControlPartCode *) -> Boolean */
static void f_HitTestThemeScrollBarArrows(qd_t *q)
{
    uint32_t ra = A(0);
    if (!ra) { RET(0); return; }
    int t = (int16_t)qd_r16(q, ra), l = (int16_t)qd_r16(q, ra + 2), b = (int16_t)qd_r16(q, ra + 4), r = (int16_t)qd_r16(q, ra + 6);
    track_t tk = { .kind = TK_SCROLL, .horiz = A(3) & 0xFF, .x = l, .y = t, .w = r - l, .h = b - t, .min = 0, .max = 0, .enable = 1 };
    double ar, tp, tl;
    track_geom(&tk, &ar, &tp, &tl);
    if (A(5)) {
        int at = t, al = l, ab = b, arr = r;
        if (tk.horiz) { al += (int)ar; arr -= (int)ar; } else { at += (int)ar; ab -= (int)ar; }
        qd_w16(q, A(5), (uint16_t)at); qd_w16(q, A(5) + 2, (uint16_t)al); qd_w16(q, A(5) + 4, (uint16_t)ab); qd_w16(q, A(5) + 6, (uint16_t)arr);
    }
    int v = (int16_t)(A(4) >> 16), h = (int16_t)(A(4) & 0xFFFF);
    int part = track_hit(&tk, h - l, v - t);
    if (part != 20 && part != 21) part = 0;
    if (A(6)) qd_w16(q, A(6), (uint16_t)part);
    RET(part != 0);
}
static void f_GetThemeTrackThumbRgn(qd_t *q)   /* (const ThemeTrackDrawInfo *, RgnHandle) */
{
    track_t t; int bt, bl;
    if (!A(0)) { RET(paramErr); return; }
    qdtrack(q, A(0), &t, &bt, &bl);
    double ar, tp, tl;
    track_geom(&t, &ar, &tp, &tl);
    if (t.horiz) qd_rgn_rect(q, A(1), bt, bl + (int)tp, bt + (int)t.h, bl + (int)(tp + tl));
    else qd_rgn_rect(q, A(1), bt + (int)tp, bl, bt + (int)(tp + tl), bl + (int)t.w);
    RET(noErr);
}
static void f_GetThemeTrackBounds(qd_t *q)   /* (const ThemeTrackDrawInfo *, Rect *) */
{
    track_t t; int bt, bl;
    if (!A(0) || !A(1)) { RET(paramErr); return; }
    qdtrack(q, A(0), &t, &bt, &bl);
    double ar, tp, tl;
    track_geom(&t, &ar, &tp, &tl);
    int T = bt, L = bl, B = bt + (int)t.h, R = bl + (int)t.w;
    if (t.horiz) { L += (int)ar; R -= (int)ar; } else { T += (int)ar; B -= (int)ar; }
    qd_w16(q, A(1), (uint16_t)T); qd_w16(q, A(1) + 2, (uint16_t)L); qd_w16(q, A(1) + 4, (uint16_t)B); qd_w16(q, A(1) + 6, (uint16_t)R);
    RET(noErr);
}
/* (ThemeScrollBarArrowStyle *): single arrows at each end */
static void f_GetThemeScrollBarArrowStyle(qd_t *q) { if (A(0)) qd_w16(q, A(0), 0); RET(noErr); }
/* GetThemeMetric(ThemeMetric, SInt32 *): Aqua-sized values */
static const int16_t theme_metrics[] = {
    15, 11, 18, 18, 2, 1, 1, 4, 4, 0,        /* scroll bar, small scroll bar, check box, radio, edit whitespace, edit outset, list outset, focus outset, well, overlap */
    23, 8, 2, 0, 1, 16, 7, 21, 20, 20,       /* large tab, caps, tab frame overlap, indent, tab overlap, small tab, small caps, disclosure button, round button, push button */
    17, 14, 21, 14, 14, 13, 13, 22, 13, 9,   /* list header, small check box, disclosure w, small disclosure h/w, triangle h/w, little arrows h/w, pane splitter */
    20, 17, 16, 20, 17, 17, 15, 12, 18, 16,  /* popup, small popup, large progress, pull down, small pull down, small push, small radio, relevance, time track, small time track */
    6, 3, 2, 10, 14, 6, 6, 5, 16, 22,        /* small progress (40...), progress shadow, ... */
    14, 12, 14, 12,                          /* check box, small check box, radio button, small radio button widths (50-53) */
};
static void f_GetThemeMetric(qd_t *q)
{
    uint32_t m = A(0);
    int v = m < sizeof theme_metrics / sizeof *theme_metrics ? theme_metrics[m] : 0;
    if (A(1)) qd_w32(q, A(1), (uint32_t)v);
    RET(noErr);
}
static void f_HIThemeGetMetric(qd_t *q) { f_GetThemeMetric(q); }

void qd_cg_release(qd_t *q, uint32_t h) { ctx_release(q, h); }

#define X(n) { "_" #n, f_##n }
#define N(n) { "_" #n, noop_ }
static void noop_(qd_t *q) { (void)q; }
/* ---- CGGeometry: rects by value in four GPR words (after the hidden result pointer, if any) ---- */
typedef struct { float x, y, w, h; } grect_t;
static grect_t rect_at(qd_t *q, int i) { grect_t r = { wf(A(i)), wf(A(i + 1)), wf(A(i + 2)), wf(A(i + 3)) }; return r; }
static grect_t rect_std(grect_t r)
{
    if (r.w < 0) { r.x += r.w; r.w = -r.w; }
    if (r.h < 0) { r.y += r.h; r.h = -r.h; }
    return r;
}
static int rect_null(grect_t r) { return isinf(r.x) || isinf(r.y); }
static void rect_out(qd_t *q, grect_t r)
{
    uint32_t o = A(0);
    wrf(q, o, r.x); wrf(q, o + 4, r.y); wrf(q, o + 8, r.w); wrf(q, o + 12, r.h);
}
static void f_CGRectGetMinX(qd_t *q) { grect_t r = rect_std(rect_at(q, 0)); qd_fret(q, r.x); }
static void f_CGRectGetMinY(qd_t *q) { grect_t r = rect_std(rect_at(q, 0)); qd_fret(q, r.y); }
static void f_CGRectGetMaxX(qd_t *q) { grect_t r = rect_std(rect_at(q, 0)); qd_fret(q, r.x + r.w); }
static void f_CGRectGetMaxY(qd_t *q) { grect_t r = rect_std(rect_at(q, 0)); qd_fret(q, r.y + r.h); }
static void f_CGRectGetMidX(qd_t *q) { grect_t r = rect_std(rect_at(q, 0)); qd_fret(q, r.x + r.w / 2); }
static void f_CGRectGetMidY(qd_t *q) { grect_t r = rect_std(rect_at(q, 0)); qd_fret(q, r.y + r.h / 2); }
static void f_CGRectGetWidth(qd_t *q) { qd_fret(q, fabsf(rect_at(q, 0).w)); }
static void f_CGRectGetHeight(qd_t *q) { qd_fret(q, fabsf(rect_at(q, 0).h)); }
static void f_CGRectIsEmpty(qd_t *q) { grect_t r = rect_at(q, 0); RET(rect_null(r) || r.w == 0 || r.h == 0); }
static void f_CGRectIsNull(qd_t *q) { RET(rect_null(rect_at(q, 0))); }
static void f_CGRectIsInfinite(qd_t *q) { grect_t r = rect_at(q, 0); RET(r.w > 1e30f && r.h > 1e30f); }
static void f_CGRectEqualToRect(qd_t *q)
{
    grect_t a = rect_std(rect_at(q, 0)), b = rect_std(rect_at(q, 4));
    RET(a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h);
}
static void f_CGRectContainsPoint(qd_t *q)
{
    grect_t r = rect_std(rect_at(q, 0));
    float x = wf(A(4)), y = wf(A(5));
    RET(!rect_null(r) && x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h);
}
static void f_CGRectContainsRect(qd_t *q)
{
    grect_t a = rect_std(rect_at(q, 0)), b = rect_std(rect_at(q, 4));
    RET(!rect_null(a) && b.x >= a.x && b.y >= a.y && b.x + b.w <= a.x + a.w && b.y + b.h <= a.y + a.h);
}
static grect_t rect_isect(grect_t a, grect_t b)
{
    grect_t r = { INFINITY, INFINITY, 0, 0 };
    if (rect_null(a) || rect_null(b)) return r;
    float x0 = fmaxf(a.x, b.x), y0 = fmaxf(a.y, b.y), x1 = fminf(a.x + a.w, b.x + b.w), y1 = fminf(a.y + a.h, b.y + b.h);
    if (x1 <= x0 || y1 <= y0) return r;
    r.x = x0; r.y = y0; r.w = x1 - x0; r.h = y1 - y0;
    return r;
}
static void f_CGRectIntersectsRect(qd_t *q) { RET(!rect_null(rect_isect(rect_std(rect_at(q, 0)), rect_std(rect_at(q, 4))))); }
static void f_CGRectIntersection(qd_t *q) { rect_out(q, rect_isect(rect_std(rect_at(q, 1)), rect_std(rect_at(q, 5)))); }
static void f_CGRectUnion(qd_t *q)
{
    grect_t a = rect_std(rect_at(q, 1)), b = rect_std(rect_at(q, 5));
    if (rect_null(a)) { rect_out(q, b); return; }
    if (rect_null(b)) { rect_out(q, a); return; }
    float x0 = fminf(a.x, b.x), y0 = fminf(a.y, b.y), x1 = fmaxf(a.x + a.w, b.x + b.w), y1 = fmaxf(a.y + a.h, b.y + b.h);
    grect_t r = { x0, y0, x1 - x0, y1 - y0 };
    rect_out(q, r);
}
static void f_CGRectInset(qd_t *q)
{
    grect_t r = rect_std(rect_at(q, 1));
    float dx = (float)qd_farg(q, 0), dy = (float)qd_farg(q, 1);
    r.x += dx; r.y += dy; r.w -= 2 * dx; r.h -= 2 * dy;
    if (r.w < 0 || r.h < 0) { grect_t n = { INFINITY, INFINITY, 0, 0 }; r = n; }
    rect_out(q, r);
}
static void f_CGRectOffset(qd_t *q)
{
    grect_t r = rect_at(q, 1);
    r.x += (float)qd_farg(q, 0); r.y += (float)qd_farg(q, 1);
    rect_out(q, r);
}
static void f_CGRectIntegral(qd_t *q)
{
    grect_t r = rect_std(rect_at(q, 1));
    if (!rect_null(r)) {
        float x1 = ceilf(r.x + r.w), y1 = ceilf(r.y + r.h);
        r.x = floorf(r.x); r.y = floorf(r.y); r.w = x1 - r.x; r.h = y1 - r.y;
    }
    rect_out(q, r);
}
static void f_CGRectStandardize(qd_t *q) { rect_out(q, rect_std(rect_at(q, 1))); }
/* CGRectDivide(rect, CGRect *slice, CGRect *remainder, float amount, CGRectEdge edge) */
static void f_CGRectDivide(qd_t *q)
{
    grect_t r = rect_std(rect_at(q, 0)), sl = r, re = r;
    double amt = qd_farg(q, 0);
    uint32_t edge = A(7);
    int horiz = edge == 0 || edge == 2;
    double len = horiz ? r.w : r.h;
    if (amt < 0) amt = 0;
    if (amt > len) amt = len;
    if (horiz) { sl.w = (float)amt; re.w = r.w - (float)amt; if (edge == 0) re.x = r.x + (float)amt; else { sl.x = r.x + r.w - (float)amt; } }
    else { sl.h = (float)amt; re.h = r.h - (float)amt; if (edge == 1) re.y = r.y + (float)amt; else { sl.y = r.y + r.h - (float)amt; } }
    uint32_t ps = A(4), pr = A(5);
    if (ps) { wrf(q, ps, sl.x); wrf(q, ps + 4, sl.y); wrf(q, ps + 8, sl.w); wrf(q, ps + 12, sl.h); }
    if (pr) { wrf(q, pr, re.x); wrf(q, pr + 4, re.y); wrf(q, pr + 8, re.w); wrf(q, pr + 12, re.h); }
}
static void f_CGPointEqualToPoint(qd_t *q) { RET(wf(A(0)) == wf(A(2)) && wf(A(1)) == wf(A(3))); }
static void f_CGSizeEqualToSize(qd_t *q) { RET(wf(A(0)) == wf(A(2)) && wf(A(1)) == wf(A(3))); }
static void null_rect_init(qd_t *q, uint32_t a)
{
    wrf(q, a, INFINITY); wrf(q, a + 4, INFINITY); wrf(q, a + 8, 0); wrf(q, a + 12, 0);
}

/* for AppKit: draw a CGImage into a rect of a context (the same path as CGContextDrawImage) */
void qd_cg_draw_image(qd_t *q, uint32_t ctx, uint32_t img, double x, double y, double w, double h)
{
    uint32_t save[6];
    memcpy(save, &q->p.cpu.gpr[3], sizeof save);
    q->p.cpu.gpr[3] = ctx;
    q->p.cpu.gpr[4] = fw((float)x); q->p.cpu.gpr[5] = fw((float)y);
    q->p.cpu.gpr[6] = fw((float)w); q->p.cpu.gpr[7] = fw((float)h);
    q->p.cpu.gpr[8] = img;
    f_CGContextDrawImage(q);
    memcpy(&q->p.cpu.gpr[3], save, sizeof save);
}

const qd_export_t qd_cg[] = {
    X(CGContextGetType), X(CGContextGetUserSpaceToDeviceSpaceTransform), X(CGContextSetShouldAntialiasFonts), X(CGContextSetShouldSubpixelPositionFonts),
    X(CGContextSetShouldSubpixelQuantizeFonts), X(CGContextSetAllowsFontSmoothing), X(CGContextSetAllowsFontSubpixelPositioning),
    X(CGContextSetAllowsFontSubpixelQuantization),
    { "_CGRectGetMinX", f_CGRectGetMinX }, { "_CGRectGetMinY", f_CGRectGetMinY }, { "_CGRectGetMaxX", f_CGRectGetMaxX },
    { "_CGRectGetMaxY", f_CGRectGetMaxY }, { "_CGRectGetMidX", f_CGRectGetMidX }, { "_CGRectGetMidY", f_CGRectGetMidY },
    { "_CGRectGetWidth", f_CGRectGetWidth }, { "_CGRectGetHeight", f_CGRectGetHeight }, { "_CGRectIsEmpty", f_CGRectIsEmpty },
    { "_CGRectIsNull", f_CGRectIsNull }, { "_CGRectIsInfinite", f_CGRectIsInfinite }, { "_CGRectEqualToRect", f_CGRectEqualToRect },
    { "_CGRectContainsPoint", f_CGRectContainsPoint }, { "_CGRectContainsRect", f_CGRectContainsRect },
    { "_CGRectIntersectsRect", f_CGRectIntersectsRect }, { "_CGRectIntersection", f_CGRectIntersection },
    { "_CGRectUnion", f_CGRectUnion }, { "_CGRectInset", f_CGRectInset }, { "_CGRectOffset", f_CGRectOffset },
    { "_CGRectIntegral", f_CGRectIntegral }, { "_CGRectStandardize", f_CGRectStandardize },
    { "_CGPointEqualToPoint", f_CGPointEqualToPoint }, { "_CGRectDivide", f_CGRectDivide },
    { "_CGColorCreateGenericRGB", f_CGColorCreateGenericRGB }, { "_CGColorCreateGenericGray", f_CGColorCreateGenericGray },
    { "_CGColorGetConstantColor", f_CGColorGetConstantColor }, { "_CGColorGetAlpha", f_CGColorGetAlpha },
    X(CGColorGetComponents), X(CGColorGetNumberOfComponents), X(CGColorGetColorSpace), X(CGColorEqualToColor),
    X(CGColorCreateCopyWithAlpha), X(CGColorCreateCopy),
    { "_kCGColorWhite", NULL, 4, kcol_white }, { "_kCGColorBlack", NULL, 4, kcol_black }, { "_kCGColorClear", NULL, 4, kcol_clear }, { "_CGSizeEqualToSize", f_CGSizeEqualToSize },
    X(HIThemeDrawButton), X(HIThemeGetButtonContentBounds), X(HIThemeGetButtonBackgroundBounds), X(HIThemeDrawHeader),
    X(HIThemeDrawPlacard), X(HIThemeDrawBackground), X(HIThemeDrawFrame), X(HIThemeDrawFocusRect), X(HIThemeDrawGenericWell),
    X(HIThemeDrawGroupBox), X(HIThemeDrawTabPane), X(HIThemeDrawTab), X(HIThemeDrawSeparator), X(HIThemeDrawPopupArrow),
    X(HIThemeDrawChasingArrows), X(HIThemeDrawMenuBackground), X(HIThemeDrawTrack), X(HIThemeGetTrackThumbShape),
    X(HIThemeGetTrackBounds), X(HIThemeDrawTextBox), X(DrawThemeButton), X(DrawThemeWindowHeader), X(DrawThemePlacard),
    X(DrawThemeEditTextFrame), X(DrawThemeFocusRect), X(DrawThemePrimaryGroup), X(DrawThemeGenericWell), X(DrawThemeTabPane),
    X(DrawThemeTab), X(DrawThemePopupArrow), X(DrawThemeChasingArrows), X(DrawThemeFocusRegion), X(DrawThemeTrack),
    X(DrawThemeListBoxFrame), X(HitTestThemeTrack), X(HitTestThemeScrollBarArrows), X(GetThemeTrackThumbRgn),
    X(GetThemeTrackBounds), X(GetThemeScrollBarArrowStyle), X(GetThemeMetric), X(HIThemeGetMetric),
    X(CGColorSpaceCreateDeviceRGB), X(CGColorSpaceCreateDeviceGray), X(CGColorSpaceCreateWithName),
    { "_CGColorSpaceCreateDeviceCMYK", f_CGColorSpaceCreateDeviceRGB }, { "_CGColorSpaceCreateCalibratedRGB", f_CGColorSpaceCreateDeviceRGB },
    X(CGColorSpaceCreatePattern), X(CGColorSpaceGetNumberOfComponents), X(CGColorSpaceRelease), X(CGColorSpaceRetain),
    X(CGBitmapContextCreate), X(CGBitmapContextGetData), X(CGBitmapContextGetWidth), X(CGBitmapContextGetHeight),
    X(CGBitmapContextGetBytesPerRow), X(CGBitmapContextGetBitsPerPixel), X(CGBitmapContextGetBitsPerComponent),
    X(CGBitmapContextCreateImage),
    X(QDBeginCGContext), X(QDEndCGContext), X(CreateCGContextForPort), X(QDFlushPortBuffer),
    X(CGContextRelease), X(CGContextRetain), X(CGContextFlush), X(CGContextSynchronize),
    X(CGContextSaveGState), X(CGContextRestoreGState), X(CGContextTranslateCTM), X(CGContextScaleCTM),
    X(CGContextRotateCTM), X(CGContextConcatCTM), X(CGContextGetCTM), X(CGContextSetLineWidth), X(CGContextSetLineCap),
    X(CGContextSetCompositeOperation),
    X(CGImageDestinationCreateWithData), X(CGImageDestinationAddImage), X(CGImageDestinationFinalize),
    X(CGContextSetLineJoin), X(CGContextSetAlpha), X(CGContextSetShouldAntialias), X(CGContextSetInterpolationQuality),
    N(CGContextSetShouldSmoothFonts), N(CGContextSetMiterLimit), N(CGContextSetLineDash), N(CGContextSetFlatness),
    N(CGContextSetRenderingIntent), N(CGContextSetShadow), N(CGContextSetShadowWithColor), N(CGContextSetBlendMode),
    N(CGContextBeginTransparencyLayer), N(CGContextEndTransparencyLayer), N(CGContextSetAllowsAntialiasing),
    X(CGContextSetRGBFillColor), X(CGContextSetRGBStrokeColor), X(CGContextSetGrayFillColor), X(CGContextSetGrayStrokeColor),
    X(CGContextSetCMYKFillColor), X(CGContextSetCMYKStrokeColor), X(CGContextSetFillColorSpace), X(CGContextSetStrokeColorSpace),
    X(CGContextSetFillColor), X(CGContextSetStrokeColor), X(CGContextSetFillPattern), X(CGContextSetStrokePattern),
    X(CGContextSetPatternPhase), X(CGColorCreate), X(CGContextSetFillColorWithColor), X(CGContextSetStrokeColorWithColor),
    { "_CGColorRelease", f_CGColorRelease }, { "_CGColorRetain", f_CGColorRetain },
    X(CGContextBeginPath), X(CGContextMoveToPoint), X(CGContextAddLineToPoint), X(CGContextAddCurveToPoint),
    X(CGContextAddQuadCurveToPoint), X(CGContextClosePath), X(CGContextAddRect), X(CGContextAddRects), X(CGContextAddLines),
    X(CGContextAddArc), X(CGContextAddEllipseInRect), X(CGContextIsPathEmpty), X(CGContextAddPath),
    X(CGContextFillPath), X(CGContextEOFillPath), X(CGContextStrokePath), X(CGContextDrawPath), X(CGContextFillRect),
    X(CGContextFillRects), X(CGContextFillEllipseInRect), X(CGContextStrokeEllipseInRect), X(CGContextStrokeRect),
    X(CGContextStrokeRectWithWidth), X(CGContextStrokeLineSegments), X(CGContextClearRect),
    X(CGContextClip), X(CGContextEOClip), X(CGContextClipToRect), X(CGContextClipToRects), X(CGContextGetClipBoundingBox),
    X(CGContextClipToMask),
    X(CGPathCreateMutable), X(CGPathCreateCopy), X(CGPathRelease), X(CGPathRetain), X(CGPathMoveToPoint),
    X(CGPathAddLineToPoint), X(CGPathAddCurveToPoint), X(CGPathAddQuadCurveToPoint), X(CGPathCloseSubpath), X(CGPathAddRect),
    X(CGPathAddArc), X(CGPathAddEllipseInRect), X(CGPathAddPath), X(CGPathIsEmpty),
    X(CGAffineTransformMakeScale), X(CGAffineTransformMakeTranslation), X(CGAffineTransformMakeRotation),
    X(CGAffineTransformMake), X(CGAffineTransformConcat), X(CGAffineTransformInvert), X(CGAffineTransformScale),
    X(CGAffineTransformTranslate), X(CGAffineTransformRotate), X(CGAffineTransformIsIdentity),
    X(CGPointApplyAffineTransform), X(CGSizeApplyAffineTransform), X(CGRectApplyAffineTransform),
    { "_CGAffineTransformIdentity", NULL, 24, identity_init }, { "_CGRectZero", NULL, 16, zero_init }, { "_CGRectNull", NULL, 16, null_rect_init },
    { "_CGPointZero", NULL, 8, zero_init }, { "_CGSizeZero", NULL, 8, zero_init },
    X(CGDataProviderCreateWithData), X(CGDataProviderCreateDirectAccess), X(CGDataProviderCreateDirect), X(CGImageCreateWithImageInRect), X(CGDataProviderCreateWithCFData),
    X(CGDataProviderRelease), X(CGDataProviderRetain),
    X(CGImageCreate), X(CGImageMaskCreate), X(CGImageRelease), X(CGImageRetain), X(CGImageGetWidth), X(CGImageGetHeight),
    X(CGImageGetAlphaInfo), X(CGImageGetBitsPerComponent), X(CGImageGetBitsPerPixel), X(CGImageGetBytesPerRow),
    X(CGImageIsMask), X(CGImageGetColorSpace), X(CGImageGetDataProvider), X(CGContextDrawImage),
    X(CGFunctionCreate), X(CGFunctionRelease), X(CGShadingCreateAxial), X(CGShadingCreateRadial), X(CGShadingRelease),
    X(CGContextDrawShading), X(CGPatternCreate), X(CGPatternRelease),
    X(CGContextSetFontSize), X(CGContextSetCharacterSpacing), X(CGContextSetTextPosition), X(CGContextGetTextPosition),
    X(CGContextSetTextMatrix), X(CGContextGetTextMatrix), X(CGContextSetTextDrawingMode), X(CGContextSetFont),
    { NULL, NULL, 0, NULL }
};

/* ---- for AppKit (qd_appkit.c): the graphics state and simple drawing without PowerPC calls ---- */
void qd_cg_gsave(qd_t *q, uint32_t h)
{
    ctx_t *c = C(q, h);
    if (!c) return;
    if (c->nstack == c->cstack) { c->cstack = c->cstack ? c->cstack * 2 : 8; c->stack = realloc(c->stack, sizeof(gstate_t) * c->cstack); }
    gs_copy(&c->stack[c->nstack++], &c->gs, c->w, c->h);
}
void qd_cg_grestore(qd_t *q, uint32_t h)
{
    ctx_t *c = C(q, h);
    if (!c || !c->nstack) return;
    free(c->gs.clip);
    c->gs = c->stack[--c->nstack];
}
void qd_cg_concat(qd_t *q, uint32_t h, double a, double b, double cc, double d, double tx, double ty)
{
    ctx_t *c = C(q, h);
    xf_t m = { a, b, cc, d, tx, ty };
    if (c) c->gs.ctm = xf_mul(m, c->gs.ctm);
}
void qd_cg_clip_rect(qd_t *q, uint32_t h, double x, double y, double w, double hh)
{
    ctx_t *c = C(q, h);
    if (!c) return;
    path_t p = { 0 };
    path_rect(&p, &c->gs.ctm, x, y, w, hh);
    clip_to_path(c, &p, 0);
    path_free(&p);
}
void qd_cg_set_fill(qd_t *q, uint32_t h, double r, double g, double b, double a)
{
    ctx_t *c = C(q, h);
    if (!c) return;
    c->gs.fill.r = r; c->gs.fill.g = g; c->gs.fill.b = b; c->gs.fill.a = a;
    c->gs.fill_pattern = 0;
}
void qd_cg_set_stroke(qd_t *q, uint32_t h, double r, double g, double b, double a)
{
    ctx_t *c = C(q, h);
    if (!c) return;
    c->gs.stroke.r = r; c->gs.stroke.g = g; c->gs.stroke.b = b; c->gs.stroke.a = a;
    c->gs.stroke_pattern = 0;
}
void qd_cg_fill_rect(qd_t *q, uint32_t h, double x, double y, double w, double hh)
{
    ctx_t *c = C(q, h);
    if (!c) return;
    path_t p = { 0 };
    path_rect(&p, &c->gs.ctm, x, y, w, hh);
    src_t s;
    source_for(q, c, 0, &s);
    fill_with(c, &p, 0, &s);
    path_free(&p);
    c->dirty = 1;
}
void qd_cg_stroke_rect(qd_t *q, uint32_t h, double x, double y, double w, double hh, double lw)
{
    ctx_t *c = C(q, h);
    if (!c) return;
    path_t keep = c->path;
    memset(&c->path, 0, sizeof c->path);
    path_rect(&c->path, &c->gs.ctm, x, y, w, hh);
    double old = c->gs.line_width;
    c->gs.line_width = lw;
    do_stroke(q, c);
    c->gs.line_width = old;
    path_free(&c->path);
    c->path = keep;
    c->dirty = 1;
}
/* the current transformation (user -> device pixels, device y up from the bottom) */
void qd_cg_get_ctm(qd_t *q, uint32_t h, double m[6])
{
    ctx_t *c = C(q, h);
    xf_t t = c ? c->gs.ctm : ident;
    m[0] = t.a; m[1] = t.b; m[2] = t.c; m[3] = t.d; m[4] = t.tx; m[5] = t.ty;
}
void qd_cg_set_ctm(qd_t *q, uint32_t h, const double m[6])
{
    ctx_t *c = C(q, h);
    if (c) { xf_t t = { m[0], m[1], m[2], m[3], m[4], m[5] }; c->gs.ctm = t; }
}
