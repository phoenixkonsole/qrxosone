/*
 * maggie.library for QRXOS3: the 3D library of the Apollo Vampire V4 (SAGA's texture-mapping unit
 * "Maggie"), as a software renderer in the HLE.
 *
 * The API, its registers (bias 30, floats in FP0-FP2) and its conventions follow the library of
 * Full Panic (github.com/RMortenB/MaggieLibrary, MIT licence; docs/QRXOS3.md "maggie.library"):
 * world, view and perspective matrices (row vectors: translation in m[3][*]), the vertex
 * (position, normal, u v w, colour: 40 bytes), colour as intensity only (grey) times the tint of
 * magSetRGB, a 16-bit w-buffer holding z/w * 65535 (smaller is nearer), clockwise front faces
 * (MAG_DRAWMODE_CULL_CCW swaps), textures square and 32-1024 pixels with their mip chain, DXT1 as
 * Maggie reads it (little-endian blocks, 10:6 interpolation, index 3 transparent in 3-colour
 * blocks), 16-bit R5G6B5 or 32-bit output. The rendering itself is this file's: perspective-correct
 * scanline polygons with nearest or bilinear texels.
 *
 * Everything the program hands over lives in its (big-endian) memory and is converted on upload;
 * vertex and index buffers and textures are host-side, the depth buffer is in guest memory so that
 * magGetDepthBuffer returns it.
 */
#include "qrx_mos.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define RD32(a) qrx_mos_rd32(m, (a))
#define RD16(a) qrx_mos_rd16(m, (a))

#define MAG_DRAWMODE_DEPTHBUFFER 0x0001
#define MAG_DRAWMODE_BILINEAR 0x0002
#define MAG_DRAWMODE_32BIT 0x0004
#define MAG_DRAWMODE_LIGHTING 0x0008
#define MAG_DRAWMODE_CULL_CCW 0x0010
#define MAG_DRAWMODE_TEXGEN_MASK 0x0060
#define MAG_DRAWMODE_TEXGEN_POS 0x0020
#define MAG_DRAWMODE_TEXGEN_NORMAL 0x0040
#define MAG_DRAWMODE_TEXGEN_REFLECT 0x0060
#define MAG_DRAWMODE_MIPMAP 0x0080
#define MAG_DRAWMODE_BLEND_ADD 0x0100
#define MAG_DRAWMODE_BLEND_MUL 0x0200
#define MAG_DRAWMODE_DEPTH_MASK 0x2000
#define MAG_TEXFMT_MASK 0x00FF
#define MAG_TEXFMT_DXT1 0
#define MAG_TEXFMT_RGB 1
#define MAG_TEXFMT_RGBA 2
#define MAG_LIGHT_POINT 1
#define MAG_LIGHT_DIRECTIONAL 2
#define MAG_LIGHT_SPOT 3
#define MAG_LIGHT_AMBIENT 4

#define MAX_HANDLES 1024
#define MAX_POLY 260
#define IMM_MAX 1023

typedef struct { float x, y, z; } v3;
typedef struct { float x, y, z, w; } v4;
typedef struct { float m[4][4]; } m4;
typedef struct { v3 pos, nrm; float u, v; uint32_t col; } mvert;       /* col: 0..0xFFFF intensity */
typedef struct { uint32_t n; mvert *v; } vbuf;
typedef struct { uint32_t n; uint16_t *i; } ibuf;
typedef struct { int log2; uint32_t *lvl[6]; } tex;                     /* ARGB, level 0 = top */
typedef struct { int type; v3 pos, dir; float col, att, phi; } light;
/* a vertex ready for the rasterizer: screen x, y, depth z/w*65535, 1/w, u/w, v/w, intensity */
typedef struct { float x, y, z, oow, uow, vow, i; } svert;
/* a clip-space vertex */
typedef struct { v4 p; float u, v, i; } cvert;

static struct {
    uint32_t screen, depth;           /* guest addresses */
    uint32_t xres, yres, depth_size;
    uint32_t mode, rgb, clear_col, clear_depth;
    uint16_t txtr, vb, ib;
    m4 world, view, persp;
    light lights[8];
    int sx0, sy0, sx1, sy1;            /* scissor, inclusive */
    vbuf vbs[MAX_HANDLES];
    ibuf ibs[MAX_HANDLES];
    tex texs[MAX_HANDLES];
    /* immediate mode */
    mvert imm[IMM_MAX];
    uint32_t nimm;
    v3 cur_nrm;
    float cur_u, cur_v;
    uint32_t cur_col;
} M;

/* ---- helpers */
static float gfloat(qrx_mos_t *m, uint32_t a)
{
    uint32_t u = RD32(a);
    float f;
    memcpy(&f, &u, 4);
    return f;
}
static float fpreg(qrx_mos_t *m, int n)      /* the 68881's FPn of the calling task */
{
    double d;
    memcpy(&d, &m->ppc.cpu.fpr[n], 8);
    return (float)d;
}
static uint32_t gray(uint32_t rgb)
{
    uint32_t g = (uint32_t)(((rgb >> 16) & 0xFF) * 0.299f + ((rgb >> 8) & 0xFF) * 0.587f + (rgb & 0xFF) * 0.114f);
    return g > 255 ? 255 : g;
}
static void ident(m4 *a)
{
    memset(a, 0, sizeof(*a));
    a->m[0][0] = a->m[1][1] = a->m[2][2] = a->m[3][3] = 1.0f;
}
static void load_mat(qrx_mos_t *m, m4 *d, uint32_t a)
{
    int r, c;
    for (r = 0; r < 4; r++)
        for (c = 0; c < 4; c++)
            d->m[r][c] = gfloat(m, a + 4u * (4u * r + c));
}
static v4 tform(const m4 *a, v4 p)
{
    v4 r;
    r.x = a->m[0][0] * p.x + a->m[1][0] * p.y + a->m[2][0] * p.z + a->m[3][0] * p.w;
    r.y = a->m[0][1] * p.x + a->m[1][1] * p.y + a->m[2][1] * p.z + a->m[3][1] * p.w;
    r.z = a->m[0][2] * p.x + a->m[1][2] * p.y + a->m[2][2] * p.z + a->m[3][2] * p.w;
    r.w = a->m[0][3] * p.x + a->m[1][3] * p.y + a->m[2][3] * p.z + a->m[3][3] * p.w;
    return r;
}
static v3 norm3(v3 a)
{
    float l = sqrtf(a.x * a.x + a.y * a.y + a.z * a.z);
    if (l > 1e-12f) { a.x /= l; a.y /= l; a.z /= l; }
    return a;
}
static void read_vert(qrx_mos_t *m, uint32_t a, mvert *v)    /* struct MaggieVertex: 40 bytes */
{
    v->pos.x = gfloat(m, a); v->pos.y = gfloat(m, a + 4); v->pos.z = gfloat(m, a + 8);
    v->nrm.x = gfloat(m, a + 12); v->nrm.y = gfloat(m, a + 16); v->nrm.z = gfloat(m, a + 20);
    v->u = gfloat(m, a + 24); v->v = gfloat(m, a + 28);
    v->col = gray(RD32(a + 36)) * 0x101u;
}

