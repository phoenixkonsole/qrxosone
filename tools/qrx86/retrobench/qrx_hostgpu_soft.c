/* QRX OS One - software version of the host GPU (include/qrx_hostgpu.h of the ARMithlon
 * engine) for headless test builds of qrx-win32 on any host: no EGL, no Metal, no window.
 *
 * It follows the conventions of linux/qrx_hostgpu_gl.c so that frames have the same layout:
 *  - clip space z runs 0..w (as in Metal and Direct3D), depth = z/w;
 *  - row 0 of the target is the top row, y = +1 is the top;
 *  - viewports count y from the top;
 *  - front faces are decided in (x, row) coordinates, which is what the GL version's y flip
 *    and inverted glFrontFace amount to.
 * Triangles are clipped against the near and far planes and w > 0; x and y are clipped by the
 * viewport rectangle. Colours, texture coordinates and the fog depth are interpolated
 * perspective-correctly. QRX_HG_CAPTURE=path and QRX_HG_CAPTURE_FRAME=n write that frame as a
 * PPM, as the GL and Metal versions do; QRX_HG_CAPTURE_EVERY=n also writes every n-th frame to
 * path with the frame number inserted before ".ppm".
 *
 * Triangles are set up (clipped, projected) at once but drawn later by QRX_HG_THREADS threads
 * (default: the number of CPUs, at most 16), each owning a band of rows and walking the queued
 * triangles in order, so every pixel sees them in the order they were sent. The queue is drawn
 * before a clear, a present, a frame read and any change to a texture. QRX_HG_THREADS=1 draws
 * at once, as before. */
#include "qrx_hg_gamma.h"
#include "qrx_hostgpu.h"
#include "qrx_d3dsh.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <unistd.h>

#define MAX_TEXTURES 16384u

typedef struct { uint8_t *px; unsigned w, h; bool linear, wrap_s, wrap_t; } STex;
static STex textures[MAX_TEXTURES];
static uint32_t next_texture = 1;
static uint8_t *color;        /* RGBA8, row 0 on top */
static float *depth;
static unsigned tw, th;
static uint64_t frames, triangles_drawn, pixels_drawn;
static uint64_t last_present_us;
static uint32_t target_tex;   /* the texture drawn into, 0: the screen */
bool qrx_hg_render_target(uint32_t id);

static uint64_t now_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u; }

void qrx_hg_state_default(QRXHGState *s)
{
    memset(s, 0, sizeof(*s));
    s->src = HG_BLEND_ONE; s->dst = HG_BLEND_ZERO; s->depth_func = HG_CMP_LESS; s->depth_write = true;
    s->alpha_func = HG_CMP_ALWAYS; s->color_write = true; s->front_ccw = true;
}

static void flush(void);
bool qrx_hg_open(unsigned width, unsigned height)
{
    if (!width || !height || width > 8192 || height > 8192) return false;
    if (target_tex) qrx_hg_render_target(0);
    if (width == tw && height == th && color) return true;
    flush();
    free(color); free(depth);
    color = malloc((size_t)width * height * 4);
    depth = malloc((size_t)width * height * sizeof(float));
    if (!color || !depth) { free(color); free(depth); color = NULL; depth = NULL; tw = th = 0; return false; }
    tw = width; th = height;
    for (size_t i = 0; i < (size_t)tw * th; i++) { color[i * 4] = color[i * 4 + 1] = color[i * 4 + 2] = 0; color[i * 4 + 3] = 255; depth[i] = 1.0f; }
    return true;
}

static uint8_t to8(float v) { if (!(v > 0.0f)) return 0; if (v >= 1.0f) return 255; return (uint8_t)(v * 255.0f + 0.5f); }


void qrx_hg_clear(bool c, bool d, float r, float g, float b, float a, float z)
{
    if (!tw) return;
    flush();
    uint8_t q[4] = { to8(r), to8(g), to8(b), to8(a) };
    pixels_drawn += (uint64_t)tw * th;
    for (size_t i = 0; i < (size_t)tw * th; i++) {
        if (c) memcpy(color + i * 4, q, 4);
        if (d) depth[i] = z;
    }
}
void qrx_hg_clear_rect(bool c, bool d, float r, float g, float b, float a, float z, int x, int y, int w, int h)
{
    int x1 = x + w, y1 = y + h;
    if (!tw) return;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 > (int)tw) x1 = (int)tw;
    if (y1 > (int)th) y1 = (int)th;
    if (x >= x1 || y >= y1) return;
    flush();
    uint8_t q[4] = { to8(r), to8(g), to8(b), to8(a) };
    pixels_drawn += (uint64_t)(x1 - x) * (uint64_t)(y1 - y);
    for (int yy = y; yy < y1; yy++)
        for (int xx = x; xx < x1; xx++) {
            size_t i = (size_t)yy * tw + (size_t)xx;
            if (c) memcpy(color + i * 4, q, 4);
            if (d) depth[i] = z;
        }
}

/* ---------------------------------------------------------------- texturing */
static float u8f[256];          /* k / 255 */
static void texel(const STex *t, int x, int y, float out[4])
{
    if (t->wrap_s) { if (!(t->w & (t->w - 1))) x &= (int)t->w - 1; else { x %= (int)t->w; if (x < 0) x += (int)t->w; } }
    else x = x < 0 ? 0 : x >= (int)t->w ? (int)t->w - 1 : x;
    if (t->wrap_t) { if (!(t->h & (t->h - 1))) y &= (int)t->h - 1; else { y %= (int)t->h; if (y < 0) y += (int)t->h; } }
    else y = y < 0 ? 0 : y >= (int)t->h ? (int)t->h - 1 : y;
    const uint8_t *p = t->px + ((size_t)y * t->w + (size_t)x) * 4;
    out[0] = u8f[p[0]]; out[1] = u8f[p[1]]; out[2] = u8f[p[2]]; out[3] = u8f[p[3]];
}
static void sample(const STex *t, float u, float v, float out[4])
{
    if (!t->linear) {
        texel(t, (int)floorf(u * (float)t->w), (int)floorf(v * (float)t->h), out);
        return;
    }
    float x = u * (float)t->w - 0.5f, y = v * (float)t->h - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - (float)x0, fy = y - (float)y0, a[4], b[4], c[4], d[4];
    texel(t, x0, y0, a); texel(t, x0 + 1, y0, b); texel(t, x0, y0 + 1, c); texel(t, x0 + 1, y0 + 1, d);
    for (int i = 0; i < 4; i++) out[i] = (a[i] * (1 - fx) + b[i] * fx) * (1 - fy) + (c[i] * (1 - fx) + d[i] * fx) * fy;
}

