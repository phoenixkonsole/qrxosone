/* qrx_ttf: a small TrueType reader and anti-aliased rasterizer (see qrx_ttf.h).
 *
 * Outlines come from glyf (simple and composite glyphs) or, in OpenType fonts with PostScript
 * outlines, from CFF (Type 2 charstrings with their subroutines; Composito's Bravura.otf),
 * characters map through cmap
 * (format 12, else format 4), advances from hmtx, kerning from kern format 0. The outline is
 * flattened to line segments and each segment adds its signed area to an accumulation buffer;
 * a running sum along each row then gives the coverage of every pixel (non-zero winding,
 * clamped). No hinting: the text looks like a renderer's without hints, which on a
 * presentation's sizes is what one wants anyway. */
#include "qrx_ttf.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct qrx_ttf {
    uint8_t *d;
    uint32_t size;
    uint32_t base, glyf, glyf_len, loca, hmtx, cmap_sub, kern;
    int cmap_fmt;
    int units, nglyphs, nhmetrics, locfmt;
    /* CFF: INDEX offsets of the charstrings, the global and the local subroutines */
    uint32_t cff, cff_cs, cff_gsubr, cff_lsubr;
    int asc, desc, gap;
};

static uint32_t u16(const qrx_ttf_t *f, uint32_t o)
{
    return o + 2 <= f->size ? (uint32_t)f->d[o] << 8 | f->d[o + 1] : 0;
}
static int s16(const qrx_ttf_t *f, uint32_t o)
{
    return (int16_t)u16(f, o);
}
static uint32_t u32(const qrx_ttf_t *f, uint32_t o)
{
    return o + 4 <= f->size ? (uint32_t)f->d[o] << 24 | (uint32_t)f->d[o + 1] << 16 |
                              (uint32_t)f->d[o + 2] << 8 | f->d[o + 3] : 0;
}

static uint32_t table(const qrx_ttf_t *f, const char *tag, uint32_t *len)
{
    uint32_t n = u16(f, f->base + 4), i;
    for (i = 0; i < n; i++) {
        uint32_t r = f->base + 12 + 16 * i;
        if (r + 16 > f->size)
            break;
        if (!memcmp(f->d + r, tag, 4)) {
            uint32_t o = u32(f, r + 8), l = u32(f, r + 12);
            if (o > f->size || l > f->size - o)
                return 0;
            if (len)
                *len = l;
            return o;
        }
    }
    return 0;
}


/* ---- CFF (the outlines of OpenType fonts with PostScript outlines) */

/* an INDEX at o: its item count; item i at *start, *len */
static uint32_t cff_count(const qrx_ttf_t *f, uint32_t o)
{
    return o ? u16(f, o) : 0;
}

static uint32_t cff_offset(const qrx_ttf_t *f, uint32_t p, int size)
{
    uint32_t v = 0;
    int k;
    for (k = 0; k < size; k++)
        v = v << 8 | (p + (uint32_t)k < f->size ? f->d[p + (uint32_t)k] : 0);
    return v;
}

static int cff_item(const qrx_ttf_t *f, uint32_t o, uint32_t i, uint32_t *start, uint32_t *len)
{
    uint32_t n = cff_count(f, o), a, b, data;
    int os;
    if (!o || i >= n || o + 3 > f->size)
        return 0;
    os = f->d[o + 2];
    if (os < 1 || os > 4)
        return 0;
    data = o + 3 + (n + 1) * (uint32_t)os - 1;
    a = cff_offset(f, o + 3 + i * (uint32_t)os, os);
    b = cff_offset(f, o + 3 + (i + 1) * (uint32_t)os, os);
    if (b < a || data + b > f->size)
        return 0;
    *start = data + a;
    *len = b - a;
    return 1;
}

/* the byte after an INDEX */
static uint32_t cff_skip(const qrx_ttf_t *f, uint32_t o)
{
    uint32_t n = cff_count(f, o);
    int os;
    if (!n)
        return o + 2;
    os = f->d[o + 2];
    return o + 3 + (n + 1) * (uint32_t)os - 1 + cff_offset(f, o + 3 + n * (uint32_t)os, os);
}