/* ---- textures */
static uint32_t c565(unsigned c)
{
    unsigned r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}
static void dxt1(const uint8_t *s, uint32_t *d, int w)
{
    int x, y, bx, by;
    for (by = 0; by < w / 4; by++)
        for (bx = 0; bx < w / 4; bx++, s += 8) {
            unsigned c0 = s[0] | s[1] << 8, c1 = s[2] | s[3] << 8;
            uint32_t px = (uint32_t)s[4] | (uint32_t)s[5] << 8 | (uint32_t)s[6] << 16 | (uint32_t)s[7] << 24, col[4];
            uint32_t a = c565(c0), b = c565(c1);
            int k;
            col[0] = 0xFF000000u | a;
            col[1] = 0xFF000000u | b;
            if (c0 > c1) {
                col[2] = 0xFF000000u; col[3] = 0xFF000000u;
                for (k = 0; k < 3; k++) {
                    unsigned ca = (a >> (8 * k)) & 0xFF, cb = (b >> (8 * k)) & 0xFF;
                    col[2] |= ((ca * 10 + cb * 6) / 16) << (8 * k);
                    col[3] |= ((ca * 6 + cb * 10) / 16) << (8 * k);
                }
            } else {
                col[2] = 0xFF000000u;
                for (k = 0; k < 3; k++)
                    col[2] |= ((((a >> (8 * k)) & 0xFF) + ((b >> (8 * k)) & 0xFF)) / 2) << (8 * k);
                col[3] = 0;                                    /* transparent */
            }
            for (y = 0; y < 4; y++)
                for (x = 0; x < 4; x++)
                    d[(by * 4 + y) * w + bx * 4 + x] = col[(px >> ((y * 4 + x) * 2)) & 3];
        }
}
static uint32_t sample(const tex *t, int lvl, float u, float v, int bilinear)
{
    int s = 1 << (t->log2 - lvl), mask = s - 1;
    const uint32_t *p = t->lvl[lvl];
    if (!p)
        return 0xFFFFFFFFu;
    u = u * s - 0.5f;
    v = v * s - 0.5f;
    if (!bilinear) {
        int x = (int)floorf(u + 0.5f) & mask, y = (int)floorf(v + 0.5f) & mask;
        return p[y * s + x];
    } else {
        float fu = floorf(u), fv = floorf(v), au = u - fu, av = v - fv;
        int x0 = (int)fu & mask, y0 = (int)fv & mask, x1 = (x0 + 1) & mask, y1 = (y0 + 1) & mask;
        uint32_t q[4] = { p[y0 * s + x0], p[y0 * s + x1], p[y1 * s + x0], p[y1 * s + x1] }, r = 0;
        int k;
        for (k = 0; k < 32; k += 8) {
            float c0 = ((q[0] >> k) & 0xFF) * (1 - au) + ((q[1] >> k) & 0xFF) * au;
            float c1 = ((q[2] >> k) & 0xFF) * (1 - au) + ((q[3] >> k) & 0xFF) * au;
            r |= (uint32_t)(c0 * (1 - av) + c1 * av + 0.5f) << k;
        }
        return r;
    }
}