/* ---------------------------------------------------------------- per pixel */
static bool cmp(uint8_t f, float a, float b)
{
    switch (f & 7u) {
    case HG_CMP_NEVER: return false;
    case HG_CMP_LESS: return a < b;
    case HG_CMP_EQUAL: return a == b;
    case HG_CMP_LEQUAL: return a <= b;
    case HG_CMP_GREATER: return a > b;
    case HG_CMP_NOTEQUAL: return a != b;
    case HG_CMP_GEQUAL: return a >= b;
    default: return true;
    }
}
static void factor(uint8_t f, const float s[4], const float d[4], float out[4])
{
    for (int i = 0; i < 4; i++) {
        switch (f) {
        case HG_BLEND_ZERO: out[i] = 0; break;
        case HG_BLEND_ONE: out[i] = 1; break;
        case HG_BLEND_SRC_COLOR: out[i] = s[i]; break;
        case HG_BLEND_INV_SRC_COLOR: out[i] = 1 - s[i]; break;
        case HG_BLEND_SRC_ALPHA: out[i] = s[3]; break;
        case HG_BLEND_INV_SRC_ALPHA: out[i] = 1 - s[3]; break;
        case HG_BLEND_DST_ALPHA: out[i] = d[3]; break;
        case HG_BLEND_INV_DST_ALPHA: out[i] = 1 - d[3]; break;
        case HG_BLEND_DST_COLOR: out[i] = d[i]; break;
        default: out[i] = 1 - d[i]; break;
        }
    }
}

/* ---------------------------------------------------------------- triangles */
typedef struct { float x, y, z, w, u, v, r, g, b, a; } CV;   /* clip-space vertex */
static CV lerp(const CV *p, const CV *q, float t)
{
    CV o;
    const float *a = &p->x, *b = &q->x;
    float *c = &o.x;
    for (int i = 0; i < 10; i++) c[i] = a[i] + (b[i] - a[i]) * t;
    return o;
}
/* Sutherland-Hodgman against d(v) >= 0 */
static int clip(CV *in, int n, CV *out, int plane)
{
    int m = 0;
    for (int i = 0; i < n; i++) {
        const CV *p = &in[i], *q = &in[(i + 1) % n];
        /* the far plane with a little slack: a vertex on it (z = w, as 2D layers are drawn)
           must not be lost to rounding in the matrix product */
        float dp = plane == 0 ? p->z : plane == 1 ? p->w * (1.0f + 1e-5f) - p->z : p->w - 1e-6f;
        float dq = plane == 0 ? q->z : plane == 1 ? q->w * (1.0f + 1e-5f) - q->z : q->w - 1e-6f;
        if (dp >= 0) out[m++] = *p;
        if ((dp >= 0) != (dq >= 0)) out[m++] = lerp(p, q, dp / (dp - dq));
    }
    return m;
}

typedef struct { float sx, sy, sz, iw, uw, vw, rw, gw, bw, aw, ww; } SV;  /* screen vertex, attributes / w */