/* the integer operands of operator op (0..21, or 1200 + escaped) in the DICT [p, end) */
static int cff_dict(const qrx_ttf_t *f, uint32_t p, uint32_t end, int op, int32_t *v, int max)
{
    int32_t st[48];
    int n = 0;
    while (p < end && p < f->size) {
        int b0 = f->d[p];
        if (b0 <= 21) {
            int o = b0 == 12 ? 1200 + (p + 1 < f->size ? f->d[p + 1] : 0) : b0;
            p += b0 == 12 ? 2 : 1;
            if (o == op) {
                int k;
                for (k = 0; k < n && k < max; k++)
                    v[k] = st[k];
                return n;
            }
            n = 0;
            continue;
        }
        if (n == 48)
            n = 47;
        if (b0 == 28) {
            st[n++] = (int16_t)u16(f, p + 1);
            p += 3;
        } else if (b0 == 29) {
            st[n++] = (int32_t)u32(f, p + 1);
            p += 5;
        } else if (b0 == 30) {                 /* a real: skipped, read as 0 */
            p++;
            while (p < end && (f->d[p] & 0x0f) != 0x0f && (f->d[p] & 0xf0) != 0xf0)
                p++;
            p++;
            st[n++] = 0;
        } else if (b0 >= 32 && b0 <= 246) {
            st[n++] = b0 - 139;
            p++;
        } else if (b0 >= 247 && b0 <= 250) {
            st[n++] = (b0 - 247) * 256 + (p + 1 < f->size ? f->d[p + 1] : 0) + 108;
            p += 2;
        } else if (b0 >= 251 && b0 <= 254) {
            st[n++] = -(b0 - 251) * 256 - (p + 1 < f->size ? f->d[p + 1] : 0) - 108;
            p += 2;
        } else
            p++;
    }
    return -1;
}

static void cff_setup(qrx_ttf_t *f)
{
    uint32_t l, c = table(f, "CFF ", &l), name, top, strs, ts, tl;
    int32_t v[2];
    if (!c || l < 4)
        return;
    f->cff = c;
    name = c + f->d[c + 2];                    /* header size */
    top = cff_skip(f, name);
    strs = cff_skip(f, top);
    f->cff_gsubr = cff_skip(f, strs);
    if (!cff_item(f, top, 0, &ts, &tl))
        return;
    if (cff_dict(f, ts, ts + tl, 17, v, 1) >= 1 && v[0] > 0)
        f->cff_cs = c + (uint32_t)v[0];
    if (cff_dict(f, ts, ts + tl, 18, v, 2) >= 2 && v[1] > 0) {   /* Private: size, offset */
        uint32_t ps = c + (uint32_t)v[1], pe = ps + (uint32_t)v[0];
        if (cff_dict(f, ps, pe, 19, v, 1) >= 1 && v[0] > 0)
            f->cff_lsubr = ps + (uint32_t)v[0];
    }
    /* CID-keyed fonts (FDArray, FDSelect) keep their subroutines per font dict: not read */
}

qrx_ttf_t *qrx_ttf_open(const uint8_t *data, uint32_t size)
{
    qrx_ttf_t *f;
    uint32_t head, maxp, hhea, cmap, os2, n, i, best = 0, l;
    int best_rank = 0;
    if (!data || size < 12)
        return NULL;
    f = (qrx_ttf_t *)calloc(1, sizeof(*f));
    if (!f || !(f->d = (uint8_t *)malloc(size))) {
        free(f);
        return NULL;
    }
    memcpy(f->d, data, size);
    f->size = size;
    if (u32(f, 0) == 0x74746366u)                 /* 'ttcf': the collection's first font */
        f->base = u32(f, 12);
    head = table(f, "head", NULL);
    maxp = table(f, "maxp", NULL);
    hhea = table(f, "hhea", NULL);
    f->hmtx = table(f, "hmtx", NULL);
    f->loca = table(f, "loca", NULL);
    f->glyf = table(f, "glyf", &l);
    f->glyf_len = l;
    cmap = table(f, "cmap", NULL);
    f->kern = table(f, "kern", NULL);
    os2 = table(f, "OS/2", NULL);
    if (!f->glyf && !f->loca)
        cff_setup(f);
    if (!head || !maxp || !hhea || !f->hmtx || ((!f->loca || !f->glyf) && !f->cff_cs) || !cmap) {
        qrx_ttf_close(f);
        return NULL;
    }
    f->units = (int)u16(f, head + 18);
    f->locfmt = s16(f, head + 50);
    f->nglyphs = (int)u16(f, maxp + 4);
    f->asc = s16(f, hhea + 4);
    f->desc = s16(f, hhea + 6);
    f->gap = s16(f, hhea + 8);
    f->nhmetrics = (int)u16(f, hhea + 34);
    if (!f->asc && !f->desc && os2) {
        f->asc = (int)u16(f, os2 + 74);           /* usWinAscent, usWinDescent */
        f->desc = -(int)u16(f, os2 + 76);
    }
    if (f->units <= 0)
        f->units = 1000;
    /* cmap: Unicode full (3,10 / 0,4+) format 12 first, then the BMP (3,1 / 0,x) format 4 */
    n = u16(f, cmap + 2);
    for (i = 0; i < n; i++) {
        uint32_t r = cmap + 4 + 8 * i, pid = u16(f, r), eid = u16(f, r + 2), sub = cmap + u32(f, r + 4);
        uint32_t fmt = u16(f, sub);
        int rank = 0;
        if (fmt == 12 && ((pid == 3 && eid == 10) || pid == 0))
            rank = 3;
        else if (fmt == 4 && ((pid == 3 && (eid == 1 || eid == 0)) || pid == 0))
            rank = 2;
        if (rank > best_rank) {
            best_rank = rank;
            best = sub;
            f->cmap_fmt = (int)fmt;
        }
    }
    f->cmap_sub = best;
    return f;
}