/* ---- the rasterizer: one convex polygon in screen space */
static void put_pixel(qrx_mos_t *m, uint32_t x, uint32_t y, uint32_t c, float in)
{
    unsigned r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    unsigned tr = (M.rgb >> 16) & 0xFF, tg = (M.rgb >> 8) & 0xFF, tb = M.rgb & 0xFF;
    uint8_t *px;
    r = (unsigned)(r * tr * in / 255.0f);
    g = (unsigned)(g * tg * in / 255.0f);
    b = (unsigned)(b * tb * in / 255.0f);
    if (M.mode & MAG_DRAWMODE_32BIT) {
        px = m->mem + M.screen + (y * M.xres + x) * 4u;
        if (M.mode & MAG_DRAWMODE_BLEND_ADD) {
            r += px[1]; g += px[2]; b += px[3];
        } else if (M.mode & MAG_DRAWMODE_BLEND_MUL) {
            r = r * px[1] / 255; g = g * px[2] / 255; b = b * px[3] / 255;
        }
        px[0] = 0xFF; px[1] = (uint8_t)(r > 255 ? 255 : r); px[2] = (uint8_t)(g > 255 ? 255 : g); px[3] = (uint8_t)(b > 255 ? 255 : b);
    } else {
        unsigned o;
        px = m->mem + M.screen + (y * M.xres + x) * 2u;
        if (M.mode & (MAG_DRAWMODE_BLEND_ADD | MAG_DRAWMODE_BLEND_MUL)) {
            uint32_t d = c565((unsigned)px[0] << 8 | px[1]);
            unsigned dr = (d >> 16) & 0xFF, dg = (d >> 8) & 0xFF, db = d & 0xFF;
            if (M.mode & MAG_DRAWMODE_BLEND_ADD) { r += dr; g += dg; b += db; }
            else { r = r * dr / 255; g = g * dg / 255; b = b * db / 255; }
        }
        if (r > 255) r = 255;
        if (g > 255) g = 255;
        if (b > 255) b = 255;
        o = (r >> 3) << 11 | (g >> 2) << 5 | (b >> 3);
        px[0] = (uint8_t)(o >> 8); px[1] = (uint8_t)o;
    }
}
static void raster(qrx_mos_t *m, const svert *v, int n)
{
    const tex *t = M.txtr < MAX_HANDLES && M.texs[M.txtr].lvl[0] ? &M.texs[M.txtr] : NULL;
    int i, y, ymin, ymax, lvl = 0, persp = !(M.mode & 0x1000), zb = M.mode & MAG_DRAWMODE_DEPTHBUFFER;
    float fy0 = 1e30f, fy1 = -1e30f, area = 0;
    for (i = 0; i < n; i++) {
        const svert *a = &v[i], *b = &v[(i + 1) % n];
        area += a->x * b->y - b->x * a->y;
        if (a->y < fy0) fy0 = a->y;
        if (a->y > fy1) fy1 = a->y;
    }
    /* clockwise front faces in screen space (y down): negative shoelace sum; CULL_CCW swaps */
    if ((M.mode & MAG_DRAWMODE_CULL_CCW) ? area <= 0 : area >= 0)
        return;
    if (t && (M.mode & MAG_DRAWMODE_MIPMAP)) {
        /* one mip level for the whole polygon, from its texel to pixel ratio */
        float ua = 0, uvarea = 0;
        for (i = 0; i < n; i++) {
            const svert *a = &v[i], *b = &v[(i + 1) % n];
            float au = a->uow / a->oow, av = a->vow / a->oow, bu = b->uow / b->oow, bv = b->vow / b->oow;
            uvarea += au * bv - bu * av;
        }
        ua = fabsf(uvarea) * (float)(1 << t->log2) * (float)(1 << t->log2) / (fabsf(area) + 1e-6f);
        while (ua > 4.0f && lvl < t->log2 - 5 && t->lvl[lvl + 1]) {
            ua /= 4.0f;
            lvl++;
        }
    }
    ymin = (int)ceilf(fy0 - 0.5f);
    ymax = (int)ceilf(fy1 - 0.5f);
    if (ymin < M.sy0) ymin = M.sy0;
    if (ymax > M.sy1 + 1) ymax = M.sy1 + 1;
    for (y = ymin; y < ymax; y++) {
        float py = y + 0.5f, xl = 1e30f, xr = -1e30f;
        svert L = { 0 }, R = { 0 };
        int x, x0, x1;
        for (i = 0; i < n; i++) {
            const svert *a = &v[i], *b = &v[(i + 1) % n];
            float t0;
            svert p;
            if ((a->y <= py) == (b->y <= py))
                continue;
            t0 = (py - a->y) / (b->y - a->y);
            p.x = a->x + (b->x - a->x) * t0;
            p.z = a->z + (b->z - a->z) * t0;
            p.oow = a->oow + (b->oow - a->oow) * t0;
            p.uow = a->uow + (b->uow - a->uow) * t0;
            p.vow = a->vow + (b->vow - a->vow) * t0;
            p.i = a->i + (b->i - a->i) * t0;
            if (p.x < xl) { xl = p.x; L = p; }
            if (p.x > xr) { xr = p.x; R = p; }
        }
        if (xr < xl)
            continue;
        x0 = (int)ceilf(xl - 0.5f);
        x1 = (int)ceilf(xr - 0.5f);
        if (x0 < M.sx0) x0 = M.sx0;
        if (x1 > M.sx1 + 1) x1 = M.sx1 + 1;
        for (x = x0; x < x1; x++) {
            float f = xr > xl ? (x + 0.5f - xl) / (xr - xl) : 0;
            float z = L.z + (R.z - L.z) * f, in = (L.i + (R.i - L.i) * f) / 65535.0f;
            uint32_t c = 0xFFFFFFFFu;
            if (zb) {
                uint32_t za = M.depth + (y * M.xres + x) * 2u;
                uint32_t d = z < 0 ? 0 : z > 65535.0f ? 65535u : (uint32_t)z;
                if (d >= ((uint32_t)m->mem[za] << 8 | m->mem[za + 1]))
                    continue;
                if (!(M.mode & MAG_DRAWMODE_DEPTH_MASK)) {
                    m->mem[za] = (uint8_t)(d >> 8);
                    m->mem[za + 1] = (uint8_t)d;
                }
            }
            if (t) {
                float oow = L.oow + (R.oow - L.oow) * f, u = L.uow + (R.uow - L.uow) * f, vv = L.vow + (R.vow - L.vow) * f;
                if (persp && oow != 0) { u /= oow; vv /= oow; }
                c = sample(t, lvl, u, vv, M.mode & MAG_DRAWMODE_BILINEAR);
                if (!(c >> 24))
                    continue;                                  /* DXT1's transparent texel */
            }
            put_pixel(m, (uint32_t)x, (uint32_t)y, c, in > 1 ? 1 : in < 0 ? 0 : in);
        }
    }
}