static void raster(const QRXHGState *s, const SV *A, const SV *B, const SV *C, const STex *tex,
                   int vx0, int vy0, int vx1, int vy1)
{
    float area = (B->sx - A->sx) * (C->sy - A->sy) - (C->sx - A->sx) * (B->sy - A->sy);
    if (area == 0.0f || !isfinite(area)) return;
    /* (x, row) coordinates: row grows downwards, so a positive area here is clockwise on
       screen, which is counter-clockwise in GL's bottom-up window coordinates. */
    bool ccw = area > 0.0f;
    bool front = s->front_ccw ? !ccw : ccw;
    if (s->cull == HG_CULL_FRONT && front) return;
    if (s->cull == HG_CULL_BACK && !front) return;
    float minx = fminf(A->sx, fminf(B->sx, C->sx)), maxx = fmaxf(A->sx, fmaxf(B->sx, C->sx));
    float miny = fminf(A->sy, fminf(B->sy, C->sy)), maxy = fmaxf(A->sy, fmaxf(B->sy, C->sy));
    int x0 = (int)floorf(minx), x1 = (int)ceilf(maxx), y0 = (int)floorf(miny), y1 = (int)ceilf(maxy);
    if (x0 < vx0) x0 = vx0;
    if (y0 < vy0) y0 = vy0;
    if (x1 > vx1) x1 = vx1;
    if (y1 > vy1) y1 = vy1;
    if (x0 >= x1 || y0 >= y1) return;
    float inv = 1.0f / area;
    bool dtest_on = true;
    uint8_t dfunc = s->depth_test ? s->depth_func : HG_CMP_ALWAYS;
    bool dwrite = s->depth_test && s->depth_write;
    uint8_t afunc = s->alpha_test ? s->alpha_func : HG_CMP_ALWAYS;
    (void)dtest_on;
    {   /* counted once, by the band that holds the top row: the triangle and its pixels (its
           area, at most the bounding box inside the target) for qrx_hg_pixels() */
        int fy = (int)floorf(miny); if (fy < 0) fy = 0;
        if (fy >= 0 && (fy >= vy0 && fy < vy1)) {
            float pa = fabsf(area) * 0.5f, bb = (fminf(maxx, (float)tw) - fmaxf(minx, 0.0f)) * (fminf(maxy, (float)th) - fmaxf(miny, 0.0f));
            if (!(bb > 0.0f)) bb = 0.0f;
            if (pa > bb) pa = bb;
            __atomic_fetch_add(&triangles_drawn, 1, __ATOMIC_RELAXED);
            __atomic_fetch_add(&pixels_drawn, (uint64_t)pa, __ATOMIC_RELAXED);
        }
    }
    /* w0 and w1 are linear in x: step them along the row, and only walk the part of the row
       where all three can be inside (the rest of the bounding box is skipped). */
    const float d0 = (B->sy - C->sy) * inv, d1 = (C->sy - A->sy) * inv, d2 = -d0 - d1;
    const float eps = -1e-7f;
    for (int y = y0; y < y1; y++) {
        float py = (float)y + 0.5f, px0 = (float)x0 + 0.5f;
        float e0 = ((B->sx - px0) * (C->sy - py) - (C->sx - px0) * (B->sy - py)) * inv;
        float e1 = ((C->sx - px0) * (A->sy - py) - (A->sx - px0) * (C->sy - py)) * inv;
        float e2 = 1.0f - e0 - e1;
        /* k range with e + d*k >= eps for each edge (one pixel of slack against rounding) */
        float lo = 0.0f, hi = (float)(x1 - x0 - 1);
        const float ev[3] = { e0, e1, e2 }, dv[3] = { d0, d1, d2 };
        for (int k = 0; k < 3; k++) {
            if (dv[k] > 0.0f) { float m = (eps - ev[k]) / dv[k] - 1.0f; if (m > lo) lo = m; }
            else if (dv[k] < 0.0f) { float m = (eps - ev[k]) / dv[k] + 1.0f; if (m < hi) hi = m; }
            else if (ev[k] < eps) { lo = 1.0f; hi = 0.0f; }
        }
        if (!(lo <= hi)) continue;
        int xa = x0 + (int)ceilf(lo), xb = x0 + (int)floorf(hi) + 1;
        if (xa < x0) xa = x0;
        if (xb > x1) xb = x1;
        for (int x = xa; x < xb; x++) {
            float k = (float)(x - x0);
            float w0 = e0 + d0 * k, w1 = e1 + d1 * k;
            float w2 = 1.0f - w0 - w1;
            if (w0 < eps || w1 < eps || w2 < eps) continue;
            size_t i = (size_t)y * tw + (size_t)x;
            float z = w0 * A->sz + w1 * B->sz + w2 * C->sz;
            if (!cmp(dfunc, z, depth[i])) continue;
            float q = w0 * A->iw + w1 * B->iw + w2 * C->iw;
            if (!(q > 0)) continue;
            float rq = 1.0f / q;
            float c[4] = { (w0 * A->rw + w1 * B->rw + w2 * C->rw) * rq, (w0 * A->gw + w1 * B->gw + w2 * C->gw) * rq,
                           (w0 * A->bw + w1 * B->bw + w2 * C->bw) * rq, (w0 * A->aw + w1 * B->aw + w2 * C->aw) * rq };
            if (tex) {
                float t[4];
                sample(tex, (w0 * A->uw + w1 * B->uw + w2 * C->uw) * rq, (w0 * A->vw + w1 * B->vw + w2 * C->vw) * rq, t);
                if (s->env == HG_ENV_REPLACE) memcpy(c, t, sizeof(c));
                else if (s->env == HG_ENV_DECAL) { for (int k = 0; k < 3; k++) c[k] = c[k] * (1 - t[3]) + t[k] * t[3]; }
                else for (int k = 0; k < 4; k++) c[k] *= t[k];
            }
            if (!cmp(afunc, c[3], s->alpha_ref)) continue;
            if (s->fog) {
                float vd = (w0 * A->ww + w1 * B->ww + w2 * C->ww) * rq;
                float den = s->fog_end - s->fog_start;
                float f = den != 0 ? (s->fog_end - vd) / den : 1.0f;
                f = f < 0 ? 0 : f > 1 ? 1 : f;
                for (int k = 0; k < 3; k++) c[k] = s->fog_rgb[k] * (1 - f) + c[k] * f;
            }
            if (dwrite) depth[i] = z;
            if (!s->color_write) continue;
            uint8_t *p = color + i * 4;
            for (int k = 0; k < 4; k++) c[k] = c[k] < 0 ? 0 : c[k] > 1 ? 1 : c[k];
            if (s->blend) {
                float d[4] = { u8f[p[0]], u8f[p[1]], u8f[p[2]], u8f[p[3]] }, fs[4], fd[4];
                factor(s->src, c, d, fs);
                factor(s->dst, c, d, fd);
                for (int k = 0; k < 4; k++) c[k] = c[k] * fs[k] + d[k] * fd[k];
            }
            p[0] = to8(c[0]); p[1] = to8(c[1]); p[2] = to8(c[2]); p[3] = to8(c[3]);
        }
    }
}

/* ---------------------------------------------------------------- the queue and its threads */
typedef struct PState PState;
struct PState { QRXHGProgState ps; STex tex[16]; const QShader *sh; const QShFast *fast; float cf[256][4]; unsigned nvary; PState *next; };
typedef struct { QRXHGState s; STex tex; bool has_tex; int cx0, cy0, cx1, cy1; PState *prog; } QState;
typedef struct { SV v[3]; uint32_t st; int32_t pv; } QTri;   /* pv: the first float of its programmable vertices, -1 none */
static float *qpv; static size_t nqpv, capqpv;
static void raster_prog(const QState *q, const float *A, const float *B, const float *C, int vx0, int vy0, int vx1, int vy1);
static QState *qstates; static size_t nqstates, capqstates;
static QTri *qtris; static size_t nqtris, capqtris;
static int nthreads = -1;
static pthread_mutex_t qm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t qgo = PTHREAD_COND_INITIALIZER, qdone = PTHREAD_COND_INITIALIZER;
static unsigned qgen, qleft;
#define QUEUE_MAX 65536u