qrx_ttf_t *qrx_ttf_open_file(const char *path)
{
    FILE *fp = fopen(path, "rb");
    uint8_t *b;
    long n;
    qrx_ttf_t *f = NULL;
    if (!fp)
        return NULL;
    if (fseek(fp, 0, SEEK_END) == 0 && (n = ftell(fp)) > 12 && n < (64L << 20) &&
        fseek(fp, 0, SEEK_SET) == 0 && (b = (uint8_t *)malloc((size_t)n)) != NULL) {
        if (fread(b, 1, (size_t)n, fp) == (size_t)n)
            f = qrx_ttf_open(b, (uint32_t)n);
        free(b);
    }
    fclose(fp);
    return f;
}

void qrx_ttf_close(qrx_ttf_t *f)
{
    if (f) {
        free(f->d);
        free(f);
    }
}

int qrx_ttf_units(const qrx_ttf_t *f)
{
    return f ? f->units : 1000;
}

void qrx_ttf_vmetrics(const qrx_ttf_t *f, int *a, int *d, int *g)
{
    if (a) *a = f ? f->asc : 0;
    if (d) *d = f ? f->desc : 0;
    if (g) *g = f ? f->gap : 0;
}

int qrx_ttf_glyph(const qrx_ttf_t *f, uint32_t cp)
{
    uint32_t s;
    if (!f || !(s = f->cmap_sub))
        return 0;
    if (f->cmap_fmt == 12) {
        uint32_t n = u32(f, s + 12), lo = 0, hi = n;
        while (lo < hi) {                                  /* the groups are sorted */
            uint32_t mid = (lo + hi) / 2, g = s + 16 + 12 * mid;
            if (cp < u32(f, g))
                hi = mid;
            else if (cp > u32(f, g + 4))
                lo = mid + 1;
            else
                return (int)(u32(f, g + 8) + cp - u32(f, g));
        }
        return 0;
    }
    if (f->cmap_fmt == 4 && cp <= 0xFFFF) {
        uint32_t segs = u16(f, s + 6) / 2, i;
        uint32_t ends = s + 14, starts = ends + 2 * segs + 2, deltas = starts + 2 * segs,
                 ranges = deltas + 2 * segs;
        for (i = 0; i < segs; i++) {
            uint32_t end = u16(f, ends + 2 * i), start, ro;
            if (end < cp)
                continue;
            start = u16(f, starts + 2 * i);
            if (start > cp)
                return 0;
            ro = u16(f, ranges + 2 * i);
            if (!ro)
                return (int)((cp + u16(f, deltas + 2 * i)) & 0xFFFF);
            {
                uint32_t g = u16(f, ranges + 2 * i + ro + 2 * (cp - start));
                return g ? (int)((g + u16(f, deltas + 2 * i)) & 0xFFFF) : 0;
            }
        }
    }
    return 0;
}

int qrx_ttf_advance(const qrx_ttf_t *f, int g)
{
    if (!f || f->nhmetrics <= 0)
        return 0;
    if (g >= f->nhmetrics)
        g = f->nhmetrics - 1;
    return (int)u16(f, f->hmtx + 4 * (uint32_t)(g < 0 ? 0 : g));
}

int qrx_ttf_kern(const qrx_ttf_t *f, int l, int r)
{
    uint32_t k, n, i, off;
    if (!f || !(k = f->kern) || u16(f, k) != 0)
        return 0;
    n = u16(f, k + 2);
    off = k + 4;
    for (i = 0; i < n; i++) {
        uint32_t len = u16(f, off + 2), cov = u16(f, off + 4);
        if ((cov >> 8) == 0 && (cov & 1)) {               /* format 0, horizontal */
            uint32_t np = u16(f, off + 6), lo = 0, hi = np, key = (uint32_t)l << 16 | (uint32_t)r;
            while (lo < hi) {
                uint32_t mid = (lo + hi) / 2, p = off + 14 + 6 * mid, v = u32(f, p);
                if (v == key)
                    return s16(f, p + 4);
                if (v < key)
                    lo = mid + 1;
                else
                    hi = mid;
            }
        }
        if (!len)
            break;
        off += len;
    }
    return 0;
}

/* ---- outlines: a list of line segments in font units (y up) */
typedef struct { float x0, y0, x1, y1; } seg_t;
typedef struct { seg_t *s; int n, cap; } segs_t;
typedef struct { float a, b, c, d, e, f; } xform_t;   /* x' = a x + c y + e, y' = b x + d y + f */