/* ---- vertices: clip space, lighting, near clipping, screen */
static void light_verts(cvert *out, const mvert *vin, uint32_t n)
{
    uint32_t j;
    int k;
    for (j = 0; j < n; j++) {
        v4 wp = tform(&M.world, (v4){ vin[j].pos.x, vin[j].pos.y, vin[j].pos.z, 1 });
        v4 wn = tform(&M.world, (v4){ vin[j].nrm.x, vin[j].nrm.y, vin[j].nrm.z, 0 });
        v3 nn = norm3((v3){ wn.x, wn.y, wn.z });
        float c = 0, base = (float)vin[j].col;
        for (k = 0; k < 8; k++) {
            const light *l = &M.lights[k];
            if (l->type == MAG_LIGHT_AMBIENT)
                c += l->col * 257.0f;
            else if (l->type == MAG_LIGHT_DIRECTIONAL) {
                v3 d = norm3(l->dir);
                float lam = -(d.x * nn.x + d.y * nn.y + d.z * nn.z);
                if (lam > 0) c += base * lam * l->col / 256.0f;
            } else if (l->type == MAG_LIGHT_POINT || l->type == MAG_LIGHT_SPOT) {
                v3 d = { l->pos.x - wp.x, l->pos.y - wp.y, l->pos.z - wp.z };
                float dist = sqrtf(d.x * d.x + d.y * d.y + d.z * d.z), lam;
                d = norm3(d);
                lam = d.x * nn.x + d.y * nn.y + d.z * nn.z;
                if (l->type == MAG_LIGHT_SPOT) {
                    v3 sd = norm3(l->dir);
                    if (-(d.x * sd.x + d.y * sd.y + d.z * sd.z) < cosf(l->phi))
                        lam = 0;
                }
                if (lam > 0 && dist > 1e-6f) c += base * lam * (l->att / (dist * dist)) * l->col / 256.0f;
            }
        }
        out[j].i = c > 65535.0f ? 65535.0f : c;
    }
}
static void prepare(cvert *out, const mvert *vin, uint32_t n)
{
    uint32_t j;
    int tg = M.mode & MAG_DRAWMODE_TEXGEN_MASK;
    m4 mv;
    /* the model-view matrix for texgen: world, then view (row vectors: each row of world through view) */
    {
        int r;
        for (r = 0; r < 4; r++) {
            v4 row = tform(&M.view, (v4){ M.world.m[r][0], M.world.m[r][1], M.world.m[r][2], M.world.m[r][3] });
            mv.m[r][0] = row.x; mv.m[r][1] = row.y; mv.m[r][2] = row.z; mv.m[r][3] = row.w;
        }
    }
    for (j = 0; j < n; j++) {
        v4 p = { vin[j].pos.x, vin[j].pos.y, vin[j].pos.z, 1 };
        out[j].p = tform(&M.persp, tform(&M.view, tform(&M.world, p)));
        out[j].u = vin[j].u;
        out[j].v = vin[j].v;
        out[j].i = (float)vin[j].col;
        if (tg == MAG_DRAWMODE_TEXGEN_POS) {
            out[j].u = vin[j].pos.x;
            out[j].v = vin[j].pos.y;
        } else if (tg) {
            v4 vn = tform(&mv, (v4){ vin[j].nrm.x, vin[j].nrm.y, vin[j].nrm.z, 0 });
            v3 nn = norm3((v3){ vn.x, vn.y, vn.z });
            if (tg == MAG_DRAWMODE_TEXGEN_REFLECT) {
                v4 vp = tform(&mv, p);
                float d = vp.x * nn.x + vp.y * nn.y + vp.z * nn.z;
                nn = norm3((v3){ vp.x + 2 * d * nn.x, vp.y + 2 * d * nn.y, vp.z + 2 * d * nn.z });
            }
            out[j].u = nn.x * 0.5f + 0.5f;
            out[j].v = nn.y * 0.5f + 0.5f;
        }
    }
    if (M.mode & MAG_DRAWMODE_LIGHTING)
        light_verts(out, vin, n);
}
static int project(const cvert *c, int n, svert *s)
{
    /* the near plane: z >= 0 in clip space (z/w runs from 0 at near to 1 at far) */
    cvert tmp[MAX_POLY];
    int i, k = 0;
    float hx = (M.xres + 0.5f) * 0.5f, hy = (M.yres + 0.5f) * 0.5f;
    for (i = 0; i < n && k < MAX_POLY - 1; i++) {
        const cvert *a = &c[i], *b = &c[(i + 1) % n];
        int ia = a->p.z >= 0, ib = b->p.z >= 0;
        if (ia)
            tmp[k++] = *a;
        if (ia != ib) {
            float t = a->p.z / (a->p.z - b->p.z);
            cvert q;
            q.p.x = a->p.x + (b->p.x - a->p.x) * t;
            q.p.y = a->p.y + (b->p.y - a->p.y) * t;
            q.p.z = 0;
            q.p.w = a->p.w + (b->p.w - a->p.w) * t;
            q.u = a->u + (b->u - a->u) * t;
            q.v = a->v + (b->v - a->v) * t;
            q.i = a->i + (b->i - a->i) * t;
            tmp[k++] = q;
        }
    }
    for (i = 0; i < k; i++) {
        float w = tmp[i].p.w > 1e-6f ? tmp[i].p.w : 1e-6f, oow = 1.0f / w;
        s[i].x = hx * (tmp[i].p.x * oow + 1.0f);
        s[i].y = hy * (tmp[i].p.y * oow + 1.0f);
        s[i].z = tmp[i].p.z * oow * 65535.0f;
        s[i].oow = oow;
        s[i].uow = tmp[i].u * oow;
        s[i].vow = tmp[i].v * oow;
        s[i].i = tmp[i].i;
    }
    return k;
}
static void draw_poly(qrx_mos_t *m, const cvert *c, int n)
{
    svert s[MAX_POLY];
    int k;
    if (!M.screen || n < 3)
        return;
    k = project(c, n, s);
    if (k >= 3)
        raster(m, s, k);
}
/* triangles or polygons ($FFFF between them) from vertices and optional indices */
static void draw_list(qrx_mos_t *m, const mvert *vin, uint32_t nv, const uint16_t *idx, uint32_t ni, int polys)
{
    cvert *cv = (cvert *)malloc((nv ? nv : 1) * sizeof(cvert)), poly[MAX_POLY];
    uint32_t i, n = 0;
    if (!cv)
        return;
    prepare(cv, vin, nv);
    if (!idx) {
        for (i = 0; i + 2 < nv; i += 3)
            draw_poly(m, &cv[i], 3);
    } else if (!polys) {
        for (i = 0; i + 2 < ni; i += 3) {
            if (idx[i] >= nv || idx[i + 1] >= nv || idx[i + 2] >= nv)
                continue;
            poly[0] = cv[idx[i]]; poly[1] = cv[idx[i + 1]]; poly[2] = cv[idx[i + 2]];
            draw_poly(m, poly, 3);
        }
    } else {
        for (i = 0; i <= ni; i++) {
            if (i == ni || idx[i] == 0xFFFF) {
                if (n >= 3)
                    draw_poly(m, poly, (int)n);
                n = 0;
            } else if (idx[i] < nv && n < MAX_POLY - 4)
                poly[n++] = cv[idx[i]];
        }
    }
    free(cv);
}
static void read_verts(qrx_mos_t *m, uint32_t a, uint32_t n, mvert *out)
{
    uint32_t i;
    for (i = 0; i < n; i++)
        read_vert(m, a + 40u * i, &out[i]);
}
static uint16_t *read_indices(qrx_mos_t *m, uint32_t a, uint32_t n)
{
    uint16_t *p = (uint16_t *)malloc((n ? n : 1) * 2);
    uint32_t i;
    if (p)
        for (i = 0; i < n; i++)
            p[i] = RD16(a + 2u * i);
    return p;
}