static void draw_band(int band)
{
    int b0 = (int)((uint64_t)th * (unsigned)band / (unsigned)nthreads), b1 = (int)((uint64_t)th * (unsigned)(band + 1) / (unsigned)nthreads);
    for (size_t i = 0; i < nqtris; i++) {
        const QTri *t = &qtris[i];
        const QState *q = &qstates[t->st];
        int y0 = q->cy0 > b0 ? q->cy0 : b0, y1 = q->cy1 < b1 ? q->cy1 : b1;
        if (y0 >= y1) continue;
        if (t->pv >= 0) {
            unsigned vs = 4u + 4u * q->prog->nvary;
            raster_prog(q, qpv + t->pv, qpv + t->pv + vs, qpv + t->pv + 2 * vs, q->cx0, y0, q->cx1, y1);
        } else raster(&q->s, &t->v[0], &t->v[1], &t->v[2], q->has_tex ? &q->tex : NULL, q->cx0, y0, q->cx1, y1);
    }
}
static void *worker(void *arg)
{
    int band = (int)(intptr_t)arg;
    unsigned seen = 0;
    for (;;) {
        pthread_mutex_lock(&qm);
        while (qgen == seen) pthread_cond_wait(&qgo, &qm);
        seen = qgen;
        pthread_mutex_unlock(&qm);
        draw_band(band);
        pthread_mutex_lock(&qm);
        if (--qleft == 0) pthread_cond_signal(&qdone);
        pthread_mutex_unlock(&qm);
    }
    return NULL;
}
static void threads_init(void)
{
    if (nthreads >= 0) return;
    const char *e = getenv("QRX_HG_THREADS");
    long n = e ? atol(e) : sysconf(_SC_NPROCESSORS_ONLN);
    if (n < 1) n = 1;
    if (n > 16) n = 16;
    nthreads = (int)n;
    for (int k = 1; k < nthreads; k++) {
        pthread_t t;
        if (pthread_create(&t, NULL, worker, (void *)(intptr_t)k)) { nthreads = k; break; }
        pthread_detach(t);
    }
}
static void pstates_release(void);
static void flush(void)
{
    if (!nqtris) { nqstates = 0; nqpv = 0; pstates_release(); return; }
    if (nthreads > 1) {
        pthread_mutex_lock(&qm);
        qleft = (unsigned)nthreads - 1u;
        qgen++;
        pthread_cond_broadcast(&qgo);
        pthread_mutex_unlock(&qm);
        draw_band(0);
        pthread_mutex_lock(&qm);
        while (qleft) pthread_cond_wait(&qdone, &qm);
        pthread_mutex_unlock(&qm);
    } else draw_band(0);
    nqtris = 0; nqstates = 0; nqpv = 0;
    pstates_release();
}

void qrx_hg_triangles(const QRXHGState *s, const QRXHGVertex *v, unsigned count)
{
    if (!tw || !count) return;
    threads_init();
    if (!u8f[255]) for (int k = 0; k < 256; k++) u8f[k] = (float)k / 255.0f;
    int vx0 = 0, vy0 = 0, vw = (int)tw, vh = (int)th;
    if (s->vw > 0 && s->vh > 0) { vx0 = s->vx; vy0 = s->vy; vw = s->vw; vh = s->vh; }
    int cx0 = vx0 < 0 ? 0 : vx0, cy0 = vy0 < 0 ? 0 : vy0;
    int cx1 = vx0 + vw > (int)tw ? (int)tw : vx0 + vw, cy1 = vy0 + vh > (int)th ? (int)th : vy0 + vh;
    const STex *tex = NULL;
    if (s->texture && s->texture < MAX_TEXTURES && textures[s->texture].px) tex = &textures[s->texture];
    uint32_t st = 0;
    bool have_st = false;
    for (unsigned t = 0; t + 3 <= count; t += 3) {
        CV a[9], b[9];
        int n = 3;
        for (int k = 0; k < 3; k++) memcpy(&a[k], &v[t + k], sizeof(CV));
        n = clip(a, n, b, 2); if (n < 3) continue;
        n = clip(b, n, a, 0); if (n < 3) continue;
        n = clip(a, n, b, 1); if (n < 3) continue;
        SV sv[9];
        for (int k = 0; k < n; k++) {
            float iw = 1.0f / b[k].w;
            sv[k].sx = (float)vx0 + (b[k].x * iw + 1.0f) * 0.5f * (float)vw;
            sv[k].sy = (float)vy0 + (1.0f - b[k].y * iw) * 0.5f * (float)vh;
            sv[k].sz = fminf(b[k].z * iw, 1.0f);           /* the slack above stays on the far plane */
            sv[k].iw = iw;
            sv[k].uw = b[k].u * iw; sv[k].vw = b[k].v * iw;
            sv[k].rw = b[k].r * iw; sv[k].gw = b[k].g * iw; sv[k].bw = b[k].b * iw; sv[k].aw = b[k].a * iw;
            sv[k].ww = 1.0f;                        /* w * (1/w): the fog depth, interpolated like GL's varying */
        }
        if (nthreads <= 1) {
            for (int k = 1; k + 1 < n; k++) raster(s, &sv[0], &sv[k], &sv[k + 1], tex, cx0, cy0, cx1, cy1);
            continue;
        }
        for (int k = 1; k + 1 < n; k++) {
            if (nqtris >= QUEUE_MAX) { flush(); have_st = false; }
            if (!have_st) {
                if (nqstates == capqstates) {
                    size_t c = capqstates ? capqstates * 2 : 256;
                    QState *p = realloc(qstates, c * sizeof *p);
                    if (!p) return;
                    qstates = p; capqstates = c;
                }
                QState *q = &qstates[nqstates];
                q->s = *s; q->has_tex = tex != NULL; if (tex) q->tex = *tex; q->prog = NULL;
                q->cx0 = cx0; q->cy0 = cy0; q->cx1 = cx1; q->cy1 = cy1;
                st = (uint32_t)nqstates++; have_st = true;
            }
            if (nqtris == capqtris) {
                size_t c = capqtris ? capqtris * 2 : 4096;
                QTri *p = realloc(qtris, c * sizeof *p);
                if (!p) return;
                qtris = p; capqtris = c;
            }
            QTri *q = &qtris[nqtris++];
            q->v[0] = sv[0]; q->v[1] = sv[k]; q->v[2] = sv[k + 1]; q->st = st; q->pv = -1;
        }
    }
}