static void seg_add(segs_t *S, float x0, float y0, float x1, float y1)
{
    if (S->n == S->cap) {
        int nc = S->cap ? S->cap * 2 : 256;
        seg_t *ns = (seg_t *)realloc(S->s, (size_t)nc * sizeof(seg_t));
        if (!ns)
            return;
        S->s = ns;
        S->cap = nc;
    }
    S->s[S->n].x0 = x0; S->s[S->n].y0 = y0; S->s[S->n].x1 = x1; S->s[S->n].y1 = y1;
    S->n++;
}

static void quad_add(segs_t *S, float x0, float y0, float cx, float cy, float x1, float y1, float tol)
{
    float dx = x0 - 2 * cx + x1, dy = y0 - 2 * cy + y1, dd = sqrtf(dx * dx + dy * dy);
    int n = 1 + (int)sqrtf(dd / tol), i;
    float px = x0, py = y0;
    if (n > 32)
        n = 32;
    for (i = 1; i <= n; i++) {
        float t = (float)i / (float)n, u = 1 - t;
        float x = u * u * x0 + 2 * u * t * cx + t * t * x1, y = u * u * y0 + 2 * u * t * cy + t * t * y1;
        seg_add(S, px, py, x, y);
        px = x;
        py = y;
    }
}

static uint32_t glyph_off(const qrx_ttf_t *f, int g, uint32_t *len)
{
    uint32_t a, b;
    if (g < 0 || g >= f->nglyphs)
        return 0;
    if (f->locfmt == 0) {
        a = u16(f, f->loca + 2 * (uint32_t)g) * 2;
        b = u16(f, f->loca + 2 * (uint32_t)g + 2) * 2;
    } else {
        a = u32(f, f->loca + 4 * (uint32_t)g);
        b = u32(f, f->loca + 4 * (uint32_t)g + 4);
    }
    if (b <= a || b > f->glyf_len)
        return 0;
    *len = b - a;
    return f->glyf + a;
}

static void cubic_add(segs_t *S, float x0, float y0, float x1, float y1, float x2, float y2,
                      float x3, float y3, float tol)
{
    float dx = fabsf(x0 - 2 * x1 + x2) + fabsf(x1 - 2 * x2 + x3);
    float dy = fabsf(y0 - 2 * y1 + y2) + fabsf(y1 - 2 * y2 + y3);
    int n = 1 + (int)sqrtf((dx + dy) / tol), i;
    float px = x0, py = y0;
    if (n > 32)
        n = 32;
    for (i = 1; i <= n; i++) {
        float t = (float)i / (float)n, u = 1 - t;
        float x = u * u * u * x0 + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x3;
        float y = u * u * u * y0 + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y3;
        seg_add(S, px, py, x, y);
        px = x;
        py = y;
    }
}

typedef struct {
    const qrx_ttf_t *f;
    const xform_t *X;
    segs_t *S;
    float tol;
    float x, y, sx, sy;      /* pen, contour start (font units) */
    int open, nstems, width_done;
    float st[48];
    int n;
} cs_t;

static void cs_pt(cs_t *c, float x, float y, float *ox, float *oy)
{
    *ox = c->X->a * x + c->X->c * y + c->X->e;
    *oy = c->X->b * x + c->X->d * y + c->X->f;
}

static void cs_close(cs_t *c)
{
    if (c->open && (c->x != c->sx || c->y != c->sy)) {
        float a, b, d, e;
        cs_pt(c, c->x, c->y, &a, &b);
        cs_pt(c, c->sx, c->sy, &d, &e);
        seg_add(c->S, a, b, d, e);
    }
    c->open = 0;
}

static void cs_move(cs_t *c, float dx, float dy)
{
    cs_close(c);
    c->x += dx;
    c->y += dy;
    c->sx = c->x;
    c->sy = c->y;
    c->open = 1;
}

static void cs_line(cs_t *c, float dx, float dy)
{
    float a, b, d, e;
    cs_pt(c, c->x, c->y, &a, &b);
    c->x += dx;
    c->y += dy;
    cs_pt(c, c->x, c->y, &d, &e);
    seg_add(c->S, a, b, d, e);
}

static void cs_curve(cs_t *c, float dx1, float dy1, float dx2, float dy2, float dx3, float dy3)
{
    float x0 = c->x, y0 = c->y, x1 = x0 + dx1, y1 = y0 + dy1, x2 = x1 + dx2, y2 = y1 + dy2;
    float x3 = x2 + dx3, y3 = y2 + dy3, p[8];
    cs_pt(c, x0, y0, &p[0], &p[1]);
    cs_pt(c, x1, y1, &p[2], &p[3]);
    cs_pt(c, x2, y2, &p[4], &p[5]);
    cs_pt(c, x3, y3, &p[6], &p[7]);
    cubic_add(c->S, p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], c->tol);
    c->x = x3;
    c->y = y3;
}

static int cs_bias(uint32_t n)
{
    return n < 1240 ? 107 : n < 33900 ? 1131 : 32768;
}