/* ---- the library's functions */
static uint32_t g_setscreenmemory(qrx_mos_t *m)
{
    uint32_t x = QRX_D(0), y = QRX_D(1), need;
    M.screen = QRX_A(0);
    M.xres = x > 1920 ? 1920 : x;
    M.yres = y > 1080 ? 1080 : y;
    M.sx0 = M.sy0 = 0;
    M.sx1 = (int)M.xres - 1;
    M.sy1 = (int)M.yres - 1;
    if (M.screen && (uint64_t)M.screen + (uint64_t)M.xres * M.yres * 4 > m->mem_size)
        M.screen = 0;
    need = M.xres * M.yres * 2u;
    if (need > M.depth_size) {
        if (M.depth)
            qrx_mos_dealloc(m, M.depth);
        M.depth = qrx_mos_alloc(m, need, 0);
        M.depth_size = M.depth ? need : 0;
        if (M.depth)
            memset(m->mem + M.depth, 0xFF, need);
    }
    return 0;
}
static uint32_t g_settexture(qrx_mos_t *m) { M.txtr = (uint16_t)QRX_D(1); return 0; }
static uint32_t g_setdrawmode(qrx_mos_t *m) { M.mode = QRX_D(0) & 0xFFFF; return 0; }
static uint32_t g_setrgb(qrx_mos_t *m) { M.rgb = QRX_D(0) & 0xFFFFFF; return 0; }
static uint32_t g_getdepthbuffer(qrx_mos_t *m) { (void)m; return M.depth; }
static uint32_t g_setworld(qrx_mos_t *m) { load_mat(m, &M.world, QRX_A(0)); return 0; }
static uint32_t g_setview(qrx_mos_t *m) { load_mat(m, &M.view, QRX_A(0)); return 0; }
static uint32_t g_setpersp(qrx_mos_t *m) { load_mat(m, &M.persp, QRX_A(0)); return 0; }
static uint32_t draw_up(qrx_mos_t *m, uint32_t vtx, uint32_t nv, uint32_t idx, uint32_t ni, int polys)
{
    mvert *v = (mvert *)malloc((nv ? nv : 1) * sizeof(mvert));
    uint16_t *ix = idx ? read_indices(m, idx, ni) : NULL;
    if (v) {
        read_verts(m, vtx, nv, v);
        draw_list(m, v, nv, ix, ni, polys);
    }
    free(v);
    free(ix);
    return 0;
}
static uint32_t g_drawtrisup(qrx_mos_t *m) { return draw_up(m, QRX_A(0), QRX_D(0) & 0xFFFF, 0, 0, 0); }
static uint32_t g_drawidxtrisup(qrx_mos_t *m) { return draw_up(m, QRX_A(0), QRX_D(0) & 0xFFFF, QRX_A(1), QRX_D(1) & 0xFFFF, 0); }
static uint32_t g_drawidxpolysup(qrx_mos_t *m) { return draw_up(m, QRX_A(0), QRX_D(0) & 0xFFFF, QRX_A(1), QRX_D(1) & 0xFFFF, 1); }
static uint32_t g_setvb(qrx_mos_t *m) { M.vb = (uint16_t)QRX_D(0); return 0; }
static uint32_t g_setib(qrx_mos_t *m) { M.ib = (uint16_t)QRX_D(0); return 0; }
static uint32_t draw_buf(qrx_mos_t *m, uint32_t first, uint32_t nv, uint32_t start, uint32_t ni, int indexed, int polys)
{
    const vbuf *vb = M.vb < MAX_HANDLES ? &M.vbs[M.vb] : NULL;
    const ibuf *ib = M.ib < MAX_HANDLES ? &M.ibs[M.ib] : NULL;
    if (!vb || !vb->v)
        return 0;
    if (!indexed) {
        if (first + nv > vb->n) nv = first < vb->n ? vb->n - first : 0;
        draw_list(m, vb->v + first, nv, NULL, 0, 0);
        return 0;
    }
    if (!ib || !ib->i || start >= ib->n)
        return 0;
    if (start + ni > ib->n) ni = ib->n - start;
    draw_list(m, vb->v, vb->n, ib->i + start, ni, polys);     /* indices are absolute */
    (void)first;
    return 0;
}
static uint32_t g_drawtris(qrx_mos_t *m) { return draw_buf(m, QRX_D(0) & 0xFFFF, QRX_D(1) & 0xFFFF, 0, 0, 0, 0); }
static uint32_t g_drawidxtris(qrx_mos_t *m) { return draw_buf(m, QRX_D(0) & 0xFFFF, QRX_D(1) & 0xFFFF, QRX_D(2) & 0xFFFF, QRX_D(3) & 0xFFFF, 1, 0); }
static uint32_t g_drawidxpolys(qrx_mos_t *m) { return draw_buf(m, QRX_D(0) & 0xFFFF, QRX_D(1) & 0xFFFF, QRX_D(2) & 0xFFFF, QRX_D(3) & 0xFFFF, 1, 1); }
static uint32_t g_nop(qrx_mos_t *m) { (void)m; return 0; }
static uint32_t g_allocvb(qrx_mos_t *m)
{
    uint32_t n = QRX_D(0) & 0xFFFF, i;
    for (i = 0; i < MAX_HANDLES; i++)
        if (!M.vbs[i].v) {
            M.vbs[i].v = (mvert *)calloc(n ? n : 1, sizeof(mvert));
            if (!M.vbs[i].v)
                return 0xFFFF;
            M.vbs[i].n = n;
            return i;
        }
    return 0xFFFF;
}
static vbuf *vb_of(qrx_mos_t *m) { uint32_t h = QRX_D(0) & 0xFFFF; return h < MAX_HANDLES && M.vbs[h].v ? &M.vbs[h] : NULL; }
static uint32_t vb_range(const vbuf *b, uint32_t start, uint32_t n) { return start >= b->n ? 0 : start + n > b->n ? b->n - start : n; }
static uint32_t g_uploadvb(qrx_mos_t *m)
{
    vbuf *b = vb_of(m);
    uint32_t start = QRX_D(1) & 0xFFFF, n;
    if (!b) return 0;
    n = vb_range(b, start, QRX_D(2) & 0xFFFF);
    read_verts(m, QRX_A(0), n, b->v + start);
    return 0;
}
/* one attribute: 0 positions, 1 normals, 2 uv, 3 uvw, 4 colours */
static uint32_t upload_attr(qrx_mos_t *m, int what)
{
    vbuf *b = vb_of(m);
    uint32_t start = QRX_D(1) & 0xFFFF, a = QRX_A(0), n, i, stride = what == 2 ? 8u : what == 4 ? 4u : 12u;
    if (!b) return 0;
    n = vb_range(b, start, QRX_D(2) & 0xFFFF);
    for (i = 0; i < n; i++, a += stride) {
        mvert *v = &b->v[start + i];
        if (what == 0) { v->pos.x = gfloat(m, a); v->pos.y = gfloat(m, a + 4); v->pos.z = gfloat(m, a + 8); }
        else if (what == 1) { v->nrm.x = gfloat(m, a); v->nrm.y = gfloat(m, a + 4); v->nrm.z = gfloat(m, a + 8); }
        else if (what == 4) v->col = gray(RD32(a)) * 0x101u;
        else { v->u = gfloat(m, a); v->v = gfloat(m, a + 4); }
    }
    return 0;
}
static uint32_t g_uploadpos(qrx_mos_t *m) { return upload_attr(m, 0); }
static uint32_t g_uploadnrm(qrx_mos_t *m) { return upload_attr(m, 1); }
static uint32_t g_uploaduv2(qrx_mos_t *m) { return upload_attr(m, 2); }
static uint32_t g_uploaduv3(qrx_mos_t *m) { return upload_attr(m, 3); }
static uint32_t g_uploadcol(qrx_mos_t *m) { return upload_attr(m, 4); }
static uint32_t g_freevb(qrx_mos_t *m)
{
    vbuf *b = vb_of(m);
    if (b) { free(b->v); b->v = NULL; b->n = 0; }
    return 0;
}
static uint32_t g_allocib(qrx_mos_t *m)
{
    uint32_t n = QRX_D(0) & 0xFFFF, i;
    for (i = 0; i < MAX_HANDLES; i++)
        if (!M.ibs[i].i) {
            M.ibs[i].i = (uint16_t *)calloc(n ? n : 1, 2);
            if (!M.ibs[i].i)
                return 0xFFFF;
            M.ibs[i].n = n;
            return i;
        }
    return 0xFFFF;
}
static uint32_t g_uploadib(qrx_mos_t *m)
{
    uint32_t h = QRX_D(0) & 0xFFFF, start = QRX_D(1) & 0xFFFF, n = QRX_D(2) & 0xFFFF, i;
    ibuf *b = h < MAX_HANDLES && M.ibs[h].i ? &M.ibs[h] : NULL;
    if (!b || start >= b->n) return 0;
    if (start + n > b->n) n = b->n - start;
    for (i = 0; i < n; i++)
        b->i[start + i] = RD16(QRX_A(0) + 2u * i);
    return 0;
}
static uint32_t g_freeib(qrx_mos_t *m)
{
    uint32_t h = QRX_D(0) & 0xFFFF;
    if (h < MAX_HANDLES) { free(M.ibs[h].i); M.ibs[h].i = NULL; M.ibs[h].n = 0; }
    return 0;
}
static uint32_t g_alloctex(qrx_mos_t *m)
{
    uint32_t s = QRX_D(0) & 0xFFFF, i;
    if (s < 5 || s > 10)
        return 0xFFFF;
    for (i = 0; i < MAX_HANDLES; i++)
        if (!M.texs[i].log2) {
            M.texs[i].log2 = (int)s;
            return i;
        }
    return 0xFFFF;
}
static uint32_t g_uploadtex(qrx_mos_t *m)
{
    uint32_t h = QRX_D(0) & 0xFFFF, mip = QRX_D(1) & 0xFFFF, a = QRX_A(0), fmt = QRX_D(2) & MAG_TEXFMT_MASK, w, i, lvl;
    tex *t = h < MAX_HANDLES && M.texs[h].log2 ? &M.texs[h] : NULL;
    if (!t || mip > (uint32_t)t->log2 || mip < 5)
        return 0;
    lvl = (uint32_t)t->log2 - mip;
    w = 1u << mip;
    if (!t->lvl[lvl] && !(t->lvl[lvl] = (uint32_t *)malloc((size_t)w * w * 4)))
        return 0;
    if ((uint64_t)a + (uint64_t)w * w * 4 > m->mem_size)
        return 0;
    if (fmt == MAG_TEXFMT_DXT1)
        dxt1(m->mem + a, t->lvl[lvl], (int)w);
    else
        for (i = 0; i < w * w; i++) {
            const uint8_t *p = m->mem + a + i * (fmt == MAG_TEXFMT_RGB ? 3u : 4u);
            uint32_t al = fmt == MAG_TEXFMT_RGBA ? (p[3] >= 128 ? 0xFFu : 0u) : 0xFFu;
            t->lvl[lvl][i] = al << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
        }
    return 0;
}
static uint32_t g_freetex(qrx_mos_t *m)
{
    uint32_t h = QRX_D(0) & 0xFFFF;
    int k;
    if (h < MAX_HANDLES) {
        for (k = 0; k < 6; k++) { free(M.texs[h].lvl[k]); M.texs[h].lvl[k] = NULL; }
        M.texs[h].log2 = 0;
    }
    return 0;
}
static uint32_t g_beginscene(qrx_mos_t *m)
{
    int k;
    (void)m;
    for (k = 0; k < 8; k++)
        M.lights[k].type = 0;
    M.rgb = 0xFFFFFF;
    return 0;
}
static uint32_t g_begin(qrx_mos_t *m) { (void)m; M.nimm = 0; return 0; }
static uint32_t g_end(qrx_mos_t *m)
{
    draw_list(m, M.imm, M.nimm - M.nimm % 3, NULL, 0, 0);
    M.nimm = 0;
    return 0;
}
static uint32_t g_vertex(qrx_mos_t *m)
{
    if (M.nimm < IMM_MAX) {
        mvert *v = &M.imm[M.nimm++];
        v->pos = (v3){ fpreg(m, 0), fpreg(m, 1), fpreg(m, 2) };
        v->nrm = M.cur_nrm;
        v->u = M.cur_u;
        v->v = M.cur_v;
        v->col = M.cur_col;
    }
    if (M.nimm == IMM_MAX - IMM_MAX % 3)
        g_end(m);
    return 0;
}
static uint32_t g_normal(qrx_mos_t *m) { M.cur_nrm = (v3){ fpreg(m, 0), fpreg(m, 1), fpreg(m, 2) }; return 0; }
static uint32_t g_texcoord(qrx_mos_t *m) { M.cur_u = fpreg(m, 0); M.cur_v = fpreg(m, 1); return 0; }
static uint32_t g_colour(qrx_mos_t *m) { M.cur_col = gray(QRX_D(0)) * 0x101u; return 0; }
static uint32_t g_clear(qrx_mos_t *m)
{
    uint32_t what = QRX_D(0), n = M.xres * M.yres, i;
    if ((what & 1) && M.screen) {
        if (M.mode & MAG_DRAWMODE_32BIT) {
            uint8_t *p = m->mem + M.screen;
            for (i = 0; i < n; i++, p += 4) {
                p[0] = (uint8_t)(M.clear_col >> 24); p[1] = (uint8_t)(M.clear_col >> 16);
                p[2] = (uint8_t)(M.clear_col >> 8); p[3] = (uint8_t)M.clear_col;
            }
        } else {
            uint32_t c = M.clear_col;
            unsigned o = ((c >> 19) & 31) << 11 | ((c >> 10) & 63) << 5 | ((c >> 3) & 31);
            uint8_t *p = m->mem + M.screen;
            for (i = 0; i < n; i++, p += 2) { p[0] = (uint8_t)(o >> 8); p[1] = (uint8_t)o; }
        }
    }
    if ((what & 2) && M.depth) {
        uint8_t *p = m->mem + M.depth;
        for (i = 0; i < n; i++, p += 2) { p[0] = (uint8_t)(M.clear_depth >> 8); p[1] = (uint8_t)M.clear_depth; }
    }
    return 0;
}
static light *light_of(qrx_mos_t *m) { uint32_t l = QRX_D(0) & 0xFFFF; return l < 8 ? &M.lights[l] : NULL; }
static uint32_t g_lighttype(qrx_mos_t *m) { light *l = light_of(m); if (l) l->type = (int)QRX_D(1); return 0; }
static uint32_t g_lightpos(qrx_mos_t *m) { light *l = light_of(m); if (l) l->pos = (v3){ fpreg(m, 0), fpreg(m, 1), fpreg(m, 2) }; return 0; }
static uint32_t g_lightdir(qrx_mos_t *m) { light *l = light_of(m); if (l) l->dir = (v3){ fpreg(m, 0), fpreg(m, 1), fpreg(m, 2) }; return 0; }
static uint32_t g_lightcone(qrx_mos_t *m) { light *l = light_of(m); if (l) l->phi = fpreg(m, 0); return 0; }
static uint32_t g_lightatt(qrx_mos_t *m) { light *l = light_of(m); if (l) l->att = fpreg(m, 0); return 0; }
static uint32_t g_lightcol(qrx_mos_t *m) { light *l = light_of(m); if (l) l->col = (float)gray(QRX_D(1)); return 0; }
static uint32_t g_clearcol(qrx_mos_t *m) { M.clear_col = QRX_D(0); return 0; }
static uint32_t g_cleardepth(qrx_mos_t *m) { M.clear_depth = QRX_D(0) & 0xFFFF; return 0; }
static uint32_t g_scissor(qrx_mos_t *m)
{
    int x0 = (int)(QRX_D(0) & 0xFFFF), y0 = (int)(QRX_D(1) & 0xFFFF), x1 = (int)(QRX_D(2) & 0xFFFF), y1 = (int)(QRX_D(3) & 0xFFFF);
    if (x1 > (int)M.xres - 1) x1 = (int)M.xres - 1;
    if (y1 > (int)M.yres - 1) y1 = (int)M.yres - 1;
    M.sx0 = x0; M.sy0 = y0; M.sx1 = x1; M.sy1 = y1;
    return 0;
}
/* camera-facing squares of size `size` around each point (struct MaggieSpriteVertex: pos, colour) */
static void sprites(qrx_mos_t *m, const v3 *pos, const uint32_t *col, uint32_t n, float size)
{
    uint32_t i;
    int k;
    for (i = 0; i < n; i++) {
        v4 vp = tform(&M.view, tform(&M.world, (v4){ pos[i].x, pos[i].y, pos[i].z, 1 }));
        static const float cx[4] = { -1, 1, 1, -1 }, cy[4] = { -1, -1, 1, 1 }, cu[4] = { 0, 1, 1, 0 }, cvv[4] = { 0, 0, 1, 1 };
        cvert q[4];
        for (k = 0; k < 4; k++) {
            v4 c = { vp.x + cx[k] * size * 0.5f, vp.y + cy[k] * size * 0.5f, vp.z, 1 };
            q[k].p = tform(&M.persp, c);
            q[k].u = cu[k];
            q[k].v = cvv[k];
            q[k].i = (float)(gray(col[i]) * 0x101u);
        }
        draw_poly(m, q, 4);
        {   /* whichever winding the matrices give: a sprite always faces the camera */
            cvert r[4] = { q[3], q[2], q[1], q[0] };
            draw_poly(m, r, 4);
        }
    }
}
static uint32_t g_drawspritesup(qrx_mos_t *m)
{
    uint32_t n = QRX_D(0) & 0xFFFF, a = QRX_A(0), i;
    v3 *p = (v3 *)malloc((n ? n : 1) * sizeof(v3));
    uint32_t *c = (uint32_t *)malloc((n ? n : 1) * 4);
    if (p && c) {
        for (i = 0; i < n; i++, a += 16) {
            p[i] = (v3){ gfloat(m, a), gfloat(m, a + 4), gfloat(m, a + 8) };
            c[i] = RD32(a + 12);
        }
        sprites(m, p, c, n, fpreg(m, 0));
    }
    free(p);
    free(c);
    return 0;
}
static uint32_t g_drawsprites(qrx_mos_t *m)
{
    const vbuf *vb = M.vb < MAX_HANDLES ? &M.vbs[M.vb] : NULL;
    uint32_t start = QRX_D(0) & 0xFFFF, n = QRX_D(1) & 0xFFFF, i;
    v3 *p;
    uint32_t *c;
    if (!vb || !vb->v || start >= vb->n)
        return 0;
    if (start + n > vb->n) n = vb->n - start;
    p = (v3 *)malloc((n ? n : 1) * sizeof(v3));
    c = (uint32_t *)malloc((n ? n : 1) * 4);
    if (p && c) {
        for (i = 0; i < n; i++) {
            p[i] = vb->v[start + i].pos;
            c[i] = (vb->v[start + i].col >> 8) * 0x010101u;
        }
        sprites(m, p, c, n, fpreg(m, 0));
    }
    free(p);
    free(c);
    return 0;
}