/* ---------------------------------------------------------------- frames */
static uint8_t *screen_color;
static unsigned screen_w, screen_h;
static void write_ppm(const char *path)
{
    FILE *o = fopen(path, "wb");
    if (!o) return;
    const uint8_t *col = target_tex ? screen_color : color;          /* the screen, not a texture drawn into */
    unsigned w = target_tex ? screen_w : tw, h = target_tex ? screen_h : th;
    fprintf(o, "P6\n%u %u\n255\n", w, h);
    {
        const uint8_t *l = qrx_hg_gamma_lut();
        for (size_t i = 0; i < (size_t)w * h; i++) {
            uint8_t p3[3] = { col[i * 4], col[i * 4 + 1], col[i * 4 + 2] };
            if (l) { p3[0] = l[p3[0]]; p3[1] = l[p3[1]]; p3[2] = l[p3[2]]; }
            fwrite(p3, 1, 3, o);
        }
    }
    fclose(o);
    fprintf(stderr, "[HG] captured frame %llu, %ux%u -> %s\n", (unsigned long long)frames, w, h, path);
}
static void capture_frame(void)
{
    static int want = -2, every = 0;
    const char *path = getenv("QRX_HG_CAPTURE");
    if (want == -2) {
        const char *f = getenv("QRX_HG_CAPTURE_FRAME"), *e = getenv("QRX_HG_CAPTURE_EVERY");
        want = path ? (f ? atoi(f) : 1) : -1;
        every = path && e ? atoi(e) : 0;
    }
    if (!path) return;
    if (want >= 0 && frames == (uint64_t)want) write_ppm(path);
    if (every > 0 && frames % (uint64_t)every == 0) {
        char p[1024];
        size_t L = strlen(path);
        if (L > 4 && !strcmp(path + L - 4, ".ppm")) snprintf(p, sizeof p, "%.*s-%06llu.ppm", (int)(L - 4), path, (unsigned long long)frames);
        else snprintf(p, sizeof p, "%s-%06llu", path, (unsigned long long)frames);
        write_ppm(p);
    }
}
void qrx_hg_present(void)
{
    if (!tw) return;
    flush();
    frames++;
    last_present_us = now_us();
    capture_frame();
}
uint64_t qrx_hg_frames(void) { return frames; }
uint64_t qrx_hg_pixels(void) { return pixels_drawn; }
bool qrx_hg_read_target(void *rgba, unsigned *w, unsigned *h)
{
    if (!color) return false;
    if (rgba) flush();
    *w = tw; *h = th;
    if (rgba) memcpy(rgba, color, (size_t)tw * th * 4);
    return true;
}
uint64_t qrx_hg_soft_triangles(void) { return triangles_drawn; }
void qrx_hg_set_layer(void *l) { (void)l; }
void qrx_hg_release(void) {}
bool qrx_hg_active(void) { uint64_t t = last_present_us; return t && now_us() - t < 500000u; }
bool qrx_hg_read_frame(void *rgba, unsigned *w, unsigned *h)
{
    const uint8_t *col = target_tex ? screen_color : color;
    if (!col) return false;
    if (rgba) flush();
    *w = target_tex ? screen_w : tw; *h = target_tex ? screen_h : th;
    if (rgba) { memcpy(rgba, col, (size_t)*w * *h * 4); qrx_hg_gamma_apply(rgba, (size_t)*w * *h); }
    return true;
}

/* ---------------------------------------------------------------- render to texture
 * The target becomes the texture's own pixels (same RGBA layout, row 0 on top) with a depth
 * buffer of its own; 0 goes back to the screen. Direct3D's SetRenderTarget no longer copies the
 * whole screen aside and back for every shadow or reflection map. */
static float *screen_depth;
static float *rt_depth;
static size_t rt_depth_n;
bool qrx_hg_render_target(uint32_t id)
{
    if (id && (id >= MAX_TEXTURES || !textures[id].px)) return false;
    if (id == target_tex) return true;
    flush();
    if (!target_tex) { screen_color = color; screen_depth = depth; screen_w = tw; screen_h = th; }
    if (!id) {
        color = screen_color; depth = screen_depth; tw = screen_w; th = screen_h;
        target_tex = 0;
        return true;
    }
    {
        STex *t = &textures[id];
        size_t n = (size_t)t->w * t->h;
        if (n > rt_depth_n) {
            float *d = realloc(rt_depth, n * sizeof(float));
            if (!d) return false;
            rt_depth = d; rt_depth_n = n;
        }
        for (size_t i = 0; i < n; i++) rt_depth[i] = 1.0f;
        color = t->px; depth = rt_depth; tw = t->w; th = t->h;
        target_tex = id;
    }
    return true;
}