/* runs the charstring [p, end); 1 at endchar */
static int cs_run(cs_t *c, uint32_t p, uint32_t end, int depth)
{
    const qrx_ttf_t *f = c->f;
    if (depth > 10)
        return 1;
    while (p < end && p < f->size) {
        int b0 = f->d[p++], i;
        float *a = c->st;
        if (b0 >= 32 || b0 == 28) {
            float v;
            if (b0 == 28) {
                v = (float)(int16_t)u16(f, p);
                p += 2;
            } else if (b0 <= 246)
                v = (float)(b0 - 139);
            else if (b0 <= 250)
                v = (float)((b0 - 247) * 256 + f->d[p++] + 108);
            else if (b0 <= 254)
                v = (float)(-(b0 - 251) * 256 - f->d[p++] - 108);
            else {
                v = (float)(int32_t)u32(f, p) / 65536.0f;
                p += 4;
            }
            if (c->n < 48)
                c->st[c->n++] = v;
            continue;
        }
        switch (b0) {
        case 1: case 3: case 18: case 23:          /* hstem vstem hstemhm vstemhm */
            c->nstems += c->n / 2;
            c->n = 0;
            break;
        case 19: case 20:                          /* hintmask cntrmask */
            c->nstems += c->n / 2;
            c->n = 0;
            p += (uint32_t)(c->nstems + 7) / 8;
            break;
        case 21:                                   /* rmoveto */
            if (c->n >= 2)
                cs_move(c, a[c->n - 2], a[c->n - 1]);
            c->n = 0;
            break;
        case 22:                                   /* hmoveto */
            if (c->n >= 1)
                cs_move(c, a[c->n - 1], 0);
            c->n = 0;
            break;
        case 4:                                    /* vmoveto */
            if (c->n >= 1)
                cs_move(c, 0, a[c->n - 1]);
            c->n = 0;
            break;
        case 5:                                    /* rlineto */
            for (i = 0; i + 1 < c->n; i += 2)
                cs_line(c, a[i], a[i + 1]);
            c->n = 0;
            break;
        case 6: case 7: {                          /* hlineto vlineto */
            int h = b0 == 6;
            for (i = 0; i < c->n; i++, h = !h)
                cs_line(c, h ? a[i] : 0, h ? 0 : a[i]);
            c->n = 0;
            break;
        }
        case 8:                                    /* rrcurveto */
            for (i = 0; i + 5 < c->n; i += 6)
                cs_curve(c, a[i], a[i + 1], a[i + 2], a[i + 3], a[i + 4], a[i + 5]);
            c->n = 0;
            break;
        case 24:                                   /* rcurveline */
            for (i = 0; i + 5 < c->n - 2; i += 6)
                cs_curve(c, a[i], a[i + 1], a[i + 2], a[i + 3], a[i + 4], a[i + 5]);
            if (i + 1 < c->n)
                cs_line(c, a[i], a[i + 1]);
            c->n = 0;
            break;
        case 25:                                   /* rlinecurve */
            for (i = 0; i + 1 < c->n - 6; i += 2)
                cs_line(c, a[i], a[i + 1]);
            if (i + 5 < c->n)
                cs_curve(c, a[i], a[i + 1], a[i + 2], a[i + 3], a[i + 4], a[i + 5]);
            c->n = 0;
            break;
        case 26: {                                 /* vvcurveto */
            float dx1 = 0;
            i = 0;
            if (c->n & 1)
                dx1 = a[i++];
            for (; i + 3 < c->n; i += 4, dx1 = 0)
                cs_curve(c, dx1, a[i], a[i + 1], a[i + 2], 0, a[i + 3]);
            c->n = 0;
            break;
        }
        case 27: {                                 /* hhcurveto */
            float dy1 = 0;
            i = 0;
            if (c->n & 1)
                dy1 = a[i++];
            for (; i + 3 < c->n; i += 4, dy1 = 0)
                cs_curve(c, a[i], dy1, a[i + 1], a[i + 2], a[i + 3], 0);
            c->n = 0;
            break;
        }
        case 30: case 31: {                        /* vhcurveto hvcurveto */
            int h = b0 == 31;
            for (i = 0; i + 3 < c->n; i += 4, h = !h) {
                float last = (c->n - i == 5) ? a[i + 4] : 0;
                if (h)
                    cs_curve(c, a[i], 0, a[i + 1], a[i + 2], last, a[i + 3]);
                else
                    cs_curve(c, 0, a[i], a[i + 1], a[i + 2], a[i + 3], last);
            }
            c->n = 0;
            break;
        }
        case 10: case 29: {                        /* callsubr callgsubr */
            uint32_t idx = b0 == 10 ? f->cff_lsubr : f->cff_gsubr, s0, sl;
            int k;
            if (c->n < 1)
                return 1;
            k = (int)c->st[--c->n] + cs_bias(cff_count(f, idx));
            if (k < 0 || !cff_item(f, idx, (uint32_t)k, &s0, &sl))
                return 1;
            if (cs_run(c, s0, s0 + sl, depth + 1))
                return 1;
            break;
        }
        case 11:                                   /* return */
            return 0;
        case 14:                                   /* endchar */
            cs_close(c);
            return 1;
        case 12: {
            int b1 = p < f->size ? f->d[p++] : 0;
            if (b1 == 35 && c->n >= 12) {          /* flex */
                cs_curve(c, a[0], a[1], a[2], a[3], a[4], a[5]);
                cs_curve(c, a[6], a[7], a[8], a[9], a[10], a[11]);
            } else if (b1 == 34 && c->n >= 7) {    /* hflex */
                cs_curve(c, a[0], 0, a[1], a[2], a[3], 0);
                cs_curve(c, a[4], 0, a[5], -a[2], a[6], 0);
            } else if (b1 == 36 && c->n >= 9) {    /* hflex1 */
                cs_curve(c, a[0], a[1], a[2], a[3], a[4], 0);
                cs_curve(c, a[5], 0, a[6], a[7], a[8], -(a[1] + a[3] + a[7]));
            } else if (b1 == 37 && c->n >= 11) {   /* flex1 */
                float dx = a[0] + a[2] + a[4] + a[6] + a[8], dy = a[1] + a[3] + a[5] + a[7] + a[9];
                cs_curve(c, a[0], a[1], a[2], a[3], a[4], a[5]);
                if (fabsf(dx) > fabsf(dy))
                    cs_curve(c, a[6], a[7], a[8], a[9], a[10], -dy);
                else
                    cs_curve(c, a[6], a[7], a[8], a[9], -dx, a[10]);
            }
            c->n = 0;
            break;
        }
        default:
            c->n = 0;
            break;
        }
    }
    return 0;
}