static const qrx_mos_func_t maggie_funcs[] = {
    { -30, "magSetScreenMemory", g_setscreenmemory, 0 },
    { -36, "magSetTexture", g_settexture, 0 },
    { -42, "magSetDrawMode", g_setdrawmode, 0 },
    { -48, "magSetRGB", g_setrgb, 0 },
    { -54, "magGetDepthBuffer", g_getdepthbuffer, 0 },
    { -60, "magSetWorldMatrix", g_setworld, 0 },
    { -66, "magSetViewMatrix", g_setview, 0 },
    { -72, "magSetPerspectiveMatrix", g_setpersp, 0 },
    { -78, "magDrawTrianglesUP", g_drawtrisup, 0 },
    { -84, "magDrawIndexedTrianglesUP", g_drawidxtrisup, 0 },
    { -90, "magDrawIndexedPolygonsUP", g_drawidxpolysup, 0 },
    { -96, "magSetVertexBuffer", g_setvb, 0 },
    { -102, "magSetIndexBuffer", g_setib, 0 },
    { -108, "magDrawTriangles", g_drawtris, 0 },
    { -114, "magDrawIndexedTriangles", g_drawidxtris, 0 },
    { -120, "magDrawIndexedPolygons", g_drawidxpolys, 0 },
    { -126, "magDrawLinearSpan", g_nop, 0 },
    { -132, "magDrawSpan", g_nop, 0 },
    { -138, "magAllocateVertexBuffer", g_allocvb, 0 },
    { -144, "magUploadVertexBuffer", g_uploadvb, 0 },
    { -150, "magFreeVertexBuffer", g_freevb, 0 },
    { -156, "magAllocateIndexBuffer", g_allocib, 0 },
    { -162, "magUploadIndexBuffer", g_uploadib, 0 },
    { -168, "magFreeIndexBuffer", g_freeib, 0 },
    { -174, "magAllocateTexture", g_alloctex, 0 },
    { -180, "magUploadTexture", g_uploadtex, 0 },
    { -186, "magFreeTexture", g_freetex, 0 },
    { -192, "magBeginScene", g_beginscene, 0 },
    { -198, "magEndScene", g_nop, 0 },
    { -204, "magBegin", g_begin, 0 },
    { -210, "magEnd", g_end, 0 },
    { -216, "magVertex", g_vertex, 0 },
    { -222, "magNormal", g_normal, 0 },
    { -228, "magTexCoord", g_texcoord, 0 },
    { -234, "magTexCoord3", g_texcoord, 0 },
    { -240, "magColour", g_colour, 0 },
    { -246, "magClear", g_clear, 0 },
    { -252, "magSetLightType", g_lighttype, 0 },
    { -258, "magSetLightPosition", g_lightpos, 0 },
    { -264, "magSetLightDirection", g_lightdir, 0 },
    { -270, "magSetLightCone", g_lightcone, 0 },
    { -276, "magSetLightAttenuation", g_lightatt, 0 },
    { -282, "magSetLightColour", g_lightcol, 0 },
    { -288, "magClearColour", g_clearcol, 0 },
    { -294, "magClearDepth", g_cleardepth, 0 },
    { -300, "magScissor", g_scissor, 0 },
    { -306, "magDrawSprites", g_drawsprites, 0 },
    { -312, "magDrawSpritesUP", g_drawspritesup, 0 },
    { -318, "magUploadVertexPositions", g_uploadpos, 0 },
    { -324, "magUploadVertexNormals", g_uploadnrm, 0 },
    { -330, "magUploadVertexTexCoords2", g_uploaduv2, 0 },
    { -336, "magUploadVertexTexCoords3", g_uploaduv3, 0 },
    { -342, "magUploadVertexColours", g_uploadcol, 0 },
};

/* the state a program starts with (OpenLibrary of maggie.library: QRXOS3 programs only) */
void qrx_os3_maggie_reset(void)
{
    int i;
    for (i = 0; i < MAX_HANDLES; i++) {
        free(M.vbs[i].v);
        free(M.ibs[i].i);
        for (int k = 0; k < 6; k++)
            free(M.texs[i].lvl[k]);
    }
    memset(&M, 0, sizeof(M));
    ident(&M.world);
    ident(&M.view);
    ident(&M.persp);
    M.rgb = 0xFFFFFF;
    M.clear_depth = 0xFFFF;
    M.txtr = M.vb = M.ib = 0xFFFF;
    M.cur_col = 0xFFFF;
}

const qrx_mos_libdef_t qrx_mos_maggie_lib = {
    "maggie.library", 50, 1, 64, maggie_funcs, sizeof(maggie_funcs) / sizeof(maggie_funcs[0])
};