/* ---------------------------------------------------------------- textures */
uint32_t qrx_hg_texture(uint32_t id, unsigned w, unsigned h, const void *rgba, bool linear, bool wrap_s, bool wrap_t)
{
    if (!id) {
        if (next_texture < MAX_TEXTURES) id = next_texture++;
        else { for (id = 1; id < MAX_TEXTURES && textures[id].px; id++) ; if (id >= MAX_TEXTURES) return 0; }   /* a freed one */
    }
    if (id >= MAX_TEXTURES || !w || !h || w > 8192 || h > 8192) return 0;
    flush();
    STex *t = &textures[id];
    uint8_t *px = malloc((size_t)w * h * 4);
    if (!px) return 0;
    if (rgba) memcpy(px, rgba, (size_t)w * h * 4); else memset(px, 0, (size_t)w * h * 4);
    if (id == target_tex) qrx_hg_render_target(0);                  /* replaced under the target */
    free(t->px);
    t->px = px; t->w = w; t->h = h; t->linear = linear; t->wrap_s = wrap_s; t->wrap_t = wrap_t;
    return id;
}
void qrx_hg_texture_sub(uint32_t id, unsigned x, unsigned y, unsigned w, unsigned h, const void *rgba)
{
    if (id >= MAX_TEXTURES || !textures[id].px || !w || !h) return;
    flush();
    STex *t = &textures[id];
    const uint8_t *s = rgba;
    for (unsigned r = 0; r < h && y + r < t->h; r++) {
        unsigned n = x + w > t->w ? (x < t->w ? t->w - x : 0) : w;
        memcpy(t->px + ((size_t)(y + r) * t->w + x) * 4, s + (size_t)r * w * 4, (size_t)n * 4);
    }
}
void qrx_hg_texture_sampler(uint32_t id, bool linear, bool wrap_s, bool wrap_t)
{
    if (id >= MAX_TEXTURES || !textures[id].px) return;
    textures[id].linear = linear; textures[id].wrap_s = wrap_s; textures[id].wrap_t = wrap_t;
}
void qrx_hg_texture_free(uint32_t id)
{
    if (id >= MAX_TEXTURES || !textures[id].px) return;
    if (id == target_tex) qrx_hg_render_target(0);
    flush();
    free(textures[id].px);
    memset(&textures[id], 0, sizeof textures[id]);
}

/* ---------------------------------------------------------------- programmable pixels
 * Pixel programs (include/qrx_d3dsh.h) run per pixel: straight-line ones in their compiled form
 * (qsh_fast_run), the rest by the interpreter. Vertices carry the
 * program's inputs, interpolated perspective-correctly; derivatives are 0 and textures have no
 * mip levels, so texldb/texldl/texldd sample the base level. */