static void cff_outline(const qrx_ttf_t *f, int g, const xform_t *X, segs_t *S, float tol)
{
    uint32_t s0, sl;
    cs_t c;
    if (!cff_item(f, f->cff_cs, (uint32_t)g, &s0, &sl))
        return;
    memset(&c, 0, sizeof(c));
    c.f = f;
    c.X = X;
    c.S = S;
    c.tol = tol;
    cs_run(&c, s0, s0 + sl, 0);
    cs_close(&c);
}

static void outline(const qrx_ttf_t *f, int g, const xform_t *X, segs_t *S, float tol, int depth)
{
    uint32_t len, o, p;
    int nc;
    if (f->cff_cs) {
        cff_outline(f, g, X, S, tol);
        return;
    }
    o = glyph_off(f, g, &len);
    if (!o || depth > 8)
        return;
    nc = s16(f, o);
    if (nc >= 0) {
        int npts, i, c, start;
        uint32_t ilen, fl, xs, ys;
        uint8_t *flags;
        float *px, *py;
        if (!nc)
            return;
        npts = (int)u16(f, o + 10 + 2 * (uint32_t)(nc - 1)) + 1;
        if (npts <= 0 || npts > 65536)
            return;
        ilen = u16(f, o + 10 + 2 * (uint32_t)nc);
        fl = o + 12 + 2 * (uint32_t)nc + ilen;
        flags = (uint8_t *)malloc((size_t)npts);
        px = (float *)malloc((size_t)npts * sizeof(float));
        py = (float *)malloc((size_t)npts * sizeof(float));
        if (!flags || !px || !py)
            goto out;
        for (i = 0, p = fl; i < npts && p < f->size;) {    /* flags, with repeats */
            uint8_t v = f->d[p++];
            flags[i++] = v;
            if (v & 8 && p < f->size) {
                int r = f->d[p++];
                while (r-- > 0 && i < npts)
                    flags[i++] = v;
            }
        }
        if (i < npts)
            goto out;
        xs = p;
        {
            int x = 0, y = 0;
            for (i = 0; i < npts; i++) {                    /* x deltas */
                if (flags[i] & 2) {
                    int d = p < f->size ? f->d[p] : 0;
                    p++;
                    x += (flags[i] & 16) ? d : -d;
                } else if (!(flags[i] & 16)) {
                    x += s16(f, p);
                    p += 2;
                }
                px[i] = (float)x;
            }
            ys = p;
            (void)xs;
            p = ys;
            for (i = 0; i < npts; i++) {                    /* y deltas */
                if (flags[i] & 4) {
                    int d = p < f->size ? f->d[p] : 0;
                    p++;
                    y += (flags[i] & 32) ? d : -d;
                } else if (!(flags[i] & 32)) {
                    y += s16(f, p);
                    p += 2;
                }
                py[i] = (float)y;
            }
        }
        for (i = 0; i < npts; i++) {                        /* to the composite's space */
            float x = px[i], y = py[i];
            px[i] = X->a * x + X->c * y + X->e;
            py[i] = X->b * x + X->d * y + X->f;
        }
        start = 0;
        for (c = 0; c < nc; c++) {
            int end = (int)u16(f, o + 10 + 2 * (uint32_t)c), n, k, first;
            float sx, sy, lx, ly;
            if (end < start || end >= npts)
                break;
            n = end - start + 1;
            /* the start: the first on-curve point, or the middle of the first two off ones */
            first = -1;
            for (k = 0; k < n; k++)
                if (flags[start + k] & 1) {
                    first = k;
                    break;
                }
            if (first < 0) {
                sx = (px[start] + px[start + (1 % n)]) / 2;
                sy = (py[start] + py[start + (1 % n)]) / 2;
                first = 0;
            } else {
                sx = px[start + first];
                sy = py[start + first];
            }
            lx = sx;
            ly = sy;
            {
                int have_ctrl = 0;
                float cx = 0, cy = 0;
                for (k = 1; k <= n; k++) {
                    int idx = start + (first + k) % n;
                    float x = px[idx], y = py[idx];
                    int on = flags[idx] & 1;
                    if (k == n && !(flags[start + first] & 1)) {   /* all-off start: close on it */
                        x = sx; y = sy; on = 1;
                    }
                    if (on) {
                        if (have_ctrl)
                            quad_add(S, lx, ly, cx, cy, x, y, tol);
                        else
                            seg_add(S, lx, ly, x, y);
                        lx = x;
                        ly = y;
                        have_ctrl = 0;
                    } else {
                        if (have_ctrl) {
                            float mx = (cx + x) / 2, my = (cy + y) / 2;
                            quad_add(S, lx, ly, cx, cy, mx, my, tol);
                            lx = mx;
                            ly = my;
                        }
                        cx = x;
                        cy = y;
                        have_ctrl = 1;
                    }
                }
                if (have_ctrl)
                    quad_add(S, lx, ly, cx, cy, sx, sy, tol);
                else if (lx != sx || ly != sy)
                    seg_add(S, lx, ly, sx, sy);
            }
            start = end + 1;
        }
    out:
        free(flags);
        free(px);
        free(py);
        return;
    }
    /* composite: components with an offset and maybe a scale or a 2x2 matrix */
    p = o + 10;
    for (;;) {
        uint32_t fl = u16(f, p), gi = u16(f, p + 2);
        float dx, dy, a = 1, b = 0, c = 0, d = 1;
        xform_t Y;
        p += 4;
        if (fl & 1) {                       /* ARG_1_AND_2_ARE_WORDS */
            dx = (float)s16(f, p);
            dy = (float)s16(f, p + 2);
            p += 4;
        } else {
            dx = (float)(int8_t)(p < f->size ? f->d[p] : 0);
            dy = (float)(int8_t)(p + 1 < f->size ? f->d[p + 1] : 0);
            p += 2;
        }
        if (!(fl & 2))                      /* point matching: not supported, no offset */
            dx = dy = 0;
        if (fl & 8) {                       /* WE_HAVE_A_SCALE (F2Dot14) */
            a = d = (float)s16(f, p) / 16384.0f;
            p += 2;
        } else if (fl & 0x40) {             /* X and Y scale */
            a = (float)s16(f, p) / 16384.0f;
            d = (float)s16(f, p + 2) / 16384.0f;
            p += 4;
        } else if (fl & 0x80) {             /* two by two */
            a = (float)s16(f, p) / 16384.0f;
            b = (float)s16(f, p + 2) / 16384.0f;
            c = (float)s16(f, p + 4) / 16384.0f;
            d = (float)s16(f, p + 6) / 16384.0f;
            p += 8;
        }
        /* Y = X . (component's matrix, then the offset) */
        Y.a = X->a * a + X->c * b;
        Y.b = X->b * a + X->d * b;
        Y.c = X->a * c + X->c * d;
        Y.d = X->b * c + X->d * d;
        Y.e = X->a * dx + X->c * dy + X->e;
        Y.f = X->b * dx + X->d * dy + X->f;
        outline(f, (int)gi, &Y, S, tol, depth + 1);
        if (!(fl & 0x20) || p >= f->size)   /* MORE_COMPONENTS */
            break;
    }
}