#define MAX_PROGRAMS 4096u
static QShader *programs[MAX_PROGRAMS];
static QShFast fastprog[MAX_PROGRAMS];      /* .f NULL: run by the interpreter */
static PState *pfree, *pused;
static void pstates_release(void)
{
    while (pused) { PState *p = pused; pused = p->next; p->next = pfree; pfree = p; }
}
uint32_t qrx_hg_program(const uint32_t *tokens, unsigned count)
{
    uint32_t id;
    for (id = 1; id < MAX_PROGRAMS && programs[id]; id++) ;
    if (id >= MAX_PROGRAMS) return 0;
    QShader *s = malloc(sizeof *s);
    if (!s) return 0;
    if (!qsh_parse(s, tokens, count) || !s->ps) {
        fprintf(stderr, "[HG] pixel program not taken: %s\n", s->err[0] ? s->err : "not a pixel program");
        qsh_free(s); free(s); return 0;
    }
    programs[id] = s;
    qsh_fast_compile(s, &fastprog[id]);
    return id;
}
void qrx_hg_program_free(uint32_t id)
{
    if (id >= MAX_PROGRAMS || !programs[id]) return;
    flush();
    qsh_free(programs[id]); free(programs[id]); programs[id] = NULL;
    qsh_fast_free(&fastprog[id]);
}
static void prog_sample(void *user, unsigned smp, const float co[4], int mode, float lod, float out[4])
{
    const PState *p = user;
    (void)mode; (void)lod;
    if (smp >= 16 || !p->tex[smp].px) { out[0] = out[1] = out[2] = 0; out[3] = 1; return; }
    sample(&p->tex[smp], co[0], co[1], out);
}
static void raster_prog(const QState *q, const float *A, const float *B, const float *C, int vx0, int vy0, int vx1, int vy1)
{
    const QRXHGState *s = &q->s;
    const PState *P = q->prog;
    const QShader *sh = P->sh;
    unsigned nv = P->nvary;
    float area = (B[0] - A[0]) * (C[1] - A[1]) - (C[0] - A[0]) * (B[1] - A[1]);
    if (area == 0.0f || !isfinite(area)) return;
    bool ccw = area > 0.0f;
    bool front = s->front_ccw ? !ccw : ccw;
    if (s->cull == HG_CULL_FRONT && front) return;
    if (s->cull == HG_CULL_BACK && !front) return;
    float minx = fminf(A[0], fminf(B[0], C[0])), maxx = fmaxf(A[0], fmaxf(B[0], C[0]));
    float miny = fminf(A[1], fminf(B[1], C[1])), maxy = fmaxf(A[1], fmaxf(B[1], C[1]));
    int x0 = (int)floorf(minx), x1 = (int)ceilf(maxx), y0 = (int)floorf(miny), y1 = (int)ceilf(maxy);
    if (x0 < vx0) x0 = vx0;
    if (y0 < vy0) y0 = vy0;
    if (x1 > vx1) x1 = vx1;
    if (y1 > vy1) y1 = vy1;
    if (x0 >= x1 || y0 >= y1) return;
    float inv = 1.0f / area;
    uint8_t dfunc = s->depth_test ? s->depth_func : HG_CMP_ALWAYS;
    bool dwrite = s->depth_test && s->depth_write;
    uint8_t afunc = s->alpha_test ? s->alpha_func : HG_CMP_ALWAYS;
    {
        int fy = (int)floorf(miny); if (fy < 0) fy = 0;
        if (fy >= vy0 && fy < vy1) {
            float pa = fabsf(area) * 0.5f;
            __atomic_fetch_add(&triangles_drawn, 1, __ATOMIC_RELAXED);
            __atomic_fetch_add(&pixels_drawn, (uint64_t)pa, __ATOMIC_RELAXED);
        }
    }
    QShCtx x;
    memset(&x, 0, sizeof x);
    x.c = (const float (*)[4])P->ps.c; x.nc = 224; x.ci = (const int32_t (*)[4])P->ps.ci; x.cb = P->ps.cb;
    x.sample = prog_sample; x.user = (void *)P;
    x.vface = front ? 1.f : -1.f;
    const float d0 = (B[1] - C[1]) * inv, d1 = (C[1] - A[1]) * inv, d2 = -d0 - d1;
    const float eps = -1e-7f;
    const QShFast *F = P->fast;
    float R[QF_NREG][4];
    if (F) { memset(R, 0, sizeof R); R[QF_VFACE][0] = R[QF_VFACE][1] = R[QF_VFACE][2] = R[QF_VFACE][3] = x.vface; }
    for (int y = y0; y < y1; y++) {
        float py = (float)y + 0.5f, px0 = (float)x0 + 0.5f;
        float e0 = ((B[0] - px0) * (C[1] - py) - (C[0] - px0) * (B[1] - py)) * inv;
        float e1 = ((C[0] - px0) * (A[1] - py) - (A[0] - px0) * (C[1] - py)) * inv;
        float e2 = 1.0f - e0 - e1;
        float lo = 0.0f, hi = (float)(x1 - x0 - 1);
        const float ev[3] = { e0, e1, e2 }, dv[3] = { d0, d1, d2 };
        for (int k = 0; k < 3; k++) {
            if (dv[k] > 0.0f) { float m = (eps - ev[k]) / dv[k] - 1.0f; if (m > lo) lo = m; }
            else if (dv[k] < 0.0f) { float m = (eps - ev[k]) / dv[k] + 1.0f; if (m < hi) hi = m; }
            else if (ev[k] < eps) { lo = 1.0f; hi = 0.0f; }
        }
        if (!(lo <= hi)) continue;
        int xa = x0 + (int)ceilf(lo), xb = x0 + (int)floorf(hi) + 1;
        if (xa < x0) xa = x0;
        if (xb > x1) xb = x1;
        for (int xx = xa; xx < xb; xx++) {
            float k = (float)(xx - x0);
            float w0 = e0 + d0 * k, w1 = e1 + d1 * k;
            float w2 = 1.0f - w0 - w1;
            if (w0 < eps || w1 < eps || w2 < eps) continue;
            size_t i = (size_t)y * tw + (size_t)xx;
            float z = w0 * A[2] + w1 * B[2] + w2 * C[2];
            if (!sh->depth_out && !cmp(dfunc, z, depth[i])) continue;
            float qq = w0 * A[3] + w1 * B[3] + w2 * C[3];
            if (!(qq > 0)) continue;
            float rq = 1.0f / qq;
            float cc[4];
            if (F) {
                for (unsigned j = 0; j < nv; j++)
                    for (int c = 0; c < 4; c++) R[QF_IN + j][c] = (w0 * A[4 + j * 4 + c] + w1 * B[4 + j * 4 + c] + w2 * C[4 + j * 4 + c]) * rq;
                R[QF_VPOS][0] = (float)xx; R[QF_VPOS][1] = (float)y;
                R[QF_OC][0] = R[QF_OC][1] = R[QF_OC][2] = 0; R[QF_OC][3] = 1;
                R[QF_DEPTH][0] = z;
                if (!qsh_fast_run(F, R, (const float (*)[4])P->cf, prog_sample, (void *)P)) continue;
                if (sh->depth_out) { z = R[QF_DEPTH][0]; if (!cmp(dfunc, z, depth[i])) continue; }
                memcpy(cc, R[QF_OC], 16);
            } else {
                for (unsigned j = 0; j < nv; j++)
                    for (int c = 0; c < 4; c++) x.in[j][c] = (w0 * A[4 + j * 4 + c] + w1 * B[4 + j * 4 + c] + w2 * C[4 + j * 4 + c]) * rq;
                x.vpos[0] = (float)xx; x.vpos[1] = (float)y;
                x.oc[0][0] = x.oc[0][1] = x.oc[0][2] = 0; x.oc[0][3] = 1;
                x.odepth = z;
                qsh_run(sh, &x);
                if (x.discard) continue;
                if (sh->depth_out) { z = x.odepth; if (!cmp(dfunc, z, depth[i])) continue; }
                memcpy(cc, x.oc[0], 16);
            }
            for (int c = 0; c < 4; c++) cc[c] = cc[c] < 0 ? 0 : cc[c] > 1 ? 1 : cc[c] != cc[c] ? 0 : cc[c];
            if (!cmp(afunc, cc[3], s->alpha_ref)) continue;
            if (dwrite) depth[i] = z;
            if (!s->color_write) continue;
            uint8_t *p = color + i * 4;
            if (s->blend) {
                float dd[4] = { u8f[p[0]], u8f[p[1]], u8f[p[2]], u8f[p[3]] }, fs[4], fd[4];
                factor(s->src, cc, dd, fs);
                factor(s->dst, cc, dd, fd);
                for (int c = 0; c < 4; c++) cc[c] = cc[c] * fs[c] + dd[c] * fd[c];
            }
            p[0] = to8(cc[0]); p[1] = to8(cc[1]); p[2] = to8(cc[2]); p[3] = to8(cc[3]);
        }
    }
}
/* Sutherland-Hodgman for vertices of nf floats */
static int clip_n(const float *in, int n, float *out, int plane, unsigned nf)
{
    int m = 0;
    for (int i = 0; i < n; i++) {
        const float *p = in + (size_t)i * nf, *q = in + (size_t)((i + 1) % n) * nf;
        float dp = plane == 0 ? p[2] : plane == 1 ? p[3] * (1.0f + 1e-5f) - p[2] : p[3] - 1e-6f;
        float dq = plane == 0 ? q[2] : plane == 1 ? q[3] * (1.0f + 1e-5f) - q[2] : q[3] - 1e-6f;
        if (dp >= 0) { memcpy(out + (size_t)m * nf, p, nf * 4); m++; }
        if ((dp >= 0) != (dq >= 0)) {
            float t = dp / (dp - dq);
            float *o = out + (size_t)m * nf;
            for (unsigned k = 0; k < nf; k++) o[k] = p[k] + (q[k] - p[k]) * t;
            m++;
        }
    }
    return m;
}
static void pstate_fill(PState *P, const QRXHGProgState *s, unsigned nv)
{
    P->ps = *s; P->sh = programs[s->program]; P->nvary = nv;
    P->fast = fastprog[s->program].f ? &fastprog[s->program] : NULL;
    if (P->fast) qsh_fast_consts(P->sh, (const float (*)[4])s->c, 224, P->cf);
    for (int k = 0; k < 16; k++) {
        uint32_t id = s->tex[k];
        if (id && id < MAX_TEXTURES && textures[id].px) {
            P->tex[k] = textures[id];
            P->tex[k].linear = (s->samp[k] & HG_SAMP_LINEAR) != 0;
            P->tex[k].wrap_s = (s->samp[k] & (HG_SAMP_WRAP_S | HG_SAMP_MIRROR_S)) != 0;
            P->tex[k].wrap_t = (s->samp[k] & (HG_SAMP_WRAP_T | HG_SAMP_MIRROR_T)) != 0;
        } else memset(&P->tex[k], 0, sizeof P->tex[k]);
    }
}
void qrx_hg_triangles_prog(const QRXHGProgState *s, const float *v, unsigned count)
{
    if (!tw || !count || s->program >= MAX_PROGRAMS || !programs[s->program]) return;
    threads_init();
    if (!u8f[255]) for (int k = 0; k < 256; k++) u8f[k] = (float)k / 255.0f;
    unsigned nv = s->nvary > QSH_MAXIO ? QSH_MAXIO : s->nvary, nf = 4 + 4 * nv;
    int vx0 = 0, vy0 = 0, vw = (int)tw, vh = (int)th;
    if (s->s.vw > 0 && s->s.vh > 0) { vx0 = s->s.vx; vy0 = s->s.vy; vw = s->s.vw; vh = s->s.vh; }
    int cx0 = vx0 < 0 ? 0 : vx0, cy0 = vy0 < 0 ? 0 : vy0;
    int cx1 = vx0 + vw > (int)tw ? (int)tw : vx0 + vw, cy1 = vy0 + vh > (int)th ? (int)th : vy0 + vh;
    /* the state, kept until the queue is drawn */
    PState *P = pfree;
    if (P) pfree = P->next; else if (!(P = malloc(sizeof *P))) return;
    P->next = pused; pused = P;
    pstate_fill(P, s, nv);
    QState qs;
    memset(&qs, 0, sizeof qs);
    qs.s = s->s; qs.prog = P; qs.cx0 = cx0; qs.cy0 = cy0; qs.cx1 = cx1; qs.cy1 = cy1;
    uint32_t st = 0;
    bool have_st = false;
    float a[9 * (4 + 4 * QSH_MAXIO)], b[9 * (4 + 4 * QSH_MAXIO)];
    for (unsigned t = 0; t + 3 <= count; t += 3) {
        int n = 3;
        memcpy(a, v + (size_t)t * nf, 3 * nf * 4);
        n = clip_n(a, n, b, 2, nf); if (n < 3) continue;
        n = clip_n(b, n, a, 0, nf); if (n < 3) continue;
        n = clip_n(a, n, b, 1, nf); if (n < 3) continue;
        for (int k = 0; k < n; k++) {
            float *p = b + (size_t)k * nf;
            float iw = 1.0f / p[3];
            float sx = (float)vx0 + (p[0] * iw + 1.0f) * 0.5f * (float)vw;
            float sy = (float)vy0 + (1.0f - p[1] * iw) * 0.5f * (float)vh;
            float sz = fminf(p[2] * iw, 1.0f);
            p[0] = sx; p[1] = sy; p[2] = sz; p[3] = iw;
            for (unsigned j = 4; j < nf; j++) p[j] *= iw;
        }
        for (int k = 1; k + 1 < n; k++) {
            if (nthreads <= 1) {
                raster_prog(&qs, b, b + (size_t)k * nf, b + (size_t)(k + 1) * nf, cx0, cy0, cx1, cy1);
                continue;
            }
            if (nqtris >= QUEUE_MAX) {      /* flush keeps this state's P alive only until it is drawn: re-add */
                flush();
                P = pfree; pfree = P->next; P->next = pused; pused = P;
                pstate_fill(P, s, nv);
                qs.prog = P; have_st = false;
            }
            if (!have_st) {
                if (nqstates == capqstates) {
                    size_t c = capqstates ? capqstates * 2 : 256;
                    QState *p = realloc(qstates, c * sizeof *p);
                    if (!p) return;
                    qstates = p; capqstates = c;
                }
                qstates[nqstates] = qs;
                st = (uint32_t)nqstates++; have_st = true;
            }
            if (nqpv + 3 * nf > capqpv) {
                size_t c = capqpv ? capqpv * 2 : 65536;
                while (c < nqpv + 3 * nf) c *= 2;
                float *p = realloc(qpv, c * sizeof *p);
                if (!p) return;
                qpv = p; capqpv = c;
            }
            if (nqtris == capqtris) {
                size_t c = capqtris ? capqtris * 2 : 4096;
                QTri *p = realloc(qtris, c * sizeof *p);
                if (!p) return;
                qtris = p; capqtris = c;
            }
            memcpy(qpv + nqpv, b, nf * 4);
            memcpy(qpv + nqpv + nf, b + (size_t)k * nf, nf * 4);
            memcpy(qpv + nqpv + 2 * nf, b + (size_t)(k + 1) * nf, nf * 4);
            QTri *q = &qtris[nqtris++];
            memset(q->v, 0, sizeof q->v);
            q->st = st; q->pv = (int32_t)nqpv;
            nqpv += 3 * nf;
        }
    }
}