/* one line segment into the accumulation buffer (pixels, y down); w is the row length */
static void acc_line(float *acc, int w, int h, float x0, float y0, float x1, float y1)
{
    float dir, dxdy, x;
    int y, ystart, yend;
    if (y0 == y1)
        return;
    if (y0 < y1) {
        dir = 1;
    } else {
        float t;
        dir = -1;
        t = x0; x0 = x1; x1 = t;
        t = y0; y0 = y1; y1 = t;
    }
    dxdy = (x1 - x0) / (y1 - y0);
    x = x0;
    if (y0 < 0) {
        x -= y0 * dxdy;
        y0 = 0;
    }
    if (y1 > (float)h)
        y1 = (float)h;
    ystart = (int)floorf(y0);
    yend = (int)ceilf(y1);
    for (y = ystart; y < yend; y++) {
        float *row = acc + (size_t)y * (size_t)w;
        float top = (float)y > y0 ? (float)y : y0, bot = (float)(y + 1) < y1 ? (float)(y + 1) : y1;
        float dy = bot - top, xn = x + dxdy * dy, d = dy * dir;
        float xa = x < xn ? x : xn, xb = x < xn ? xn : x;
        int ia, ib;
        if (xa < 0)
            xa = 0;
        if (xb > (float)(w - 2))
            xb = (float)(w - 2);
        if (xa > xb)
            xa = xb;
        ia = (int)floorf(xa);
        ib = (int)ceilf(xb);
        if (ib <= ia + 1) {                                  /* within one or two pixels */
            float xm = 0.5f * (xa + xb) - (float)ia;
            row[ia] += d - d * xm;
            row[ia + 1] += d * xm;
        } else {
            float s = 1.0f / (xb - xa), xaf = xa - (float)ia, xbf = xb - (float)ib + 1.0f;
            float a0 = 0.5f * s * (1 - xaf) * (1 - xaf), am = 0.5f * s * xbf * xbf;
            int k;
            row[ia] += d * a0;
            if (ib == ia + 2) {
                row[ia + 1] += d * (1 - a0 - am);
            } else {
                float a1 = s * (1.5f - xaf), a2;
                row[ia + 1] += d * (a1 - a0);
                for (k = ia + 2; k < ib - 1; k++)
                    row[k] += d * s;
                a2 = a1 + (float)(ib - ia - 3) * s;
                row[ib - 1] += d * (1 - a2 - am);
            }
            row[ib] += d * am;
        }
        x = xn;
    }
}

uint8_t *qrx_ttf_render(const qrx_ttf_t *f, int glyph, float scale, float shear, float bold,
                        int *w, int *h, int *x0, int *y0)
{
    segs_t S = { 0, 0, 0 };
    xform_t X = { 1, 0, 0, 1, 0, 0 };
    float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f, *acc, sum;
    int i, W, H, bw, ix0, iy0, x, y, extra = bold > 0 ? (int)ceilf(bold) : 0;
    uint8_t *out;
    if (!f || scale <= 0)
        return NULL;
    outline(f, glyph, &X, &S, 0.35f / scale, 0);
    if (!S.n) {
        free(S.s);
        return NULL;
    }
    for (i = 0; i < S.n; i++) {                              /* to pixels: y down, sheared */
        seg_t *s = &S.s[i];
        s->x0 = (s->x0 + shear * s->y0) * scale;
        s->x1 = (s->x1 + shear * s->y1) * scale;
        s->y0 = -s->y0 * scale;
        s->y1 = -s->y1 * scale;
        if (s->x0 < minx) minx = s->x0;
        if (s->x1 < minx) minx = s->x1;
        if (s->x0 > maxx) maxx = s->x0;
        if (s->x1 > maxx) maxx = s->x1;
        if (s->y0 < miny) miny = s->y0;
        if (s->y1 < miny) miny = s->y1;
        if (s->y0 > maxy) maxy = s->y0;
        if (s->y1 > maxy) maxy = s->y1;
    }
    ix0 = (int)floorf(minx);
    iy0 = (int)floorf(miny);
    W = (int)ceilf(maxx) - ix0 + 1 + extra;
    H = (int)ceilf(maxy) - iy0 + 1;
    if (W <= 0 || H <= 0 || W > 4096 || H > 4096) {
        free(S.s);
        return NULL;
    }
    bw = W + 2;
    acc = (float *)calloc((size_t)bw * (size_t)H + 1, sizeof(float));
    out = (uint8_t *)malloc((size_t)W * (size_t)H);
    if (!acc || !out) {
        free(acc);
        free(out);
        free(S.s);
        return NULL;
    }
    for (i = 0; i < S.n; i++)
        acc_line(acc, bw, H, S.s[i].x0 - (float)ix0, S.s[i].y0 - (float)iy0, S.s[i].x1 - (float)ix0,
                 S.s[i].y1 - (float)iy0);
    free(S.s);
    for (y = 0; y < H; y++) {
        sum = 0;
        for (x = 0; x < W; x++) {
            float v;
            sum += acc[(size_t)y * (size_t)bw + (size_t)x];
            v = fabsf(sum);
            if (v > 1)
                v = 1;
            out[(size_t)y * (size_t)W + (size_t)x] = (uint8_t)(v * 255.0f + 0.5f);
        }
        if (bold > 0) {                                      /* smear to the right: bolder */
            for (x = W - 1; x > 0; x--) {
                uint8_t *r = out + (size_t)y * (size_t)W;
                int k, v = r[x];
                for (k = 1; k <= extra && x - k >= 0; k++) {
                    float wgt = (float)k <= bold ? 1.0f : bold - (float)(k - 1);
                    int c = (int)((float)r[x - k] * wgt);
                    if (c > v)
                        v = c;
                }
                r[x] = (uint8_t)v;
            }
        }
    }
    free(acc);
    *w = W;
    *h = H;
    *x0 = ix0;
    *y0 = iy0;
    return out;
}
