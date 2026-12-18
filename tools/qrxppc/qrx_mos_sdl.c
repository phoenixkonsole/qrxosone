/* QRXMorphOS: powersdl.library, powersdl_mixer.library and tinygl.library.
 *
 * MorphOS' ports of SDL 1.2 programs (Kenta Cho's games among them) open PowerSDL's libraries and
 * TinyGL by name. All three are PPC libraries called through their vectors with the SysV ABI:
 * powersdl.library takes its base in r3 and the function's arguments from r4 on (the SDL_RWops
 * byte readers take the RWops in r3), powersdl_mixer.library its base in r12 and the arguments
 * from r3 on; tinygl.library's callers load the function from TinyGLBase's vector and pass their
 * GLContext in r3, the GL function's arguments from r4 and f1 on (Free Pascal's tinygl.inc lists
 * the vectors; three more were found by their arguments at the call sites of Kenta Cho's games). The vector tables come from the PowerSDL SDK and Free Pascal's tinygl.inc
 * (gen_mos_sdl.py makes qrx_mos_sdl_gen.h, with the GL functions that go straight to the GL door);
 * a function without a handler is logged as not implemented when it is called.
 *
 * Here SDL is a window and the GL door: SDL_SetVideoMode opens a window of the mode's size on the
 * desktop, SDL_OPENGL modes (and TinyGL's GLAInitializeContextWindowed) get a context of the door
 * of that size, whose frame goes into the window at SDL_GL_SwapBuffers / GLASwapBuffers; software
 * surfaces are converted to ARGB at SDL_Flip / SDL_UpdateRect(s). Events are the window's
 * IntuiMessages (keys by their raw code, the mouse, the close gadget). Surfaces, pixel formats and
 * SDL_RWops are guest structures in SDL 1.2's layout. The mixer plays WAVE chunks into the
 * board's audio ring (ahi.device's, 48 kHz stereo), music (Ogg Vorbis, ProTracker MOD) along with them. Without a display (the host tests) the calls work the same, with nothing to show. */
#include "qrx_mos.h"
#include "qrx_vorbis.h"
#include "qrx_mod.h"
#include "qrx_ttf.h"
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <strings.h>
#include <time.h>

#if defined(__AROS__)
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/cybergraphics.h>
#include <cybergraphx/cybergraphics.h>
#include <intuition/intuition.h>
#include "../qrxgl68k/guest/qgl.h"
#include "../qrxgl68k/guest/qgl_api.h"
extern void *qrx_mos_gui_host_window(qrx_mos_t *m, uint32_t gw);
extern uint32_t qrx_mos_gui_open_window(qrx_mos_t *m, uint32_t tags);
extern void qrx_mos_gui_close_window(qrx_mos_t *m, uint32_t gw);
extern struct Library *CyberGfxBase;
void gluPerspective(double fovy, double aspect, double zNear, double zFar);
void gluLookAt(double ex, double ey, double ez, double cx, double cy, double cz, double ux, double uy, double uz);
void gluPickMatrix(double x, double y, double deltax, double deltay, const int viewport[4]);
#endif

#define RD8(a) qrx_mos_rd8(m, (a))
#define RD16(a) qrx_mos_rd16(m, (a))
#define RD32(a) qrx_mos_rd32(m, (a))
#define WR8(a, v) qrx_mos_wr8(m, (a), (uint8_t)(v))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))
#define WR32(a, v) qrx_mos_wr32(m, (a), (uint32_t)(v))
#define R(n) (m->ppc.cpu.gpr[(n)])
#define CLEAR (1u << 16)

/* SysV arguments in order: integers and pointers from register g on, floats from f1 on, then the
 * caller's parameter area (r1 + 8) */
typedef struct {
    qrx_mos_t *m;
    unsigned g, f;
    uint32_t st;
} tgl_args_t;
#define TGL_ARGS(m) { (m), 4, 1, (m)->ppc.cpu.gpr[1] + 8u }
#define SDL_ARGS(m, first) { (m), (first), 1, (m)->ppc.cpu.gpr[1] + 8u }

static uint32_t tgl_i(tgl_args_t *a)
{
    uint32_t v;
    if (a->g <= 10)
        return a->m->ppc.cpu.gpr[a->g++];
    v = qrx_mos_rd32(a->m, a->st);
    a->st += 4u;
    return v;
}

static __attribute__((unused)) double tgl_f(tgl_args_t *a)
{
    uint64_t u;
    double d;
    if (a->f <= 8) {
        u = a->m->ppc.cpu.fpr[a->f++];
    } else {
        a->st = (a->st + 7u) & ~7u;
        u = ((uint64_t)qrx_mos_rd32(a->m, a->st) << 32) | qrx_mos_rd32(a->m, a->st + 4u);
        a->st += 8u;
    }
    memcpy(&d, &u, 8);
    return d;
}

static __attribute__((unused)) void *tgl_p(tgl_args_t *a)
{
    uint32_t p = tgl_i(a);
    return p ? (void *)(a->m->mem + p) : NULL;
}

#include "qrx_mos_sdl_gen.h"

const qrx_mos_libdef_t qrx_mos_powersdl_lib = {
    "powersdl.library", 16, 0, 256, sdl_funcs, sizeof(sdl_funcs) / sizeof(sdl_funcs[0])
};
const qrx_mos_libdef_t qrx_mos_powersdl_mixer_lib = {
    "powersdl_mixer.library", 16, 0, 256, mix_funcs, sizeof(mix_funcs) / sizeof(mix_funcs[0])
};
const qrx_mos_libdef_t qrx_mos_tinygl_lib = {
    "tinygl.library", 53, 0, 256, tgl_funcs, sizeof(tgl_funcs) / sizeof(tgl_funcs[0])
};

/* ------------------------------------------------------------------------------------- state */

#define SDL_INIT_TIMER 0x01u
#define SDL_INIT_AUDIO 0x10u
#define SDL_INIT_VIDEO 0x20u
#define SDL_SWSURFACE 0x0u
#define SDL_OPENGL 0x2u
#define SDL_SRCCOLORKEY 0x1000u
#define SDL_SRCALPHA 0x10000u
#define SDLK_LAST 323u
#define EVQ 128u

typedef struct {
    uint8_t ev[56];             /* SDL 1.2's (20 bytes) or SDL2's */
} sdl_event_t;

typedef struct {
    FILE *f;            /* a file, or */
    uint32_t mem, size, pos;   /* guest memory */
    int used;
} sdl_rw_t;

static struct {
    uint64_t t0;
    uint32_t inited;
    uint32_t err;               /* SDL_GetError's guest buffer (256) */
    uint32_t screen;            /* the video surface */
    uint32_t vflags;
    int w, h;
    uint32_t gwin;              /* its guest window */
    uint32_t caption;           /* guest string or 0 */
    uint32_t keys;              /* SDL_GetKeyState's guest array */
    uint32_t mod;
    int mx, my;
    uint32_t buttons;
    int focus;
    sdl_event_t q[EVQ];
    unsigned qh, qt;
    sdl_rw_t rw[64];
    uint32_t vinfo, vfmt;
    uint32_t tglbase;
    uint32_t glc;               /* the GLContext of SDL_InitTGL */
    /* the door's context: its window (an SDL screen's or TinyGL's own), its size */
    unsigned host;
    uint32_t glwin;
    void *glbm;                 /* or the bitmap of GLAInitializeContextBitMap (host) */
    int gw, gh;
    uint8_t *frame;
    size_t frame_size;
    uint32_t strs[8];
    uint32_t version;
    int v2;                     /* sdl2.library's window: its events in SDL2's layout */
} S;

static void set_error(qrx_mos_t *m, const char *s)
{
    if (!S.err)
        S.err = qrx_mos_perm(m, 256, 4);
    if (S.err) {
        size_t n = strlen(s);
        if (n > 255)
            n = 255;
        qrx_mos_put(m, S.err, s, (uint32_t)n);
        WR8(S.err + n, 0);
    }
}

/* ------------------------------------------------------------------------- pixel formats */

/* a PixelFormat (40 bytes) of the given depth and masks */
static uint32_t make_format(qrx_mos_t *m, int bpp, uint32_t rm, uint32_t gm, uint32_t bm, uint32_t am)
{
    uint32_t f = qrx_mos_alloc(m, 40, CLEAR), masks[4], i;
    if (!f)
        return 0;
    if (bpp > 8 && !rm && !gm && !bm) {
        if (bpp == 15) { rm = 0x7C00; gm = 0x03E0; bm = 0x001F; }
        else if (bpp == 16) { rm = 0xF800; gm = 0x07E0; bm = 0x001F; }
        else { rm = 0xFF0000; gm = 0x00FF00; bm = 0x0000FF; }
    }
    masks[0] = rm; masks[1] = gm; masks[2] = bm; masks[3] = am;
    WR8(f + 4, bpp);
    WR8(f + 5, (bpp + 7) / 8);
    for (i = 0; i < 4; i++) {
        unsigned shift = 0, bits = 0;
        uint32_t v = masks[i];
        if (v) {
            while (!(v & 1u)) { v >>= 1; shift++; }
            while (v & 1u) { v >>= 1; bits++; }
        }
        WR8(f + 6 + i, bpp == 8 ? 8 : 8 - (bits > 8 ? 8 : bits));
        WR8(f + 10 + i, shift);
        WR32(f + 16 + 4 * i, masks[i]);
    }
    WR8(f + 36, 255);
    if (bpp == 8) {
        /* a palette of 256 colours: ncolors, colors (r, g, b, unused) */
        uint32_t pal = qrx_mos_alloc(m, 8 + 256 * 4, CLEAR);
        if (pal) {
            WR32(pal, 256);
            WR32(pal + 4, pal + 8);
            for (i = 0; i < 256; i++) {
                WR8(pal + 8 + 4 * i, i);
                WR8(pal + 9 + 4 * i, i);
                WR8(pal + 10 + 4 * i, i);
            }
        }
        WR32(f, pal);
    }
    return f;
}

typedef struct {
    uint32_t pal, ncol;
    int bpp, Bpp;
    uint32_t mask[4];
    uint8_t shift[4], loss[4];
    uint32_t key;
    int has_key;
    uint8_t alpha;
} fmt_t;

static void get_format(qrx_mos_t *m, uint32_t f, fmt_t *o)
{
    int i;
    memset(o, 0, sizeof(*o));
    o->pal = RD32(f);
    o->ncol = o->pal ? RD32(o->pal) : 0;
    o->pal = o->pal ? RD32(o->pal + 4) : 0;
    o->bpp = RD8(f + 4);
    o->Bpp = RD8(f + 5);
    for (i = 0; i < 4; i++) {
        o->loss[i] = RD8(f + 6 + i);
        o->shift[i] = RD8(f + 10 + i);
        o->mask[i] = RD32(f + 16 + 4 * i);
    }
    o->key = RD32(f + 32);
    o->alpha = RD8(f + 36);
}

static uint32_t rd_px(qrx_mos_t *m, uint32_t a, int Bpp)
{
    switch (Bpp) {
    case 1: return RD8(a);
    case 2: return RD16(a);
    case 3: return ((uint32_t)RD8(a) << 16) | ((uint32_t)RD8(a + 1) << 8) | RD8(a + 2);
    default: return RD32(a);
    }
}

static void wr_px(qrx_mos_t *m, uint32_t a, int Bpp, uint32_t v)
{
    switch (Bpp) {
    case 1: WR8(a, v); break;
    case 2: WR16(a, v); break;
    case 3: WR8(a, v >> 16); WR8(a + 1, v >> 8); WR8(a + 2, v); break;
    default: WR32(a, v); break;
    }
}

/* a pixel value to r, g, b, a (8 bits each) */
static void unpack(qrx_mos_t *m, const fmt_t *f, uint32_t v, uint8_t c[4])
{
    int i;
    if (f->bpp == 8) {
        uint32_t e = f->pal && v < f->ncol ? f->pal + 4u * v : 0;
        c[0] = e ? RD8(e) : (uint8_t)v;
        c[1] = e ? RD8(e + 1) : (uint8_t)v;
        c[2] = e ? RD8(e + 2) : (uint8_t)v;
        c[3] = 255;
        return;
    }
    for (i = 0; i < 4; i++) {
        uint32_t x;
        if (!f->mask[i]) {
            c[i] = 255;
            continue;
        }
        x = (v & f->mask[i]) >> f->shift[i];
        x <<= f->loss[i];
        if (f->loss[i])
            x |= x >> (8 - f->loss[i]);
        c[i] = (uint8_t)x;
    }
}

static uint32_t pack(qrx_mos_t *m, const fmt_t *f, const uint8_t c[4])
{
    int i;
    uint32_t v = 0;
    if (f->bpp == 8) {
        /* the nearest palette entry */
        uint32_t best = 0, bd = ~0u, k;
        for (k = 0; k < f->ncol && f->pal; k++) {
            int dr = RD8(f->pal + 4 * k) - c[0], dg = RD8(f->pal + 4 * k + 1) - c[1], db = RD8(f->pal + 4 * k + 2) - c[2];
            uint32_t d = (uint32_t)(dr * dr + dg * dg + db * db);
            if (d < bd) { bd = d; best = k; if (!d) break; }
        }
        return best;
    }
    for (i = 0; i < 4; i++)
        if (f->mask[i])
            v |= (((uint32_t)c[i] >> f->loss[i]) << f->shift[i]) & f->mask[i];
    return v;
}

/* ------------------------------------------------------------------------------- surfaces */

/* Surface: flags 0, format 4, w 8, h 12, pitch 16, pixels 20, offset 24, hwdata 28, clip_rect 32,
 * unused1 40, locked 44, map 48, format_version 52, refcount 56 */
static uint32_t make_surface(qrx_mos_t *m, uint32_t flags, int w, int h, int bpp, uint32_t rm, uint32_t gm,
                             uint32_t bm, uint32_t am, uint32_t pixels, int pitch)
{
    uint32_t s, f;
    if (w < 0 || h < 0 || w > 8192 || h > 8192)
        return 0;
    if (bpp != 8 && bpp != 15 && bpp != 16 && bpp != 24 && bpp != 32)
        bpp = 32;
    s = qrx_mos_alloc(m, 60, CLEAR);
    f = make_format(m, bpp, rm, gm, bm, am);
    if (!s || !f)
        return 0;
    if (!pixels) {
        pitch = (w * ((bpp + 7) / 8) + 3) & ~3;
        if (w && h) {
            pixels = qrx_mos_alloc(m, (uint32_t)(pitch * h), CLEAR);
            if (!pixels)
                return 0;
        }
    } else
        flags |= 0x08000000u;     /* SDL_PREALLOC */
    WR32(s, flags | (am ? SDL_SRCALPHA : 0));
    WR32(s + 4, f);
    WR32(s + 8, w);
    WR32(s + 12, h);
    WR16(s + 16, pitch);
    WR32(s + 20, pixels);
    WR16(s + 36, w);
    WR16(s + 38, h);
    WR32(s + 56, 1);
    return s;
}

static void free_surface(qrx_mos_t *m, uint32_t s)
{
    uint32_t f, rc;
    if (!s || s == S.screen)
        return;
    rc = RD32(s + 56);
    if (rc > 1) {
        WR32(s + 56, rc - 1);
        return;
    }
    f = RD32(s + 4);
    if (f) {
        if (RD32(f))
            qrx_mos_dealloc(m, RD32(f));
        qrx_mos_dealloc(m, f);
    }
    if (!(RD32(s) & 0x08000000u) && RD32(s + 20))
        qrx_mos_dealloc(m, RD32(s + 20));
    qrx_mos_dealloc(m, s);
}

typedef struct { int x, y, w, h; } rect_t;

static void rd_rect(qrx_mos_t *m, uint32_t r, rect_t *o)
{
    o->x = (int16_t)RD16(r);
    o->y = (int16_t)RD16(r + 2);
    o->w = RD16(r + 4);
    o->h = RD16(r + 6);
}

static void wr_rect(qrx_mos_t *m, uint32_t r, const rect_t *o)
{
    WR16(r, o->x);
    WR16(r + 2, o->y);
    WR16(r + 4, o->w);
    WR16(r + 6, o->h);
}

static void clip_of(qrx_mos_t *m, uint32_t s, rect_t *c)
{
    rd_rect(m, s + 32, c);
}

static int intersect(rect_t *a, const rect_t *b)
{
    int x0 = a->x > b->x ? a->x : b->x, y0 = a->y > b->y ? a->y : b->y;
    int x1 = (a->x + a->w < b->x + b->w) ? a->x + a->w : b->x + b->w;
    int y1 = (a->y + a->h < b->y + b->h) ? a->y + a->h : b->y + b->h;
    a->x = x0;
    a->y = y0;
    a->w = x1 > x0 ? x1 - x0 : 0;
    a->h = y1 > y0 ? y1 - y0 : 0;
    return a->w && a->h;
}

/* SDL_BlitSurface: colour key, per-pixel alpha (SDL_SRCALPHA with an alpha mask) and per-surface
 * alpha of the source as SDL 1.2 does them */
static int blit(qrx_mos_t *m, uint32_t src, uint32_t srect, uint32_t dst, uint32_t drect)
{
    fmt_t sf, df;
    rect_t sr, dr, dc;
    int x, y, sx0, sy0;
    uint32_t sflags, sp, dp, spitch, dpitch;
    int keyed, palpha, salpha;

    if (!src || !dst)
        return -1;
    get_format(m, RD32(src + 4), &sf);
    get_format(m, RD32(dst + 4), &df);
    sflags = RD32(src);
    if (srect)
        rd_rect(m, srect, &sr);
    else {
        sr.x = sr.y = 0;
        sr.w = (int)RD32(src + 8);
        sr.h = (int)RD32(src + 12);
    }
    {
        rect_t full = { 0, 0, (int)RD32(src + 8), (int)RD32(src + 12) };
        int ox = sr.x, oy = sr.y;
        intersect(&sr, &full);
        dr.x = drect ? (int16_t)RD16(drect) : 0;
        dr.y = drect ? (int16_t)RD16(drect + 2) : 0;
        dr.x += sr.x - ox;
        dr.y += sr.y - oy;
    }
    dr.w = sr.w;
    dr.h = sr.h;
    clip_of(m, dst, &dc);
    sx0 = dr.x;
    sy0 = dr.y;
    if (!intersect(&dr, &dc)) {
        if (drect) {
            dr.w = dr.h = 0;
            wr_rect(m, drect, &dr);
        }
        return 0;
    }
    sr.x += dr.x - sx0;
    sr.y += dr.y - sy0;
    if (drect)
        wr_rect(m, drect, &dr);
    sp = RD32(src + 20);
    dp = RD32(dst + 20);
    spitch = RD16(src + 16);
    dpitch = RD16(dst + 16);
    if (!sp || !dp)
        return -1;
    keyed = (sflags & SDL_SRCCOLORKEY) != 0;
    palpha = (sflags & SDL_SRCALPHA) && sf.mask[3];
    salpha = (sflags & SDL_SRCALPHA) && !sf.mask[3] ? sf.alpha : 255;
    for (y = 0; y < dr.h; y++) {
        uint32_t s = sp + (uint32_t)(sr.y + y) * spitch + (uint32_t)sr.x * (uint32_t)sf.Bpp;
        uint32_t d = dp + (uint32_t)(dr.y + y) * dpitch + (uint32_t)dr.x * (uint32_t)df.Bpp;
        for (x = 0; x < dr.w; x++, s += (uint32_t)sf.Bpp, d += (uint32_t)df.Bpp) {
            uint32_t v = rd_px(m, s, sf.Bpp);
            uint8_t c[4];
            int a;
            if (keyed && v == sf.key)
                continue;
            unpack(m, &sf, v, c);
            a = palpha ? c[3] : salpha;
            if (!(sflags & SDL_SRCALPHA))
                a = 255;
            if (a < 255) {
                uint8_t o[4];
                int i;
                unpack(m, &df, rd_px(m, d, df.Bpp), o);
                for (i = 0; i < 3; i++)
                    c[i] = (uint8_t)(o[i] + ((c[i] - o[i]) * a) / 255);
                c[3] = o[3];
            } else if (!(sflags & SDL_SRCALPHA) && sf.mask[3] == 0)
                c[3] = 255;
            wr_px(m, d, df.Bpp, pack(m, &df, c));
        }
    }
    return 0;
}

static uint32_t convert(qrx_mos_t *m, uint32_t src, int bpp, uint32_t rm, uint32_t gm, uint32_t bm, uint32_t am)
{
    uint32_t d, fl;
    if (!src)
        return 0;
    d = make_surface(m, 0, (int)RD32(src + 8), (int)RD32(src + 12), bpp, rm, gm, bm, am, 0, 0);
    if (!d)
        return 0;
    fl = RD32(src);
    WR32(src, fl & ~SDL_SRCALPHA);
    if (am && (fl & SDL_SRCALPHA))
        WR32(src, fl);
    blit(m, src, 0, d, 0);
    WR32(src, fl);
    if (fl & SDL_SRCCOLORKEY) {
        /* the key's pixels are transparent in the copy */
        WR32(d, RD32(d) | (fl & SDL_SRCCOLORKEY));
        {
            fmt_t sf, df;
            uint8_t c[4];
            get_format(m, RD32(src + 4), &sf);
            get_format(m, RD32(d + 4), &df);
            unpack(m, &sf, sf.key, c);
            WR32(RD32(d + 4) + 32, pack(m, &df, c));
        }
    }
    return d;
}

/* --------------------------------------------------------------------------------- display */

#if defined(__AROS__)
static void present_argb(qrx_mos_t *m, uint32_t gwin, const uint8_t *buf, int w, int h)
{
    struct Window *win = (struct Window *)qrx_mos_gui_host_window(m, gwin);
    if (!win)
        return;
    if (!CyberGfxBase)
        CyberGfxBase = OpenLibrary((CONST_STRPTR)"cybergraphics.library", 0);
    if (CyberGfxBase)
        WritePixelArray((APTR)buf, 0, 0, (UWORD)(w * 4), win->RPort, win->BorderLeft, win->BorderTop, (UWORD)w,
                        (UWORD)h, RECTFMT_ARGB);
}

static int frame_buf(int w, int h)
{
    size_t need = (size_t)w * (size_t)h * 4u;
    if (S.frame_size < need) {
        free(S.frame);
        S.frame = (uint8_t *)malloc(need);
        S.frame_size = S.frame ? need : 0;
    }
    return S.frame != NULL;
}
#endif

static void present_gl(qrx_mos_t *m)
{
#if defined(__AROS__)
    if (!S.host || (!S.glwin && !S.glbm) || !frame_buf(S.gw, S.gh))
        return;
    qgl_read_frame(S.frame, S.gw * 4, S.gw, S.gh);
    if (S.glbm) {
        struct RastPort rp;
        if (!CyberGfxBase)
            CyberGfxBase = OpenLibrary((CONST_STRPTR)"cybergraphics.library", 0);
        InitRastPort(&rp);
        rp.BitMap = (struct BitMap *)S.glbm;
        if (CyberGfxBase)
            WritePixelArray((APTR)S.frame, 0, 0, (UWORD)(S.gw * 4), &rp, 0, 0, (UWORD)S.gw, (UWORD)S.gh,
                            RECTFMT_ARGB);
        return;
    }
    present_argb(m, S.glwin, S.frame, S.gw, S.gh);
#else
    (void)m;
#endif
}

static void present_surface(qrx_mos_t *m, uint32_t s)
{
#if defined(__AROS__)
    fmt_t f;
    int w, h, x, y;
    uint32_t px, pitch;
    if (!s || s != S.screen || !S.gwin)
        return;
    w = (int)RD32(s + 8);
    h = (int)RD32(s + 12);
    px = RD32(s + 20);
    pitch = RD16(s + 16);
    if (!px || !frame_buf(w, h))
        return;
    get_format(m, RD32(s + 4), &f);
    if (f.Bpp == 4 && f.mask[0] == 0xFF0000u && f.mask[1] == 0xFF00u && f.mask[2] == 0xFFu) {
        for (y = 0; y < h; y++)
            memcpy(S.frame + (size_t)y * (size_t)w * 4u, m->mem + px + (uint32_t)y * pitch, (size_t)w * 4u);
    } else {
        for (y = 0; y < h; y++) {
            uint8_t *o = S.frame + (size_t)y * (size_t)w * 4u;
            uint32_t a = px + (uint32_t)y * pitch;
            for (x = 0; x < w; x++, a += (uint32_t)f.Bpp, o += 4) {
                uint8_t c[4];
                unpack(m, &f, rd_px(m, a, f.Bpp), c);
                o[0] = 255;
                o[1] = c[0];
                o[2] = c[1];
                o[3] = c[2];
            }
        }
    }
    present_argb(m, S.gwin, S.frame, w, h);
#else
    (void)m;
    (void)s;
#endif
}

/* the door's context for a window of w x h */
static int gl_attach(qrx_mos_t *m, uint32_t gwin, int w, int h)
{
#if defined(__AROS__)
    if (!S.host) {
        S.host = qgl_create_context(0);
        if (!S.host) {
            qrx_mos_log(m, "tinygl: the GL door gave no context");
            return 0;
        }
    }
    if (!qgl_make_current(S.host, w, h)) {
        qrx_mos_log(m, "tinygl: no %dx%d frame from the GL door", w, h);
        return 0;
    }
    qgl_glViewport(0, 0, w, h);
#endif
    (void)m;
    S.glwin = gwin;
    S.gw = w;
    S.gh = h;
    return 1;
}

static void gl_detach(void)
{
#if defined(__AROS__)
    if (S.host) {
        qgl_make_current(0, 0, 0);
        qgl_destroy_context(S.host);
    }
#endif
    S.host = 0;
    S.glwin = 0;
    S.glbm = NULL;
}

static void close_screen(qrx_mos_t *m)
{
    if (S.glwin == S.gwin)
        gl_detach();
#if defined(__AROS__)
    if (S.gwin)
        qrx_mos_gui_close_window(m, S.gwin);
#endif
    S.gwin = 0;
    if (S.screen) {
        uint32_t s = S.screen;
        S.screen = 0;
        free_surface(m, s);
    }
}

#define IDCMP_MOUSEBUTTONS 0x8u
#define IDCMP_MOUSEMOVE 0x10u
#define IDCMP_RAWKEY 0x400u
#define IDCMP_CLOSEWINDOW 0x200u
#define IDCMP_ACTIVEWINDOW 0x40000u
#define IDCMP_INACTIVEWINDOW 0x80000u

static uint32_t open_screen(qrx_mos_t *m, int w, int h)
{
#if defined(__AROS__)
    uint32_t tags = qrx_mos_alloc(m, 8u * 16u, CLEAR), t = tags, gw;
    if (!tags)
        return 0;
#define TAG(k, v) do { WR32(t, (k)); WR32(t + 4u, (v)); t += 8u; } while (0)
    TAG(0x80000076u, (uint32_t)w);          /* WA_InnerWidth */
    TAG(0x80000077u, (uint32_t)h);          /* WA_InnerHeight */
    TAG(0x8000006Eu, S.caption ? S.caption : qrx_mos_perm_str(m, "SDL"));   /* WA_Title */
    TAG(0x80000082u, 1);                    /* WA_DragBar */
    TAG(0x80000083u, 1);                    /* WA_DepthGadget */
    TAG(0x80000084u, 1);                    /* WA_CloseGadget */
    TAG(0x80000089u, 1);                    /* WA_Activate */
    TAG(0x8000008Au, 1);                    /* WA_RMBTrap */
    TAG(0x80000085u, 1);                    /* WA_ReportMouse */
    TAG(0x8000006Au, IDCMP_RAWKEY | IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_CLOSEWINDOW |
                     IDCMP_ACTIVEWINDOW | IDCMP_INACTIVEWINDOW);                /* WA_IDCMP */
    TAG(0, 0);
#undef TAG
    gw = qrx_mos_gui_open_window(m, tags);
    qrx_mos_dealloc(m, tags);
    if (!gw)
        qrx_mos_log(m, "powersdl: no window of %dx%d", w, h);
    else {
        /* in front of the desktop's own windows (the game takes the keyboard) */
        struct Window *hw = (struct Window *)qrx_mos_gui_host_window(m, gw);
        if (hw) {
            WindowToFront(hw);
            ActivateWindow(hw);
        }
    }
    return gw;
#else
    (void)m;
    (void)w;
    (void)h;
    return 0;
#endif
}

/* ---------------------------------------------------------------------------------- events */

static void push(const sdl_event_t *e)
{
    if ((S.qt + 1u) % EVQ == S.qh)
        return;
    S.q[S.qt] = *e;
    S.qt = (S.qt + 1u) % EVQ;
}

/* SDLKey of an Amiga raw key */
static __attribute__((unused)) uint32_t keysym(unsigned raw)
{
    static const char row1[] = "`1234567890-=\\", row2[] = "qwertyuiop[]", row3[] = "asdfghjkl;'", row4[] = "zxcvbnm,./";
    if (raw <= 0x0D)
        return (uint8_t)row1[raw];
    if (raw >= 0x10 && raw <= 0x1B)
        return (uint8_t)row2[raw - 0x10];
    if (raw >= 0x20 && raw <= 0x2A)
        return (uint8_t)row3[raw - 0x20];
    if (raw >= 0x31 && raw <= 0x3A)
        return (uint8_t)row4[raw - 0x31];
    if (raw >= 0x50 && raw <= 0x59)
        return 282 + (raw - 0x50);          /* F1.. */
    switch (raw) {
    case 0x0F: return 256;                  /* KP0 */
    case 0x1D: return 257; case 0x1E: return 258; case 0x1F: return 259;
    case 0x2D: return 260; case 0x2E: return 261; case 0x2F: return 262;
    case 0x3D: return 263; case 0x3E: return 264; case 0x3F: return 265;
    case 0x3C: return 266;                  /* KP_PERIOD */
    case 0x5C: return 267; case 0x5D: return 268; case 0x4A: return 269; case 0x5E: return 270;
    case 0x43: return 271;                  /* KP_ENTER */
    case 0x40: return 32;
    case 0x41: return 8;
    case 0x42: return 9;
    case 0x44: return 13;
    case 0x45: return 27;
    case 0x46: return 127;
    case 0x4C: return 273;                  /* UP */
    case 0x4D: return 274;
    case 0x4E: return 275;                  /* RIGHT */
    case 0x4F: return 276;
    case 0x5F: return 315;                  /* HELP */
    case 0x60: return 304;                  /* LSHIFT */
    case 0x61: return 303;
    case 0x62: return 301;                  /* CAPSLOCK */
    case 0x63: return 306;                  /* LCTRL */
    case 0x64: return 308;                  /* LALT */
    case 0x65: return 307;
    case 0x66: return 310;                  /* LSUPER (left Amiga) */
    case 0x67: return 309;
    case 0x6B: return 319;                  /* MENU */
    }
    return 0;
}

static __attribute__((unused)) uint32_t mod_of(uint32_t sym)
{
    switch (sym) {
    case 304: return 0x0001; case 303: return 0x0002;
    case 306: return 0x0040; case 305: return 0x0080;
    case 308: return 0x0100; case 307: return 0x0200;
    case 310: return 0x0400; case 309: return 0x0800;
    }
    return 0;
}

static void mix_pump(qrx_mos_t *m);
static void audio2_pump(qrx_mos_t *m);
static void ev2_key(int up, unsigned raw, uint32_t sym);
static void ev2_motion(int x, int y, int dx, int dy);
static void ev2_button(int up, unsigned b, int x, int y);
static void ev2_quit(void);
static void ev2_focus(int in);

static void pump(qrx_mos_t *m)
{
    mix_pump(m);
    audio2_pump(m);
#if defined(__AROS__)
    uint32_t port, msg;
    qrx_mos_gui_pump(m);
    if (!S.gwin || !(port = RD32(S.gwin + 86)))
        return;
    while ((msg = qrx_mos_get_msg(m, port)) != 0) {
        uint32_t cls = RD32(msg + 20);
        unsigned code = RD16(msg + 24);
        int mx = (int16_t)RD16(msg + 32) - RD8(S.gwin + 54), my = (int16_t)RD16(msg + 34) - RD8(S.gwin + 55);
        sdl_event_t e;
        memset(&e, 0, sizeof(e));
        if (qrx_mos_env_on("QRX_MOS_EVLOG"))
            fprintf(stderr, "QRXMorphOS: IDCMP %08x code %04x\n", cls, code);
        switch (cls) {
        case IDCMP_RAWKEY: {
            uint32_t sym = keysym(code & 0x7Fu);
            int up = (code & 0x80u) != 0;
            if (!sym)
                break;
            if (S.keys)
                WR8(S.keys + sym, up ? 0 : 1);
            if (up)
                S.mod &= ~mod_of(sym);
            else
                S.mod |= mod_of(sym);
            e.ev[0] = up ? 3 : 2;            /* SDL_KEYUP / SDL_KEYDOWN */
            e.ev[2] = up ? 0 : 1;
            e.ev[4] = (uint8_t)(code & 0x7F);
            e.ev[8] = (uint8_t)(sym >> 24); e.ev[9] = (uint8_t)(sym >> 16); e.ev[10] = (uint8_t)(sym >> 8); e.ev[11] = (uint8_t)sym;
            e.ev[14] = (uint8_t)(S.mod >> 8); e.ev[15] = (uint8_t)S.mod;
            if (sym < 128 && !up) { e.ev[16] = 0; e.ev[17] = (uint8_t)sym; }
            if (S.v2)
                ev2_key(up, code & 0x7Fu, sym);
            else
                push(&e);
            break;
        }
        case IDCMP_MOUSEMOVE:
            e.ev[0] = 4;
            e.ev[2] = (uint8_t)S.buttons;
            e.ev[4] = (uint8_t)(mx >> 8); e.ev[5] = (uint8_t)mx;
            e.ev[6] = (uint8_t)(my >> 8); e.ev[7] = (uint8_t)my;
            e.ev[8] = (uint8_t)((mx - S.mx) >> 8); e.ev[9] = (uint8_t)(mx - S.mx);
            e.ev[10] = (uint8_t)((my - S.my) >> 8); e.ev[11] = (uint8_t)(my - S.my);
            if (S.v2)
                ev2_motion(mx, my, mx - S.mx, my - S.my);
            else
                push(&e);
            S.mx = mx;
            S.my = my;
            break;
        case IDCMP_MOUSEBUTTONS: {
            unsigned b = (code & 0x7F) == 0x68 ? 1 : (code & 0x7F) == 0x69 ? 3 : (code & 0x7F) == 0x6A ? 2 : 0;
            int up = (code & 0x80u) != 0;
            if (!b)
                break;
            if (up)
                S.buttons &= ~(1u << (b - 1));
            else
                S.buttons |= 1u << (b - 1);
            e.ev[0] = up ? 6 : 5;
            e.ev[2] = (uint8_t)b;
            e.ev[3] = up ? 0 : 1;
            e.ev[4] = (uint8_t)(mx >> 8); e.ev[5] = (uint8_t)mx;
            e.ev[6] = (uint8_t)(my >> 8); e.ev[7] = (uint8_t)my;
            S.mx = mx;
            S.my = my;
            if (S.v2)
                ev2_button(up, b, mx, my);
            else
                push(&e);
            break;
        }
        case IDCMP_CLOSEWINDOW:
            e.ev[0] = 12;                    /* SDL_QUIT */
            if (S.v2)
                ev2_quit();
            else
                push(&e);
            break;
        case IDCMP_ACTIVEWINDOW:
        case IDCMP_INACTIVEWINDOW:
            S.focus = cls == IDCMP_ACTIVEWINDOW;
            e.ev[0] = 1;                     /* SDL_ACTIVEEVENT */
            e.ev[1] = (uint8_t)S.focus;
            e.ev[2] = 2 | 4;                 /* SDL_APPINPUTFOCUS | SDL_APPACTIVE */
            if (S.v2)
                ev2_focus(S.focus);
            else
                push(&e);
            break;
        }
        qrx_mos_gui_reply(m, msg);
    }
#else
    (void)m;
#endif
}

static int poll(qrx_mos_t *m, uint32_t ev)
{
    pump(m);
    if (S.qh == S.qt)
        return 0;
    if (ev) {
        qrx_mos_put(m, ev, S.q[S.qh].ev, 20);
        S.qh = (S.qh + 1u) % EVQ;
    }
    return 1;
}

static void sleep_ms(qrx_mos_t *m, uint32_t ms)
{
    if (ms > 1000)
        ms = 1000;
    pump(m);
    if (m->deadline_ms && qrx_mos_now_ms() >= m->deadline_ms) {
        qrx_mos_stop(m, "time limit (--seconds)");
        return;
    }
    if (ms)
        usleep(ms * 1000u);
}

/* ------------------------------------------------------------------------------- RWops */

/* SDL_RWops: seek 0, read 4, write 8, close 12, type 16; here the slot of the host side at 24 */
static uint32_t vec(qrx_mos_t *m, const char *lib, int lvo)
{
    uint32_t b = qrx_mos_find_lib(m, lib, 0);
    return b ? RD32(b - (uint32_t)lvo + 2u) : 0;
}

static uint32_t rw_new(qrx_mos_t *m, FILE *f, uint32_t mem, uint32_t size)
{
    uint32_t rw, i;
    for (i = 0; i < 64 && S.rw[i].used; i++)
        ;
    if (i == 64 || !(rw = qrx_mos_alloc(m, 40, CLEAR))) {
        if (f)
            fclose(f);
        return 0;
    }
    S.rw[i].used = 1;
    S.rw[i].f = f;
    S.rw[i].mem = mem;
    S.rw[i].size = size;
    S.rw[i].pos = 0;
    WR32(rw, vec(m, "powersdl.library", 1200));
    WR32(rw + 4, vec(m, "powersdl.library", 1206));
    WR32(rw + 8, vec(m, "powersdl.library", 1212));
    WR32(rw + 12, vec(m, "powersdl.library", 1218));
    WR32(rw + 16, 0x51525857u);
    WR32(rw + 24, i + 1);
    return rw;
}

static sdl_rw_t *rw_get(qrx_mos_t *m, uint32_t rw)
{
    uint32_t i;
    if (!rw || RD32(rw + 16) != 0x51525857u)
        return NULL;
    i = RD32(rw + 24);
    return i >= 1 && i <= 64 && S.rw[i - 1].used ? &S.rw[i - 1] : NULL;
}

static int rw_read(qrx_mos_t *m, uint32_t rw, uint32_t dst, uint32_t size, uint32_t n)
{
    sdl_rw_t *r = rw_get(m, rw);
    uint32_t want, got;
    if (!r) {
        uint32_t fn = rw ? RD32(rw + 4) : 0;
        uint32_t a[4] = { rw, dst, size, n };
        return fn ? (int)qrx_mos_call_ppc(m, fn, a, 4) : -1;
    }
    if (!size || !n)
        return 0;
    want = size * n;
    if (r->f) {
        got = (uint32_t)fread(m->mem + dst, 1, want, r->f);
    } else {
        got = r->pos < r->size ? r->size - r->pos : 0;
        if (got > want)
            got = want;
        memmove(m->mem + dst, m->mem + r->mem + r->pos, got);
        r->pos += got;
    }
    return (int)(got / size);
}

static int rw_seek(qrx_mos_t *m, uint32_t rw, int32_t off, int whence)
{
    sdl_rw_t *r = rw_get(m, rw);
    if (!r) {
        uint32_t fn = rw ? RD32(rw) : 0;
        uint32_t a[3] = { rw, (uint32_t)off, (uint32_t)whence };
        return fn ? (int)qrx_mos_call_ppc(m, fn, a, 3) : -1;
    }
    if (r->f) {
        if (fseek(r->f, off, whence))
            return -1;
        return (int)ftell(r->f);
    }
    {
        int64_t p = whence == 0 ? off : whence == 1 ? (int64_t)r->pos + off : (int64_t)r->size + off;
        if (p < 0 || p > (int64_t)r->size)
            return -1;
        r->pos = (uint32_t)p;
        return (int)p;
    }
}

static int rw_close(qrx_mos_t *m, uint32_t rw)
{
    sdl_rw_t *r = rw_get(m, rw);
    if (!r) {
        uint32_t fn = rw ? RD32(rw + 12) : 0;
        uint32_t a[1] = { rw };
        return fn ? (int)qrx_mos_call_ppc(m, fn, a, 1) : -1;
    }
    if (r->f)
        fclose(r->f);
    memset(r, 0, sizeof(*r));
    WR32(rw + 16, 0);
    qrx_mos_dealloc(m, rw);
    return 0;
}

uint32_t S_QRX_RWSeek(qrx_mos_t *m) { return (uint32_t)rw_seek(m, R(3), (int32_t)R(4), (int)R(5)); }
uint32_t S_QRX_RWRead(qrx_mos_t *m) { return (uint32_t)rw_read(m, R(3), R(4), R(5), R(6)); }
uint32_t S_QRX_RWClose(qrx_mos_t *m) { return (uint32_t)rw_close(m, R(3)); }
uint32_t S_QRX_RWWrite(qrx_mos_t *m)
{
    sdl_rw_t *r = rw_get(m, R(3));
    uint32_t want = R(5) * R(6);
    if (!r || !R(5))
        return (uint32_t)-1;
    if (r->f)
        return (uint32_t)(fwrite(m->mem + R(4), 1, want, r->f) / R(5));
    if (r->pos + want > r->size)
        want = r->size - r->pos;
    memmove(m->mem + r->mem + r->pos, m->mem + R(4), want);
    r->pos += want;
    return want / R(5);
}

uint32_t S_SDL_RWFromFile(qrx_mos_t *m)
{
    char name[512], host[1024], mode[8];
    FILE *f;
    qrx_mos_str(m, R(4), name, sizeof(name));
    qrx_mos_str(m, R(5), mode, sizeof(mode));
    if (!qrx_mos_host_path(m, name, host, sizeof(host)) || !(f = fopen(host, mode[0] ? mode : "rb"))) {
        char e[600];
        snprintf(e, sizeof(e), "Couldn't open %s", name);
        set_error(m, e);
        return 0;
    }
    return rw_new(m, f, 0, 0);
}
uint32_t S_SDL_AMIGA_RWFromFile(qrx_mos_t *m) { return S_SDL_RWFromFile(m); }
uint32_t S_SDL_RWFromMem(qrx_mos_t *m) { return rw_new(m, NULL, R(4), R(5)); }
uint32_t S_SDL_RWFromConstMem(qrx_mos_t *m) { return rw_new(m, NULL, R(4), R(5)); }
uint32_t S_SDL_AllocRW(qrx_mos_t *m) { return qrx_mos_alloc(m, 40, CLEAR); }
uint32_t S_SDL_FreeRW(qrx_mos_t *m)
{
    if (R(4) && !rw_get(m, R(4)))
        qrx_mos_dealloc(m, R(4));
    return 0;
}

static uint32_t rd_bytes(qrx_mos_t *m, uint32_t rw, unsigned n, int be)
{
    uint32_t buf = qrx_mos_alloc(m, 8, CLEAR), v = 0;
    unsigned i;
    if (!buf)
        return 0;
    rw_read(m, rw, buf, n, 1);
    for (i = 0; i < n; i++)
        v |= (uint32_t)RD8(buf + (be ? i : n - 1 - i)) << (8 * (n - 1 - i));
    qrx_mos_dealloc(m, buf);
    return v;
}
uint32_t S_SDL_ReadLE16(qrx_mos_t *m) { return rd_bytes(m, R(3), 2, 0); }
uint32_t S_SDL_ReadBE16(qrx_mos_t *m) { return rd_bytes(m, R(3), 2, 1); }
uint32_t S_SDL_ReadLE32(qrx_mos_t *m) { return rd_bytes(m, R(3), 4, 0); }
uint32_t S_SDL_ReadBE32(qrx_mos_t *m) { return rd_bytes(m, R(3), 4, 1); }

/* SDL_LoadBMP_RW(rw, freesrc): 1, 4, 8, 24 and 32 bits, uncompressed or BI_BITFIELDS */
uint32_t S_SDL_LoadBMP_RW(qrx_mos_t *m)
{
    uint32_t rw = R(4), freesrc = R(5), s = 0, tmp = 0, start;
    uint8_t h[54];
    int w, hh, bpp, top = 0, y, x, ncol, comp;
    uint32_t off, hsize, pitch, line, rm = 0, gm = 0, bm = 0, am = 0;

    if (!rw)
        return 0;
    start = (uint32_t)rw_seek(m, rw, 0, 1);
    tmp = qrx_mos_alloc(m, 1024, CLEAR);
    if (!tmp)
        goto out;
    if (rw_read(m, rw, tmp, 1, 54) != 54)
        goto bad;
    qrx_mos_get(m, tmp, h, 54);
#define LE16(p) ((uint32_t)(p)[0] | ((uint32_t)(p)[1] << 8))
#define LE32(p) (LE16(p) | (LE16((p) + 2) << 16))
    if (h[0] != 'B' || h[1] != 'M')
        goto bad;
    off = LE32(h + 10);
    hsize = LE32(h + 14);
    w = (int32_t)LE32(h + 18);
    hh = (int32_t)LE32(h + 22);
    bpp = (int)LE16(h + 28);
    comp = (int)LE32(h + 30);
    ncol = (int)LE32(h + 46);
    if (hh < 0) {
        hh = -hh;
        top = 1;
    }
    if (comp == 3 && hsize >= 40) {
        uint8_t mk[16];
        rw_seek(m, rw, (int32_t)(start + 14 + 40), 0);
        rw_read(m, rw, tmp, 1, 16);
        qrx_mos_get(m, tmp, mk, 16);
        rm = LE32(mk); gm = LE32(mk + 4); bm = LE32(mk + 8); am = hsize >= 56 ? LE32(mk + 12) : 0;
    } else if (comp != 0)
        goto bad;
    if (bpp == 24) {
        rm = 0x0000FF; gm = 0x00FF00; bm = 0xFF0000;
    } else if (bpp == 32 && comp == 0) {
        rm = 0x0000FF00; gm = 0x00FF0000; bm = 0xFF000000u; am = 0;
    } else if (bpp == 32) {
        /* little-endian masks of a pixel read big-endian */
        rm = __builtin_bswap32(rm); gm = __builtin_bswap32(gm); bm = __builtin_bswap32(bm); am = __builtin_bswap32(am);
    } else if (bpp == 16) {
        if (!rm) { rm = 0x7C00; gm = 0x03E0; bm = 0x001F; }
    }
    s = make_surface(m, 0, w, hh, bpp <= 8 ? 8 : bpp, rm, gm, bm, am, 0, 0);
    if (!s)
        goto bad;
    if (bpp <= 8) {
        uint32_t pal = RD32(RD32(s + 4)), i;
        if (!ncol || ncol > 256)
            ncol = 1 << bpp;
        rw_seek(m, rw, (int32_t)(start + 14 + hsize), 0);
        rw_read(m, rw, tmp, 4, (uint32_t)ncol);
        if (pal) {
            WR32(pal, (uint32_t)ncol);
            for (i = 0; i < (uint32_t)ncol; i++) {
                WR8(pal + 8 + 4 * i, RD8(tmp + 4 * i + 2));
                WR8(pal + 9 + 4 * i, RD8(tmp + 4 * i + 1));
                WR8(pal + 10 + 4 * i, RD8(tmp + 4 * i));
            }
        }
    }
    line = (((uint32_t)w * (uint32_t)bpp + 31u) / 32u) * 4u;
    pitch = RD16(s + 16);
    qrx_mos_dealloc(m, tmp);
    tmp = qrx_mos_alloc(m, line + 4, CLEAR);
    if (!tmp)
        goto bad;
    rw_seek(m, rw, (int32_t)(start + off), 0);
    for (y = 0; y < hh; y++) {
        uint32_t row = RD32(s + 20) + (uint32_t)(top ? y : hh - 1 - y) * pitch;
        if (rw_read(m, rw, tmp, 1, line) != (int)line)
            break;
        if (bpp == 8 || bpp == 24 || bpp == 32)
            qrx_mos_put(m, row, m->mem + tmp, (uint32_t)w * (uint32_t)(bpp / 8));
        else if (bpp == 16) {
            for (x = 0; x < w; x++)
                WR16(row + 2u * (uint32_t)x, RD8(tmp + 2u * (uint32_t)x) | (RD8(tmp + 2u * (uint32_t)x + 1u) << 8));
        } else {
            for (x = 0; x < w; x++) {
                uint32_t bit = (uint32_t)x * (uint32_t)bpp;
                uint8_t b = RD8(tmp + bit / 8u);
                WR8(row + (uint32_t)x, (b >> (8u - bpp - bit % 8u)) & ((1u << bpp) - 1u));
            }
        }
    }
    goto out;
bad:
    set_error(m, "Unsupported BMP file");
    if (s)
        free_surface(m, s);
    s = 0;
out:
    if (tmp)
        qrx_mos_dealloc(m, tmp);
    if (freesrc)
        rw_close(m, rw);
    return s;
#undef LE16
#undef LE32
}

/* ----------------------------------------------------------------------------- SDL proper */

uint32_t S_SDL_Init(qrx_mos_t *m)
{
    if (!S.t0)
        S.t0 = qrx_mos_now_ms();
    S.inited |= R(4) | SDL_INIT_TIMER;
    (void)m;
    return 0;
}
uint32_t S_SDL_InitSubSystem(qrx_mos_t *m) { return S_SDL_Init(m); }
uint32_t S_SDL_WasInit(qrx_mos_t *m) { return R(4) ? (S.inited & R(4)) : S.inited; }
uint32_t S_SDL_QuitSubSystem(qrx_mos_t *m)
{
    if (R(4) & SDL_INIT_VIDEO)
        close_screen(m);
    S.inited &= ~R(4);
    return 0;
}
uint32_t S_SDL_RealQuit(qrx_mos_t *m)
{
    S2_SDL_CloseAudioDevice(m);
    close_screen(m);
    S.inited = 0;
    return 0;
}
uint32_t S_SDL_Quit(qrx_mos_t *m) { return S_SDL_RealQuit(m); }

uint32_t S_SDL_GetError(qrx_mos_t *m)
{
    if (!S.err)
        set_error(m, "");
    return S.err;
}
uint32_t S_SDL_ClearError(qrx_mos_t *m) { set_error(m, ""); return 0; }
uint32_t S_SDL_SetError(qrx_mos_t *m)
{
    char b[256];
    qrx_mos_str(m, R(4), b, sizeof(b));
    set_error(m, b);
    return 0;
}

uint32_t S_SDL_Linked_Version(qrx_mos_t *m)
{
    if (!S.version) {
        S.version = qrx_mos_perm(m, 4, 4);
        WR8(S.version, 1);
        WR8(S.version + 1, 2);
        WR8(S.version + 2, 14);
    }
    return S.version;
}

uint32_t S_SDL_GetTicks(qrx_mos_t *m)
{
    (void)m;
    if (!S.t0)
        S.t0 = qrx_mos_now_ms();
    return (uint32_t)(qrx_mos_now_ms() - S.t0);
}
uint32_t S_SDL_Delay(qrx_mos_t *m) { sleep_ms(m, R(4)); return 0; }

/* the TinyGL context SDL's OpenGL modes draw with: SDL_InitTGL(&__tglContext, &TinyGLBase) */
static uint32_t new_glc(qrx_mos_t *m)
{
    return qrx_mos_alloc(m, 1024, CLEAR);
}

uint32_t S_SDL_InitTGL(qrx_mos_t *m)
{
    if (!S.tglbase)
        S.tglbase = qrx_mos_find_lib(m, "tinygl.library", 0);
    if (!S.glc)
        S.glc = new_glc(m);
    if (R(4))
        WR32(R(4), S.glc);
    if (R(5))
        WR32(R(5), S.tglbase);
    return 0;
}

/* SDL_SetVideoMode(w, h, bpp, flags) */
uint32_t S_SDL_SetVideoMode(qrx_mos_t *m)
{
    int w = (int)R(4), h = (int)R(5), bpp = (int)R(6);
    uint32_t flags = R(7);
    if (w <= 0) w = 640;
    if (h <= 0) h = 480;
    if (bpp != 8 && bpp != 15 && bpp != 16 && bpp != 24 && bpp != 32)
        bpp = 32;
    if (S.screen && S.w == w && S.h == h && (S.vflags & SDL_OPENGL) == (flags & SDL_OPENGL) &&
        RD8(RD32(S.screen + 4) + 4) == bpp)
        return S.screen;
    close_screen(m);
    S.gwin = open_screen(m, w, h);
    S.w = w;
    S.h = h;
    S.vflags = flags;
    if (flags & SDL_OPENGL) {
        S.screen = make_surface(m, flags & (SDL_OPENGL | 0x80000000u | 0x40000000u), w, h, 32, 0, 0, 0, 0, 0, 0);
        if (!gl_attach(m, S.gwin, w, h)) {
            set_error(m, "No OpenGL context");
            close_screen(m);
            return 0;
        }
    } else
        S.screen = make_surface(m, flags & (0x80000000u | 0x40000000u | 1u), w, h, bpp, 0, 0, 0, 0, 0, 0);
    if (!S.keys)
        S.keys = qrx_mos_alloc(m, SDLK_LAST + 1, CLEAR);
    S.focus = 1;
    if (m->trace)
        qrx_mos_log(m, "powersdl: %dx%d %d bits%s, window %08x", w, h, bpp, (flags & SDL_OPENGL) ? " OpenGL" : "", S.gwin);
    return S.screen;
}

uint32_t S_SDL_GetVideoSurface(qrx_mos_t *m) { (void)m; return S.screen; }
uint32_t S_SDL_VideoModeOK(qrx_mos_t *m) { return R(6) ? R(6) : 32; }
uint32_t S_SDL_ListModes(qrx_mos_t *m) { (void)m; return 0xFFFFFFFFu; }

/* SDL_VideoInfo: flags 0, video_mem 4, vfmt 8, current_w 12, current_h 16 */
uint32_t S_SDL_GetVideoInfo(qrx_mos_t *m)
{
    if (!S.vinfo) {
        S.vinfo = qrx_mos_perm(m, 20, 4);
        S.vfmt = make_format(m, 32, 0, 0, 0, 0);
        WR32(S.vinfo, 0);
        WR32(S.vinfo + 4, 64 * 1024);
        WR32(S.vinfo + 8, S.vfmt);
    }
    WR32(S.vinfo + 12, S.screen ? S.w : 1920);
    WR32(S.vinfo + 16, S.screen ? S.h : 1080);
    return S.vinfo;
}
uint32_t S_SDL_VideoDriverName(qrx_mos_t *m)
{
    uint32_t b = R(4), n = R(5);
    if (b && n) {
        const char *s = "qrxmos";
        uint32_t k = (uint32_t)strlen(s) + 1u;
        qrx_mos_put(m, b, s, k < n ? k : n);
    }
    return b;
}

uint32_t S_SDL_WM_SetCaption(qrx_mos_t *m)
{
    char b[200];
    if (R(4)) {
        qrx_mos_str(m, R(4), b, sizeof(b));
        S.caption = qrx_mos_perm_str(m, b);
#if defined(__AROS__)
        if (S.gwin) {
            struct Window *w = (struct Window *)qrx_mos_gui_host_window(m, S.gwin);
            if (w)
                SetWindowTitles(w, (CONST_STRPTR)(m->mem + S.caption), (CONST_STRPTR)-1);
        }
#endif
    }
    return 0;
}
uint32_t S_SDL_WM_GetCaption(qrx_mos_t *m)
{
    if (R(4)) WR32(R(4), S.caption);
    if (R(5)) WR32(R(5), S.caption);
    return 0;
}
uint32_t S_SDL_WM_SetIcon(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_WM_GrabInput(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_WM_IconifyWindow(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_WM_ToggleFullScreen(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_ShowCursor(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S_SDL_WarpMouse(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_GetAppState(qrx_mos_t *m) { (void)m; return S.focus ? 7 : 1; }

uint32_t S_SDL_GL_SetAttribute(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_GL_GetAttribute(qrx_mos_t *m)
{
    /* SDL 1.2's SDL_GLattr: RED, GREEN, BLUE, ALPHA, BUFFER_SIZE, DOUBLEBUFFER, DEPTH_SIZE,
     * STENCIL_SIZE, ACCUM_*, STEREO, MULTISAMPLE*, ACCELERATED_VISUAL, SWAP_CONTROL */
    static const int v[] = { 8, 8, 8, 8, 32, 1, 24, 8, 0, 0, 0, 0, 0, 0, 0, 1, 0 };
    if (R(5))
        WR32(R(5), R(4) < sizeof(v) / sizeof(v[0]) ? (uint32_t)v[R(4)] : 0u);
    return 0;
}
uint32_t S_SDL_GL_LoadLibrary(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_GL_Lock(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_GL_Unlock(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_GL_UpdateRects(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_GL_SwapBuffers(qrx_mos_t *m)
{
    present_gl(m);
    pump(m);
    if (m->deadline_ms && qrx_mos_now_ms() >= m->deadline_ms)
        qrx_mos_stop(m, "time limit (--seconds)");
    return 0;
}

uint32_t S_SDL_Flip(qrx_mos_t *m)
{
    if (R(4) == S.screen && (S.vflags & SDL_OPENGL))
        return S_SDL_GL_SwapBuffers(m);
    present_surface(m, R(4));
    pump(m);
    return 0;
}
uint32_t S_SDL_UpdateRect(qrx_mos_t *m) { present_surface(m, R(4)); pump(m); return 0; }
uint32_t S_SDL_UpdateRects(qrx_mos_t *m) { present_surface(m, R(4)); pump(m); return 0; }

/* SDL_CreateRGBSurface(flags, w, h, depth, R, G, B, A) */
uint32_t S_SDL_CreateRGBSurface(qrx_mos_t *m)
{
    tgl_args_t a = SDL_ARGS(m, 4);
    uint32_t fl = tgl_i(&a), w = tgl_i(&a), h = tgl_i(&a), d = tgl_i(&a);
    uint32_t rm = tgl_i(&a), gm = tgl_i(&a), bm = tgl_i(&a), am = tgl_i(&a);
    return make_surface(m, fl & 0x00010001u, (int)w, (int)h, (int)d, rm, gm, bm, am, 0, 0);
}
/* SDL_CreateRGBSurfaceFrom(pixels, w, h, depth, pitch, R, G, B, A) */
uint32_t S_SDL_CreateRGBSurfaceFrom(qrx_mos_t *m)
{
    tgl_args_t a = SDL_ARGS(m, 4);
    uint32_t px = tgl_i(&a), w = tgl_i(&a), h = tgl_i(&a), d = tgl_i(&a), pitch = tgl_i(&a);
    uint32_t rm = tgl_i(&a), gm = tgl_i(&a), bm = tgl_i(&a), am = tgl_i(&a);
    return make_surface(m, 0, (int)w, (int)h, (int)d, rm, gm, bm, am, px, (int)pitch);
}
uint32_t S_SDL_FreeSurface(qrx_mos_t *m) { free_surface(m, R(4)); return 0; }
uint32_t S_SDL_LockSurface(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_UnlockSurface(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_UpperBlit(qrx_mos_t *m) { return (uint32_t)blit(m, R(4), R(5), R(6), R(7)); }
uint32_t S_SDL_LowerBlit(qrx_mos_t *m) { return (uint32_t)blit(m, R(4), R(5), R(6), R(7)); }

uint32_t S_SDL_FillRect(qrx_mos_t *m)
{
    uint32_t s = R(4), c = R(6), px;
    rect_t r, cl;
    int x, y, Bpp, pitch;
    if (!s || !(px = RD32(s + 20)))
        return (uint32_t)-1;
    if (R(5))
        rd_rect(m, R(5), &r);
    else {
        r.x = r.y = 0;
        r.w = (int)RD32(s + 8);
        r.h = (int)RD32(s + 12);
    }
    clip_of(m, s, &cl);
    if (!intersect(&r, &cl))
        return 0;
    if (R(5))
        wr_rect(m, R(5), &r);
    Bpp = RD8(RD32(s + 4) + 5);
    pitch = RD16(s + 16);
    for (y = 0; y < r.h; y++)
        for (x = 0; x < r.w; x++)
            wr_px(m, px + (uint32_t)((r.y + y) * pitch + (r.x + x) * Bpp), Bpp, c);
    return 0;
}

uint32_t S_SDL_SetClipRect(qrx_mos_t *m)
{
    uint32_t s = R(4);
    rect_t r, full;
    if (!s)
        return 0;
    full.x = full.y = 0;
    full.w = (int)RD32(s + 8);
    full.h = (int)RD32(s + 12);
    if (R(5)) {
        rd_rect(m, R(5), &r);
        if (!intersect(&r, &full)) {
            r.w = r.h = 0;
            wr_rect(m, s + 32, &r);
            return 0;
        }
    } else
        r = full;
    wr_rect(m, s + 32, &r);
    return 1;
}
uint32_t S_SDL_GetClipRect(qrx_mos_t *m)
{
    if (R(4) && R(5))
        qrx_mos_put(m, R(5), m->mem + R(4) + 32, 8);
    return 0;
}

uint32_t S_SDL_SetColorKey(qrx_mos_t *m)
{
    uint32_t s = R(4);
    if (!s)
        return (uint32_t)-1;
    if (R(5) & SDL_SRCCOLORKEY) {
        WR32(s, RD32(s) | SDL_SRCCOLORKEY);
        WR32(RD32(s + 4) + 32, R(6));
    } else
        WR32(s, RD32(s) & ~SDL_SRCCOLORKEY);
    return 0;
}
uint32_t S_SDL_SetAlpha(qrx_mos_t *m)
{
    uint32_t s = R(4);
    if (!s)
        return (uint32_t)-1;
    if (R(5) & SDL_SRCALPHA)
        WR32(s, RD32(s) | SDL_SRCALPHA);
    else
        WR32(s, RD32(s) & ~SDL_SRCALPHA);
    WR8(RD32(s + 4) + 36, R(6));
    return 0;
}

uint32_t S_SDL_MapRGB(qrx_mos_t *m)
{
    fmt_t f;
    uint8_t c[4] = { (uint8_t)R(5), (uint8_t)R(6), (uint8_t)R(7), 255 };
    get_format(m, R(4), &f);
    return pack(m, &f, c);
}
uint32_t S_SDL_MapRGBA(qrx_mos_t *m)
{
    fmt_t f;
    uint8_t c[4] = { (uint8_t)R(5), (uint8_t)R(6), (uint8_t)R(7), (uint8_t)R(8) };
    get_format(m, R(4), &f);
    return pack(m, &f, c);
}
uint32_t S_SDL_GetRGB(qrx_mos_t *m)
{
    fmt_t f;
    uint8_t c[4];
    get_format(m, R(5), &f);
    unpack(m, &f, R(4), c);
    if (R(6)) WR8(R(6), c[0]);
    if (R(7)) WR8(R(7), c[1]);
    if (R(8)) WR8(R(8), c[2]);
    return 0;
}
uint32_t S_SDL_GetRGBA(qrx_mos_t *m)
{
    tgl_args_t a = SDL_ARGS(m, 4);
    uint32_t px = tgl_i(&a), fm = tgl_i(&a), r = tgl_i(&a), g = tgl_i(&a), b = tgl_i(&a), al = tgl_i(&a);
    fmt_t f;
    uint8_t c[4];
    get_format(m, fm, &f);
    unpack(m, &f, px, c);
    if (r) WR8(r, c[0]);
    if (g) WR8(g, c[1]);
    if (b) WR8(b, c[2]);
    if (al) WR8(al, c[3]);
    return 0;
}

static uint32_t set_colors(qrx_mos_t *m, uint32_t s, uint32_t colors, uint32_t first, uint32_t n)
{
    uint32_t pal, i;
    if (!s || !(pal = RD32(RD32(s + 4))))
        return 0;
    for (i = 0; i < n && first + i < 256; i++) {
        WR8(RD32(pal + 4) + 4 * (first + i), RD8(colors + 4 * i));
        WR8(RD32(pal + 4) + 4 * (first + i) + 1, RD8(colors + 4 * i + 1));
        WR8(RD32(pal + 4) + 4 * (first + i) + 2, RD8(colors + 4 * i + 2));
    }
    return 1;
}
uint32_t S_SDL_SetColors(qrx_mos_t *m) { return set_colors(m, R(4), R(5), R(6), R(7)); }
uint32_t S_SDL_SetPalette(qrx_mos_t *m) { return set_colors(m, R(4), R(6), R(7), R(8)); }

uint32_t S_SDL_DisplayFormat(qrx_mos_t *m) { return convert(m, R(4), 32, 0xFF0000u, 0xFF00u, 0xFFu, 0); }
uint32_t S_SDL_DisplayFormatAlpha(qrx_mos_t *m)
{
    return convert(m, R(4), 32, 0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0xFF000000u);
}
uint32_t S_SDL_ConvertSurface(qrx_mos_t *m)
{
    uint32_t f = R(5);
    if (!f)
        return 0;
    return convert(m, R(4), RD8(f + 4), RD32(f + 16), RD32(f + 20), RD32(f + 24), RD32(f + 28));
}

/* events */
uint32_t S_SDL_PumpEvents(qrx_mos_t *m) { pump(m); return 0; }
uint32_t S_SDL_PollEvent(qrx_mos_t *m) { return (uint32_t)poll(m, R(4)); }
uint32_t S_SDL_WaitEvent(qrx_mos_t *m)
{
    while (!m->exited && !m->error[0]) {
        if (poll(m, R(4)))
            return 1;
        sleep_ms(m, 10);
    }
    return 0;
}
uint32_t S_SDL_PushEvent(qrx_mos_t *m)
{
    sdl_event_t e;
    qrx_mos_get(m, R(4), e.ev, 20);
    push(&e);
    return 0;
}
/* SDL_PeepEvents(events, n, action, mask): SDL_ADDEVENT 0, SDL_PEEKEVENT 1, SDL_GETEVENT 2 */
uint32_t S_SDL_PeepEvents(qrx_mos_t *m)
{
    uint32_t ev = R(4), n = R(5), act = R(6), mask = R(7), k = 0, i;
    if (act == 0) {
        for (i = 0; i < n; i++) {
            sdl_event_t e;
            qrx_mos_get(m, ev + 20 * i, e.ev, 20);
            push(&e);
        }
        return n;
    }
    pump(m);
    for (i = S.qh; i != S.qt && k < n; i = (i + 1u) % EVQ) {
        if (!(mask & (1u << S.q[i].ev[0])))
            continue;
        if (ev)
            qrx_mos_put(m, ev + 20 * k, S.q[i].ev, 20);
        k++;
        if (act == 2) {
            /* take it out of the queue */
            unsigned j;
            for (j = i; (j + 1u) % EVQ != S.qt; j = (j + 1u) % EVQ)
                S.q[j] = S.q[(j + 1u) % EVQ];
            S.qt = (S.qt + EVQ - 1u) % EVQ;
            i = (i + EVQ - 1u) % EVQ;
        }
    }
    return k;
}
uint32_t S_SDL_EventState(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S_SDL_SetEventFilter(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_GetKeyState(qrx_mos_t *m)
{
    if (!S.keys)
        S.keys = qrx_mos_alloc(m, SDLK_LAST + 1, CLEAR);
    if (R(4))
        WR32(R(4), SDLK_LAST);
    return S.keys;
}
uint32_t S_SDL_GetModState(qrx_mos_t *m) { (void)m; return S.mod; }
uint32_t S_SDL_SetModState(qrx_mos_t *m) { S.mod = R(4); return 0; }
uint32_t S_SDL_EnableKeyRepeat(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_EnableUNICODE(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_GetMouseState(qrx_mos_t *m)
{
    pump(m);
    if (R(4)) WR32(R(4), S.mx);
    if (R(5)) WR32(R(5), S.my);
    return S.buttons;
}
uint32_t S_SDL_GetRelativeMouseState(qrx_mos_t *m)
{
    if (R(4)) WR32(R(4), 0);
    if (R(5)) WR32(R(5), 0);
    return S.buttons;
}
uint32_t S_SDL_GetKeyName(qrx_mos_t *m)
{
    char b[16];
    uint32_t k = R(4);
    if (k >= 32 && k < 127)
        snprintf(b, sizeof(b), "%c", (char)k);
    else
        snprintf(b, sizeof(b), "key %u", k);
    return qrx_mos_perm_str(m, b);
}

/* no joysticks, no CD-ROM drives */
uint32_t S_SDL_NumJoysticks(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_JoystickOpen(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_JoystickOpened(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_JoystickClose(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_JoystickEventState(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_JoystickUpdate(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_CDNumDrives(qrx_mos_t *m) { (void)m; return 0; }

/* threads are not started; their locks are counted handles */
uint32_t S_SDL_CreateMutex(qrx_mos_t *m) { return qrx_mos_alloc(m, 16, CLEAR); }
uint32_t S_SDL_DestroyMutex(qrx_mos_t *m) { if (R(4)) qrx_mos_dealloc(m, R(4)); return 0; }
uint32_t S_SDL_mutexP(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_mutexV(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_CreateSemaphore(qrx_mos_t *m)
{
    uint32_t s = qrx_mos_alloc(m, 16, CLEAR);
    if (s)
        WR32(s, R(4));
    return s;
}
uint32_t S_SDL_DestroySemaphore(qrx_mos_t *m) { if (R(4)) qrx_mos_dealloc(m, R(4)); return 0; }
uint32_t S_SDL_SemPost(qrx_mos_t *m) { if (R(4)) WR32(R(4), RD32(R(4)) + 1); return 0; }
uint32_t S_SDL_SemTryWait(qrx_mos_t *m)
{
    if (R(4) && RD32(R(4))) {
        WR32(R(4), RD32(R(4)) - 1);
        return 0;
    }
    return 1;      /* SDL_MUTEX_TIMEDOUT */
}
uint32_t S_SDL_SemWait(qrx_mos_t *m) { S_SDL_SemTryWait(m); return 0; }
uint32_t S_SDL_SemWaitTimeout(qrx_mos_t *m) { return S_SDL_SemTryWait(m); }
uint32_t S_SDL_SemValue(qrx_mos_t *m) { return R(4) ? RD32(R(4)) : 0; }
uint32_t S_SDL_CreateCond(qrx_mos_t *m) { return qrx_mos_alloc(m, 16, CLEAR); }
uint32_t S_SDL_DestroyCond(qrx_mos_t *m) { if (R(4)) qrx_mos_dealloc(m, R(4)); return 0; }
uint32_t S_SDL_CondSignal(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_CondBroadcast(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_ThreadID(qrx_mos_t *m) { (void)m; return 1; }


/* CPU features of a G4 */
uint32_t S_SDL_HasAltiVec(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_HasMMX(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_HasRDTSC(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_Has3DNow(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_HasSSE(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_HasSSE2(qrx_mos_t *m) { (void)m; return 0; }

/* -------------------------------------------------------------------- powersdl_mixer.library */

/* Mix_Chunk: allocated 0, abuf 4, alen 8, volume 12. abuf holds the sound as 48 kHz stereo
 * 16-bit frames (the board's ring format); the channels below mix them into the ring whenever
 * the program comes by (events, swaps, delays), keeping MIX_LEAD frames queued. Music is one more
 * source in that mix: Mix_LoadMUS keeps the file on the host side (the guest's Mix_Music is a
 * 'QMUS' tag and an index), Mix_PlayMusic opens a decoder on it (qrx_vorbis.c for Ogg Vorbis,
 * qrx_mod.c for ProTracker modules) and mix_pump resamples what it gives to 48 kHz. */
#define MIX_CH 32
#define MIX_LEAD 4800u          /* 100 ms */
static struct {
    int open;
    int nch;
    int mastervol[MIX_CH];
    struct { uint32_t chunk; uint32_t pos; int loops; int paused; uint64_t until; } ch[MIX_CH];
} X = { 0, 8, { 0 }, { { 0, 0, 0, 0, 0 } } };

static uint32_t chunk(qrx_mos_t *m)
{
    uint32_t c = qrx_mos_alloc(m, 16, CLEAR);
    if (c) {
        WR32(c, 1);
        WR8(c + 12, 128);
    }
    return c;
}

static int chvol(int c)
{
    return X.mastervol[c] ? X.mastervol[c] - 1 : 128;
}

/* ------------------------------------------------------------ music */

#define MUS_MAX 64
#define MUS_TAG 0x514D5553u             /* 'QMUS' */
enum { MUS_NONE = 0, MUS_MOD = 3, MUS_OGG = 5 };
static struct { uint8_t *data; uint32_t size; int type; } mus[MUS_MAX];
static struct {
    int cur;                            /* mus[] index + 1 while music plays */
    int loops, paused, vol, fading;     /* fading: 0, 1 out, 2 in */
    uint64_t fade_t0, fade_ms;
    qrx_vorbis_t *ov;
    qrx_mod_t *md;
    int rate, chans;
    int16_t buf[2048 * 2];
    int bufn, bufpos, done;
    int16_t a[2], b[2];
    double t;
    uint32_t hook;
    int finished;                       /* the hook is due */
    unsigned long frames;
} MU = { 0, 0, 0, 128, 0, 0, 0, NULL, NULL, 0, 0, { 0 }, 0, 0, 0, { 0 }, { 0 }, 0, 0, 0, 0 };

static uint8_t *file_slurp(qrx_mos_t *m, uint32_t name, uint32_t *len);
static uint8_t *rw2_slurp(qrx_mos_t *m, uint32_t rw, uint32_t *len);

static void mus_close_src(void)
{
    qrx_vorbis_close(MU.ov);
    qrx_mod_close(MU.md);
    MU.ov = NULL;
    MU.md = NULL;
}

static int mus_open_src(int i)
{
    mus_close_src();
    MU.chans = 2;
    if (mus[i].type == MUS_OGG && (MU.ov = qrx_vorbis_open(mus[i].data, mus[i].size)))
        qrx_vorbis_info(MU.ov, &MU.chans, &MU.rate);
    else if (mus[i].type == MUS_MOD && (MU.md = qrx_mod_open(mus[i].data, mus[i].size, 48000)))
        MU.rate = 48000;
    else
        return 0;
    if (MU.rate <= 0)
        MU.rate = 48000;
    MU.bufn = MU.bufpos = 0;
    MU.done = 0;
    MU.t = 0;
    memset(MU.a, 0, sizeof(MU.a));
    memset(MU.b, 0, sizeof(MU.b));
    return 1;
}

static void mus_halt(int hook)
{
    if (MU.cur && qrx_mos_env_on("QRX_MOS_MIXLOG"))
        fprintf(stderr, "QRXMorphOS: music #%d %s after %lu frames\n", MU.cur - 1, hook ? "finished" : "stopped", MU.frames);
    if (MU.cur && hook && MU.hook)
        MU.finished = 1;
    MU.cur = 0;
    MU.paused = 0;
    MU.fading = 0;
    mus_close_src();
}

/* the next frame at the file's rate; 0 when the music is over (all loops played) */
static int mus_frame(int16_t *f)
{
    while (MU.bufpos >= MU.bufn) {
        int n = 0;
        if (!MU.done)
            n = MU.ov ? qrx_vorbis_read(MU.ov, MU.buf, 2048) : MU.md ? qrx_mod_read(MU.md, MU.buf, 2048) : 0;
        if (n > 0) {
            MU.bufn = n;
            MU.bufpos = 0;
            MU.frames += (unsigned long)n;
            break;
        }
        if (MU.loops == 0 || MU.done)
            return 0;
        if (MU.loops > 0)
            MU.loops--;
        if (MU.ov)
            qrx_vorbis_rewind(MU.ov);
        else if (MU.md)
            qrx_mod_rewind(MU.md);
        MU.done = 1;                    /* (until it gives something again) */
        n = MU.ov ? qrx_vorbis_read(MU.ov, MU.buf, 2048) : MU.md ? qrx_mod_read(MU.md, MU.buf, 2048) : 0;
        if (n <= 0)
            return 0;
        MU.done = 0;
        MU.bufn = n;
        MU.bufpos = 0;
    }
    f[0] = MU.buf[MU.bufpos * 2];
    f[1] = MU.buf[MU.bufpos * 2 + 1];
    MU.bufpos++;
    return 1;
}

/* the music into acc for n frames at 48 kHz; 0 when none plays */
static int mus_mix(int32_t (*acc)[2], uint32_t n)
{
    uint32_t i;
    int vol = MU.vol, end = 0;
    double step;
    if (!MU.cur || MU.paused || (!MU.ov && !MU.md))
        return 0;
    if (MU.fading) {
        uint64_t el = qrx_mos_now_ms() - MU.fade_t0;
        if (el >= MU.fade_ms) {
            if (MU.fading == 1) {
                mus_halt(1);
                return 0;
            }
            MU.fading = 0;
        } else
            vol = (int)(MU.fading == 1 ? vol * (MU.fade_ms - el) / MU.fade_ms : vol * el / MU.fade_ms);
    }
    step = MU.rate / 48000.0;
    for (i = 0; i < n && !end; i++) {
        while (MU.t >= 1.0) {
            MU.t -= 1.0;
            MU.a[0] = MU.b[0];
            MU.a[1] = MU.b[1];
            if (!mus_frame(MU.b)) {
                end = 1;
                break;
            }
        }
        acc[i][0] += (MU.a[0] + (int32_t)((MU.b[0] - MU.a[0]) * MU.t)) * vol >> 7;
        acc[i][1] += (MU.a[1] + (int32_t)((MU.b[1] - MU.a[1]) * MU.t)) * vol >> 7;
        MU.t += step;
    }
    if (end)
        mus_halt(1);
    return 1;
}

static uint32_t mus_new(qrx_mos_t *m, uint8_t *d, uint32_t n, const char *how)
{
    int i, type = MUS_NONE;
    uint32_t h;
    if (d && n >= 4 && !memcmp(d, "OggS", 4)) {
        qrx_vorbis_t *v = qrx_vorbis_open(d, n);
        type = v ? MUS_OGG : MUS_NONE;
        qrx_vorbis_close(v);
    } else if (d) {
        qrx_mod_t *p = qrx_mod_open(d, n, 48000);
        type = p ? MUS_MOD : MUS_NONE;
        qrx_mod_close(p);
    }
    if (qrx_mos_env_on("QRX_MOS_MIXLOG"))
        fprintf(stderr, "QRXMorphOS: Mix_LoadMUS%s %u bytes: %s\n", how, n,
                type == MUS_OGG ? "Ogg Vorbis" : type == MUS_MOD ? "module" : "not playable");
    if (!d)
        return 0;
    for (i = 0; i < MUS_MAX && mus[i].data; i++)
        ;
    if (i == MUS_MAX || !(h = qrx_mos_alloc(m, 16, CLEAR))) {
        free(d);
        return 0;
    }
    mus[i].data = d;
    mus[i].size = n;
    mus[i].type = type;
    WR32(h, MUS_TAG);
    WR32(h + 4, (uint32_t)i);
    return h;
}

static int mus_index(qrx_mos_t *m, uint32_t h)
{
    uint32_t i;
    if (!h || RD32(h) != MUS_TAG || (i = RD32(h + 4)) >= MUS_MAX || !mus[i].data)
        return -1;
    return (int)i;
}

static void mix_pump(qrx_mos_t *m);

static uint32_t mus_play(qrx_mos_t *m, uint32_t h, int32_t loops, int32_t fade_ms)
{
    int i = mus_index(m, h);
    mus_halt(0);
    if (i < 0 || !mus_open_src(i))
        return (uint32_t)-1;
    MU.cur = i + 1;
    MU.frames = 0;
    MU.loops = loops < 0 ? -1 : loops <= 1 ? 0 : loops - 1;
    MU.fading = fade_ms > 0 ? 2 : 0;
    MU.fade_t0 = qrx_mos_now_ms();
    MU.fade_ms = fade_ms > 0 ? (uint64_t)fade_ms : 0;
    MU.t = 1.0;                         /* (fetch the first frame) */
    if (qrx_mos_env_on("QRX_MOS_MIXLOG"))
        fprintf(stderr, "QRXMorphOS: Mix_PlayMusic #%d (%d Hz, %d ch) loops %d\n", i, MU.rate, MU.chans, (int)loops);
    mix_pump(m);
    return 0;
}

static void mus_free(qrx_mos_t *m, uint32_t h)
{
    int i = mus_index(m, h);
    if (i < 0)
        return;
    if (MU.cur == i + 1)
        mus_halt(0);
    free(mus[i].data);
    mus[i].data = NULL;
    WR32(h, 0);
    qrx_mos_dealloc(m, h);
}

static void mus_hook(qrx_mos_t *m)
{
    static int busy;
    if (MU.finished && !busy) {
        MU.finished = 0;
        if (MU.hook) {
            busy = 1;
            qrx_mos_call_ppc(m, MU.hook, NULL, 0);
            busy = 0;
        }
    }
}

static void mix_pump(qrx_mos_t *m)
{
    static uint32_t out[1024];
    int q, c;
    mus_hook(m);
    if (!X.open || (q = qrx_mos_ahi_raw_queued()) < 0)
        return;
    while ((uint32_t)q < MIX_LEAD) {
        uint32_t n = MIX_LEAD - (uint32_t)q, i, took;
        int32_t acc[1024][2];
        int any = 0;
        uint64_t now = qrx_mos_now_ms();
        if (n > 1024)
            n = 1024;
        memset(acc, 0, sizeof(acc[0]) * n);
        any = mus_mix(acc, n);
        for (c = 0; c < X.nch && c < MIX_CH; c++) {
            uint32_t ck = X.ch[c].chunk, buf, len;
            int vol;
            if (!ck || X.ch[c].paused)
                continue;
            if (X.ch[c].until && now >= X.ch[c].until) {
                X.ch[c].chunk = 0;
                continue;
            }
            buf = RD32(ck + 4);
            len = RD32(ck + 8) / 4u;
            vol = RD8(ck + 12) * chvol(c);              /* 0..128*128 */
            any = 1;
            for (i = 0; i < n; i++) {
                const uint8_t *f;
                if (X.ch[c].pos >= len) {
                    if (X.ch[c].loops == 0 || !len) {
                        X.ch[c].chunk = 0;
                        break;
                    }
                    if (X.ch[c].loops > 0)
                        X.ch[c].loops--;
                    X.ch[c].pos = 0;
                }
                f = m->mem + buf + X.ch[c].pos * 4u;
                acc[i][0] += (int16_t)((f[0] << 8) | f[1]) * vol >> 14;
                acc[i][1] += (int16_t)((f[2] << 8) | f[3]) * vol >> 14;
                X.ch[c].pos++;
            }
        }
        if (!any)
            return;                     /* nothing plays: let the ring run dry */
        for (i = 0; i < n; i++) {
            int32_t l = acc[i][0], r = acc[i][1];
            l = l > 32767 ? 32767 : l < -32768 ? -32768 : l;
            r = r > 32767 ? 32767 : r < -32768 ? -32768 : r;
            out[i] = ((uint32_t)(uint16_t)l << 16) | (uint16_t)r;
        }
        took = qrx_mos_ahi_raw_push(out, n);
        if (took < n)
            return;
        q += (int)took;
    }
}

/* a RIFF WAVE (PCM 8/16 bit, mono/stereo, any rate) into a chunk of 48 kHz stereo frames */
static uint32_t wav_chunk(qrx_mos_t *m, const uint8_t *d, uint32_t size)
{
    uint32_t p = 12, rate = 0, chans = 0, bits = 0, fmt = 0, data = 0, dlen = 0, frames, outn, i, c;
    if (size < 12 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4))
        return 0;
    while (p + 8 <= size) {
        uint32_t len = d[p + 4] | d[p + 5] << 8 | d[p + 6] << 16 | (uint32_t)d[p + 7] << 24;
        if (!memcmp(d + p, "fmt ", 4) && len >= 16 && p + 24 <= size) {
            fmt = d[p + 8] | d[p + 9] << 8;
            chans = d[p + 10] | d[p + 11] << 8;
            rate = d[p + 12] | d[p + 13] << 8 | d[p + 14] << 16 | (uint32_t)d[p + 15] << 24;
            bits = d[p + 22] | d[p + 23] << 8;
        } else if (!memcmp(d + p, "data", 4)) {
            data = p + 8;
            dlen = len > size - data ? size - data : len;
            break;
        }
        p += 8 + len + (len & 1);
    }
    if (fmt != 1 || !data || !rate || (chans != 1 && chans != 2) || (bits != 8 && bits != 16))
        return 0;
    frames = dlen / (chans * bits / 8);
    outn = (uint32_t)((uint64_t)frames * 48000u / rate);
    if (!outn || !(c = chunk(m)))
        return 0;
    {
        uint32_t buf = qrx_mos_alloc(m, outn * 4u, 0);
        if (!buf) {
            qrx_mos_dealloc(m, c);
            return 0;
        }
        for (i = 0; i < outn; i++) {
            uint32_t s = (uint32_t)((uint64_t)i * rate / 48000u);
            const uint8_t *f = d + data + s * chans * (bits / 8);
            int16_t l, r;
            if (bits == 8) {
                l = (int16_t)((f[0] - 128) << 8);
                r = chans == 2 ? (int16_t)((f[1] - 128) << 8) : l;
            } else {
                l = (int16_t)(f[0] | f[1] << 8);
                r = chans == 2 ? (int16_t)(f[2] | f[3] << 8) : l;
            }
            WR16(buf + i * 4u, (uint16_t)l);
            WR16(buf + i * 4u + 2, (uint16_t)r);
        }
        WR32(c + 4, buf);
        WR32(c + 8, outn * 4u);
    }
    return c;
}

uint32_t S_Mix_OpenAudio(qrx_mos_t *m) { (void)m; X.open = 1; return 0; }
uint32_t S_Mix_CloseAudio(qrx_mos_t *m) { (void)m; X.open = 0; memset(X.ch, 0, sizeof(X.ch)); mus_halt(0); return 0; }
uint32_t S_Mix_AllocateChannels(qrx_mos_t *m)
{
    if ((int32_t)R(3) >= 0)
        X.nch = R(3) > MIX_CH ? MIX_CH : (int)R(3);
    return (uint32_t)X.nch;
}
uint32_t S_Mix_QuerySpec(qrx_mos_t *m)
{
    if (R(3)) WR32(R(3), 48000);
    if (R(4)) WR16(R(4), 0x9010);       /* AUDIO_S16MSB */
    if (R(5)) WR32(R(5), 2);
    return 1;
}
uint32_t S_Mix_LoadWAV_RW(qrx_mos_t *m)
{
    uint32_t rw = R(3), freesrc = R(4), c = 0, tmp;
    int end;
    if (!rw)
        return 0;
    end = rw_seek(m, rw, 0, 2);
    if (end > 0 && end < (64 << 20) && rw_seek(m, rw, 0, 0) == 0 && (tmp = qrx_mos_alloc(m, (uint32_t)end, 0))) {
        int got = rw_read(m, rw, tmp, 1, (uint32_t)end);
        if (got > 0)
            c = wav_chunk(m, m->mem + tmp, (uint32_t)got);
        qrx_mos_dealloc(m, tmp);
    }
    if (qrx_mos_env_on("QRX_MOS_MIXLOG"))
        fprintf(stderr, "QRXMorphOS: Mix_LoadWAV_RW %d bytes: %s\n", end, c ? "WAVE" : "not a WAVE");
    if (freesrc)
        rw_close(m, rw);
    return c ? c : chunk(m);            /* (an empty chunk for what is not a WAVE) */
}
uint32_t S_Mix_LoadMUS(qrx_mos_t *m)
{
    uint32_t n;
    uint8_t *d = file_slurp(m, R(3), &n);
    return mus_new(m, d, n, "");
}
uint32_t S_Mix_LoadMUS_RW(qrx_mos_t *m)
{
    uint32_t rw = R(3), tmp;
    uint8_t *d = NULL;
    int end, got = 0;
    if (!rw)
        return 0;
    end = rw_seek(m, rw, 0, 2);
    if (end > 0 && end < (64 << 20) && rw_seek(m, rw, 0, 0) == 0 && (tmp = qrx_mos_alloc(m, (uint32_t)end, 0))) {
        got = rw_read(m, rw, tmp, 1, (uint32_t)end);
        if (got > 0 && (d = (uint8_t *)malloc((size_t)got)))
            memcpy(d, m->mem + tmp, (size_t)got);
        qrx_mos_dealloc(m, tmp);
    }
    return mus_new(m, d, got > 0 ? (uint32_t)got : 0, "_RW");
}
uint32_t S_Mix_QuickLoad_WAV(qrx_mos_t *m) { return chunk(m); }
uint32_t S_Mix_QuickLoad_RAW(qrx_mos_t *m) { return chunk(m); }
uint32_t S_Mix_FreeChunk(qrx_mos_t *m)
{
    int c;
    if (!R(3))
        return 0;
    for (c = 0; c < MIX_CH; c++)
        if (X.ch[c].chunk == R(3))
            X.ch[c].chunk = 0;
    if (RD32(R(3) + 4))
        qrx_mos_dealloc(m, RD32(R(3) + 4));
    qrx_mos_dealloc(m, R(3));
    return 0;
}
uint32_t S_Mix_FreeMusic(qrx_mos_t *m) { mus_free(m, R(3)); return 0; }
static uint32_t play(qrx_mos_t *m, int32_t ch, uint32_t ck, int32_t loops, int32_t ticks)
{
    if (!ck)
        return (uint32_t)-1;
    if (ch < 0) {
        for (ch = 0; ch < X.nch && X.ch[ch].chunk; ch++)
            ;
        if (ch == X.nch)
            return (uint32_t)-1;          /* (SDL_mixer: "No free channels available") */
    }
    if (ch >= MIX_CH)
        return (uint32_t)-1;
    X.ch[ch].chunk = ck;
    X.ch[ch].pos = 0;
    X.ch[ch].loops = loops;
    X.ch[ch].paused = 0;
    X.ch[ch].until = ticks > 0 ? qrx_mos_now_ms() + (uint64_t)ticks : 0;
    if (qrx_mos_env_on("QRX_MOS_MIXLOG"))
        fprintf(stderr, "QRXMorphOS: Mix_PlayChannel %d chunk %08x (%u bytes) loops %d, ring %d\n", (int)ch, ck,
                RD32(ck + 8), (int)loops, qrx_mos_ahi_raw_queued());
    mix_pump(m);
    return (uint32_t)ch;
}
uint32_t S_Mix_PlayChannelTimed(qrx_mos_t *m) { return play(m, (int32_t)R(3), R(4), (int32_t)R(5), (int32_t)R(6)); }
uint32_t S_Mix_FadeInChannelTimed(qrx_mos_t *m) { return play(m, (int32_t)R(3), R(4), (int32_t)R(5), (int32_t)R(7)); }
uint32_t S_Mix_PlayMusic(qrx_mos_t *m) { return mus_play(m, R(3), (int32_t)R(4), 0); }
uint32_t S_Mix_FadeInMusic(qrx_mos_t *m) { return mus_play(m, R(3), (int32_t)R(4), (int32_t)R(5)); }
uint32_t S_Mix_FadeInMusicPos(qrx_mos_t *m) { return mus_play(m, R(3), (int32_t)R(4), (int32_t)R(5)); }
uint32_t S_Mix_Volume(qrx_mos_t *m)
{
    int32_t ch = (int32_t)R(3), v = (int32_t)R(4), c, old;
    if (ch >= MIX_CH)
        return 0;
    old = chvol(ch < 0 ? 0 : ch);
    if (v >= 0)
        for (c = ch < 0 ? 0 : ch; c < (ch < 0 ? MIX_CH : ch + 1); c++)
            X.mastervol[c] = (v > 128 ? 128 : v) + 1;
    return (uint32_t)old;
}
uint32_t S_Mix_VolumeChunk(qrx_mos_t *m)
{
    uint32_t old;
    if (!R(3))
        return 0;
    old = RD8(R(3) + 12);
    if ((int32_t)R(4) >= 0)
        WR8(R(3) + 12, R(4) > 128 ? 128 : R(4));
    return old;
}
uint32_t S_Mix_VolumeMusic(qrx_mos_t *m)
{
    int old = MU.vol;
    if ((int32_t)R(3) >= 0 && qrx_mos_env_on("QRX_MOS_MIXLOG"))
        fprintf(stderr, "QRXMorphOS: Mix_VolumeMusic %d\n", (int)R(3));
    if ((int32_t)R(3) >= 0)
        MU.vol = R(3) > 128 ? 128 : (int)R(3);
    return (uint32_t)old;
}
static void each(int32_t ch, int what)
{
    int c;
    for (c = ch < 0 ? 0 : ch; c < MIX_CH && c < (ch < 0 ? MIX_CH : ch + 1); c++)
        if (what == 0)
            X.ch[c].chunk = 0;
        else
            X.ch[c].paused = what == 1;
}
uint32_t S_Mix_HaltChannel(qrx_mos_t *m) { each((int32_t)R(3), 0); return 0; }
uint32_t S_Mix_HaltGroup(qrx_mos_t *m) { (void)m; each(-1, 0); return 0; }
uint32_t S_Mix_HaltMusic(qrx_mos_t *m)
{
    if (qrx_mos_env_on("QRX_MOS_MIXLOG"))
        fprintf(stderr, "QRXMorphOS: Mix_HaltMusic\n");
    mus_halt(1);
    mus_hook(m);
    return 0;
}
uint32_t S_Mix_ExpireChannel(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_Mix_FadeOutChannel(qrx_mos_t *m) { each((int32_t)R(3), 0); return 1; }
uint32_t S_Mix_FadeOutGroup(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_Mix_FadeOutMusic(qrx_mos_t *m)
{
    if (qrx_mos_env_on("QRX_MOS_MIXLOG"))
        fprintf(stderr, "QRXMorphOS: Mix_FadeOutMusic %d\n", (int)R(3));
    if (!MU.cur)
        return 0;
    if ((int32_t)R(3) <= 0) {
        mus_halt(1);
        mus_hook(m);
        return 1;
    }
    MU.fading = 1;
    MU.fade_t0 = qrx_mos_now_ms();
    MU.fade_ms = R(3);
    return 1;
}
uint32_t S_Mix_FadingMusic(qrx_mos_t *m) { (void)m; return MU.cur ? (uint32_t)MU.fading : 0; }
uint32_t S_Mix_FadingChannel(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_Mix_Pause(qrx_mos_t *m) { each((int32_t)R(3), 1); return 0; }
uint32_t S_Mix_Resume(qrx_mos_t *m) { each((int32_t)R(3), 2); return 0; }
uint32_t S_Mix_Paused(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_Mix_PauseMusic(qrx_mos_t *m) { (void)m; MU.paused = 1; return 0; }
uint32_t S_Mix_ResumeMusic(qrx_mos_t *m) { (void)m; MU.paused = 0; mix_pump(m); return 0; }
uint32_t S_Mix_RewindMusic(qrx_mos_t *m)
{
    (void)m;
    if (MU.cur) {
        if (MU.ov)
            qrx_vorbis_rewind(MU.ov);
        if (MU.md)
            qrx_mod_rewind(MU.md);
        MU.bufn = MU.bufpos = 0;
        MU.done = 0;
    }
    return 0;
}
uint32_t S_Mix_PausedMusic(qrx_mos_t *m) { (void)m; return MU.cur && MU.paused; }
uint32_t S_Mix_Playing(qrx_mos_t *m)
{
    int32_t ch = (int32_t)R(3);
    int c, n = 0;
    if (ch >= 0)
        return ch < MIX_CH && X.ch[ch].chunk ? 1 : 0;
    for (c = 0; c < MIX_CH; c++)
        n += X.ch[c].chunk != 0;
    return (uint32_t)n;
}
uint32_t S_Mix_PlayingMusic(qrx_mos_t *m) { mix_pump(m); return MU.cur != 0; }
uint32_t S_Mix_ReserveChannels(qrx_mos_t *m) { return R(3); }
uint32_t S_Mix_GroupChannel(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S_Mix_GroupChannels(qrx_mos_t *m) { return R(4) - R(3) + 1; }
uint32_t S_Mix_GroupAvailable(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_Mix_GroupCount(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_Mix_GroupOldest(qrx_mos_t *m) { (void)m; return (uint32_t)-1; }
uint32_t S_Mix_GroupNewer(qrx_mos_t *m) { (void)m; return (uint32_t)-1; }
/* Mix_HookMusic(fn, arg): a program's own music generator is not called (NULL takes it back) */
uint32_t S_Mix_HookMusic(qrx_mos_t *m)
{
    static int told;
    if (R(3) && !told++)
        qrx_mos_log(m, "powersdl_mixer: Mix_HookMusic with a function: not played");
    return 0;
}
uint32_t S_Mix_HookMusicFinished(qrx_mos_t *m) { MU.hook = R(3); return 0; }
uint32_t S_Mix_ChannelFinished(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_Mix_SetPanning(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S_Mix_SetPosition(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S_Mix_SetDistance(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S_Mix_SetReverseStereo(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S_Mix_GetMusicType(qrx_mos_t *m)
{
    int i = mus_index(m, R(3));
    return R(3) ? (i < 0 ? MUS_NONE : (uint32_t)mus[i].type) : MU.cur ? (uint32_t)mus[MU.cur - 1].type : MUS_NONE;
}
uint32_t S_Mix_SetMusicCMD(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_Mix_SetMusicPosition(qrx_mos_t *m) { (void)m; return 0; }

/* -------------------------------------------------------------------------- tinygl.library */

uint32_t S_GLInit(qrx_mos_t *m)
{
    return new_glc(m);
}
uint32_t S_GLClose(qrx_mos_t *m)
{
    if (R(3) && R(3) != S.glc)
        qrx_mos_dealloc(m, R(3));
    return 0;
}
uint32_t S_TGLGetContexts(qrx_mos_t *m) { (void)m; return 0; }

/* GLAInitializeContextWindowed(context, window): the window's inner size */
uint32_t S_GLAInitializeContextWindowed(qrx_mos_t *m)
{
    uint32_t gw = R(4);
    int w = 640, h = 480;
    if (gw) {
        w = (int16_t)RD16(gw + 8) - RD8(gw + 54) - RD8(gw + 56);
        h = (int16_t)RD16(gw + 10) - RD8(gw + 55) - RD8(gw + 57);
        if (w < 1) w = 1;
        if (h < 1) h = 1;
    }
    S.glbm = NULL;
    return gl_attach(m, gw, w, h) ? 1 : 0;
}
/* GLAInitializeContextBitMap(context, bitmap): drawn off screen into the program's bitmap (Modulo
 * of Papio-3D blits it into its view); the picture goes into the bitmap at glFlush and
 * GLASwapBuffers */
uint32_t S_GLAInitializeContextBitMap(qrx_mos_t *m)
{
#if defined(__AROS__)
    struct BitMap *bm = (struct BitMap *)qrx_mos_gui_host_of(m, R(4), 3);
    int w, h;
    if (!bm)
        return 0;
    w = (int)GetBitMapAttr(bm, BMA_WIDTH);
    h = (int)GetBitMapAttr(bm, BMA_HEIGHT);
    if (w < 1 || h < 1 || !gl_attach(m, 0, w, h))
        return 0;
    S.glbm = bm;
    return 1;
#else
    (void)m;
    return 0;
#endif
}
uint32_t S_GLADestroyContextBitMap(qrx_mos_t *m) { (void)m; gl_detach(); return 0; }
#if defined(__AROS__)
void qgl_glFlush(void);
void qgl_glFinish(void);
#endif
uint32_t S_glFinish(qrx_mos_t *m)
{
#if defined(__AROS__)
    qgl_glFinish();
    if (S.glbm)
        present_gl(m);
#endif
    (void)m;
    return 0;
}
uint32_t S_glFlush(qrx_mos_t *m)
{
#if defined(__AROS__)
    qgl_glFlush();
    if (S.glbm)
        present_gl(m);
#endif
    (void)m;
    return 0;
}
uint32_t S_GLAInitializeContextScreen(qrx_mos_t *m)
{
    (void)m;
    qrx_mos_log(m, "tinygl: GLAInitializeContextScreen is not supported (a window is)");
    return 0;
}
uint32_t S_GLADestroyContextWindowed(qrx_mos_t *m) { (void)m; gl_detach(); return 0; }
uint32_t S_GLASwapBuffers(qrx_mos_t *m)
{
    present_gl(m);
    if (m->deadline_ms && qrx_mos_now_ms() >= m->deadline_ms)
        qrx_mos_stop(m, "time limit (--seconds)");
    return 0;
}

uint32_t S_glGetString(qrx_mos_t *m)
{
    static const char *const v[4] = { "QRX OS One", "TinyGL on the GL door", "1.1 TinyGL (QRXMorphOS)", "" };
    unsigned i;
    switch (R(4)) {
    case 0x1F00: i = 0; break;
    case 0x1F01: i = 1; break;
    case 0x1F02: i = 2; break;
    default: i = 3; break;
    }
    if (!S.strs[i])
        S.strs[i] = qrx_mos_perm_str(m, v[i]);
    return S.strs[i];
}
uint32_t S_glIndexi(qrx_mos_t *m) { (void)m; return 0; }

#if defined(__AROS__)
uint32_t S_glViewportOld(qrx_mos_t *m)
{
    tgl_args_t a = TGL_ARGS(m);
    double x = tgl_f(&a), y = tgl_f(&a), w = tgl_f(&a), h = tgl_f(&a);
    qgl_glViewport((int)x, (int)y, (int)w, (int)h);
    return 0;
}
uint32_t S_gluPerspective(qrx_mos_t *m)
{
    tgl_args_t a = TGL_ARGS(m);
    double f = tgl_f(&a), asp = tgl_f(&a), n = tgl_f(&a), fa = tgl_f(&a);
    gluPerspective(f, asp, n, fa);
    return 0;
}
uint32_t S_gluLookAt(qrx_mos_t *m)
{
    tgl_args_t a = TGL_ARGS(m);
    double v[9];
    int i;
    for (i = 0; i < 9; i++)
        v[i] = tgl_f(&a);
    gluLookAt(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8]);
    return 0;
}
uint32_t S_gluPickMatrix(qrx_mos_t *m)
{
    tgl_args_t a = TGL_ARGS(m);
    double x = tgl_f(&a), y = tgl_f(&a), dx = tgl_f(&a), dy = tgl_f(&a);
    const int *vp = (const int *)tgl_p(&a);
    gluPickMatrix(x, y, dx, dy, vp);
    return 0;
}
#else
/* no GL here: the GL functions do nothing */
uint32_t S_glViewportOld(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_gluPerspective(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_gluLookAt(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_gluPickMatrix(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_glGenLists(qrx_mos_t *m)
{
    static uint32_t next = 1;
    uint32_t r = next;
    next += R(4);
    return r;
}
uint32_t S_glGenTextures(qrx_mos_t *m)
{
    static uint32_t next = 1;
    uint32_t i;
    for (i = 0; i < R(4) && R(5); i++)
        WR32(R(5) + 4 * i, next++);
    return 0;
}
/* (GL_UNPACK_ALIGNMENT and the like 1, everything else 0) */
uint32_t S_glGetIntegerv(qrx_mos_t *m)
{
    if (R(5))
        WR32(R(5), R(4) == 0x0CF5 || R(4) == 0x0D05 ? 1 : R(4) == 0x0D33 ? 2048 : 0);
    return 0;
}
uint32_t S_glGetFloatv(qrx_mos_t *m)
{
    uint32_t i;
    for (i = 0; i < 16 && R(5); i++)
        WR32(R(5) + 4 * i, 0);
    return 0;
}
#endif

/* --------------------------------------------------------------------------- sdl2.library */

/* MorphOS' SDL2 port (sdl2.library 53): the vectors of its sdl2_lib.fd, the base in r12 and the
 * arguments from r3 on (SDL_InitTGL, SDL_InitTGL2, SDL_SetExitPointer: the base in r3). One
 * window; events in SDL2's layout from the same IntuiMessages as above; the 2D renderer draws
 * into a host frame (textures are host ARGB copies) that RenderPresent writes to the window;
 * OpenGL goes through the GL door like powersdl's; the audio device calls the program's
 * callback whenever the program comes by and mixes its frames into the board's audio ring. */

const qrx_mos_libdef_t qrx_mos_sdl2_lib = {
    "sdl2.library", 53, 30, 256, sdl2_funcs, sizeof(sdl2_funcs) / sizeof(sdl2_funcs[0])
};

#define SDL2_WINDOW_FULLSCREEN 0x1u
#define SDL2_WINDOW_OPENGL 0x2u
#define SDL2_WINDOW_SHOWN 0x4u
#define SDL2_WINDOW_INPUT_FOCUS 0x200u
#define SDL2_WINDOW_MOUSE_FOCUS 0x400u
#define PF_ARGB8888 0x16362004u
#define PF_RGB888 0x16161804u
#define PF_RGBA8888 0x16462004u
#define PF_ABGR8888 0x16762004u
#define PF_BGRA8888 0x16862004u
#define PF_RGB565 0x15151002u
#define PF_RGB555 0x15131502u
#define PF_ARGB1555 0x15331002u
#define PF_RGB24 0x17101803u
#define PF_BGR24 0x17401803u
#define NTEX 128

typedef struct {
    uint32_t g;                 /* the guest handle */
    uint32_t fmt;
    int w, h;
    uint32_t *px;               /* 0xAARRGGBB */
    int blend;
    uint8_t mod[4];             /* color and alpha modulation */
    uint32_t lock;              /* SDL_LockTexture: the guest buffer, its rectangle */
    int lx, ly, lw, lh;
} tex2_t;

static struct {
    uint32_t glc_var, tgl_var;  /* the program's __tglContext and TinyGLBase (SDL_InitTGL) */
    uint32_t win;               /* the SDL_Window (guest handle), its window and size */
    int ww, wh;
    uint32_t wflags;
    uint32_t glctx;
    uint32_t ren;               /* the renderer, its frame and logical size */
    uint32_t *frame;
    int fw, fh, lw, lh;
    uint8_t dc[4];
    tex2_t tex[NTEX];
    int aopen, apaused;         /* the audio device */
    uint32_t cb, ud, freq, afmt, ach, asamples, abuf, alen;
    double aphase;
    uint32_t err;
    uint64_t t0;
    uint32_t hints[32][2];      /* name, value (guest strings) */
    unsigned nhints;
} T;

#define R12ARG(n) R(3 + (n))

/* SDL2 events: type 0, timestamp 4, windowID 8 */
static void ev2_head(sdl_event_t *e, uint32_t type)
{
    uint32_t ts;
    memset(e, 0, sizeof(*e));
    if (!T.t0)
        T.t0 = qrx_mos_now_ms();
    ts = (uint32_t)(qrx_mos_now_ms() - T.t0);
    e->ev[0] = (uint8_t)(type >> 24); e->ev[1] = (uint8_t)(type >> 16); e->ev[2] = (uint8_t)(type >> 8); e->ev[3] = (uint8_t)type;
    e->ev[4] = (uint8_t)(ts >> 24); e->ev[5] = (uint8_t)(ts >> 16); e->ev[6] = (uint8_t)(ts >> 8); e->ev[7] = (uint8_t)ts;
    e->ev[11] = 1;
}

static void be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

/* the SDL_Scancode (USB HID usage) of an Amiga raw key */
static uint32_t scancode(unsigned raw)
{
    static const uint8_t row1[] = { 53, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 45, 46, 49 },
        row2[] = { 20, 26, 8, 21, 23, 28, 24, 12, 18, 19, 47, 48 },
        row3[] = { 4, 22, 7, 9, 10, 11, 13, 14, 15, 51, 52 },
        row4[] = { 29, 27, 6, 25, 5, 17, 16, 54, 55, 56 };
    if (raw <= 0x0D) return row1[raw];
    if (raw >= 0x10 && raw <= 0x1B) return row2[raw - 0x10];
    if (raw >= 0x20 && raw <= 0x2A) return row3[raw - 0x20];
    if (raw >= 0x31 && raw <= 0x3A) return row4[raw - 0x31];
    if (raw >= 0x50 && raw <= 0x59) return 58 + (raw - 0x50);
    switch (raw) {
    case 0x0F: return 98;
    case 0x1D: return 89; case 0x1E: return 90; case 0x1F: return 91;
    case 0x2D: return 92; case 0x2E: return 93; case 0x2F: return 94;
    case 0x3D: return 95; case 0x3E: return 96; case 0x3F: return 97;
    case 0x3C: return 99; case 0x5C: return 84; case 0x5D: return 85; case 0x4A: return 86; case 0x5E: return 87;
    case 0x43: return 88;
    case 0x40: return 44; case 0x41: return 42; case 0x42: return 43; case 0x44: return 40; case 0x45: return 41;
    case 0x46: return 76;
    case 0x4C: return 82; case 0x4D: return 81; case 0x4E: return 79; case 0x4F: return 80;
    case 0x5F: return 117;
    case 0x60: return 225; case 0x61: return 229; case 0x62: return 57; case 0x63: return 224;
    case 0x64: return 226; case 0x65: return 230; case 0x66: return 227; case 0x67: return 231;
    case 0x6B: return 118;
    }
    return 0;
}

static __attribute__((unused)) void ev2_key(int up, unsigned raw, uint32_t sym)
{
    sdl_event_t e;
    uint32_t sc = scancode(raw);
    ev2_head(&e, up ? 0x301u : 0x300u);
    e.ev[12] = up ? 0 : 1;
    be32(e.ev + 16, sc);
    be32(e.ev + 20, sym < 128 ? sym : (sc | 0x40000000u));
    e.ev[24] = (uint8_t)(S.mod >> 8);
    e.ev[25] = (uint8_t)S.mod;
    push(&e);
}

/* window coordinates to the renderer's logical ones */
static void logical(int *x, int *y)
{
    if (T.ren && T.lw > 0 && T.lh > 0 && T.ww > 0 && T.wh > 0) {
        double sx = (double)T.ww / T.lw, sy = (double)T.wh / T.lh, sc = sx < sy ? sx : sy;
        int ox = (int)((T.ww - T.lw * sc) / 2), oy = (int)((T.wh - T.lh * sc) / 2);
        *x = (int)((*x - ox) / sc);
        *y = (int)((*y - oy) / sc);
    }
}

static __attribute__((unused)) void ev2_motion(int x, int y, int dx, int dy)
{
    sdl_event_t e;
    ev2_head(&e, 0x400u);
    logical(&x, &y);
    be32(e.ev + 16, S.buttons);
    be32(e.ev + 20, (uint32_t)x);
    be32(e.ev + 24, (uint32_t)y);
    be32(e.ev + 28, (uint32_t)dx);
    be32(e.ev + 32, (uint32_t)dy);
    push(&e);
}

static __attribute__((unused)) void ev2_button(int up, unsigned b, int x, int y)
{
    sdl_event_t e;
    ev2_head(&e, up ? 0x402u : 0x401u);
    logical(&x, &y);
    e.ev[16] = (uint8_t)b;
    e.ev[17] = up ? 0 : 1;
    e.ev[18] = 1;
    be32(e.ev + 20, (uint32_t)x);
    be32(e.ev + 24, (uint32_t)y);
    push(&e);
}

static __attribute__((unused)) void ev2_quit(void)
{
    sdl_event_t e;
    ev2_head(&e, 0x200u);
    e.ev[12] = 14;                      /* SDL_WINDOWEVENT_CLOSE */
    push(&e);
    ev2_head(&e, 0x100u);               /* SDL_QUIT */
    push(&e);
}

static __attribute__((unused)) void ev2_focus(int in)
{
    sdl_event_t e;
    ev2_head(&e, 0x200u);
    e.ev[12] = in ? 12 : 13;            /* SDL_WINDOWEVENT_FOCUS_GAINED / _LOST */
    push(&e);
}

static void set_error2(qrx_mos_t *m, const char *s)
{
    set_error(m, s);
}

/* ------------------------------------------------------------------- startup, init, errors */

uint32_t S2_SDL_InitTGL(qrx_mos_t *m)
{
    T.glc_var = R(4);
    T.tgl_var = R(5);
    return 0;
}
uint32_t S2_SDL_InitTGL2(qrx_mos_t *m) { return S2_SDL_InitTGL(m); }
uint32_t S2_SDL_SetExitPointer(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_Init(qrx_mos_t *m) { (void)m; S.v2 = 1; if (!T.t0) T.t0 = qrx_mos_now_ms(); return 0; }
uint32_t S2_SDL_InitSubSystem(qrx_mos_t *m) { return S2_SDL_Init(m); }
uint32_t S2_SDL_QuitSubSystem(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_WasInit(qrx_mos_t *m) { return R(3) ? R(3) : 0x7231u; }
uint32_t S2_SDL_SetMainReady(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_GetPlatform(qrx_mos_t *m)
{
    if (!T.err)
        T.err = qrx_mos_perm_str(m, "MorphOS");
    return T.err;
}
uint32_t S2_SDL_GetError(qrx_mos_t *m)
{
    if (!S.err)
        set_error(m, "");
    return S.err;
}
uint32_t S2_SDL_ClearError(qrx_mos_t *m) { set_error(m, ""); return 0; }
uint32_t S2_SDL_SetHint(qrx_mos_t *m)
{
    char n[128];
    unsigned i;
    qrx_mos_str(m, R(3), n, sizeof(n));
    for (i = 0; i < T.nhints; i++) {
        char k[128];
        qrx_mos_str(m, T.hints[i][0], k, sizeof(k));
        if (!strcmp(k, n))
            break;
    }
    if (i == T.nhints) {
        if (T.nhints == 32)
            return 0;
        T.hints[T.nhints][0] = qrx_mos_perm_str(m, n);
        T.nhints++;
    }
    {
        char v[256];
        qrx_mos_str(m, R(4), v, sizeof(v));
        T.hints[i][1] = qrx_mos_perm_str(m, v);
    }
    return 1;
}
uint32_t S2_SDL_SetHintWithPriority(qrx_mos_t *m) { return S2_SDL_SetHint(m); }
uint32_t S2_SDL_GetHint(qrx_mos_t *m)
{
    char n[128];
    unsigned i;
    qrx_mos_str(m, R(3), n, sizeof(n));
    for (i = 0; i < T.nhints; i++) {
        char k[128];
        qrx_mos_str(m, T.hints[i][0], k, sizeof(k));
        if (!strcmp(k, n))
            return T.hints[i][1];
    }
    return 0;
}

/* --------------------------------------------------------------------- memory and strings */

uint32_t S2_SDL_malloc(qrx_mos_t *m) { return qrx_mos_alloc(m, R(3) ? R(3) : 1, 0); }
uint32_t S2_SDL_calloc(qrx_mos_t *m) { uint32_t n = R(3) * R(4); return qrx_mos_alloc(m, n ? n : 1, CLEAR); }
uint32_t S2_SDL_free(qrx_mos_t *m) { if (R(3)) qrx_mos_dealloc(m, R(3)); return 0; }
uint32_t S2_SDL_realloc(qrx_mos_t *m)
{
    uint32_t old = R(3), n = R(4), p, have;
    if (!old)
        return qrx_mos_alloc(m, n ? n : 1, 0);
    if (!n) {
        qrx_mos_dealloc(m, old);
        return 0;
    }
    have = qrx_mos_alloc_size(m, old);
    if (have >= n)
        return old;
    p = qrx_mos_alloc(m, n, 0);
    if (p) {
        memmove(m->mem + p, m->mem + old, have);
        qrx_mos_dealloc(m, old);
    }
    return p;
}
uint32_t S2_SDL_memset(qrx_mos_t *m) { if (R(5)) memset(m->mem + R(3), (int)R(4), R(5)); return R(3); }
uint32_t S2_SDL_memcpy(qrx_mos_t *m) { if (R(5)) memmove(m->mem + R(3), m->mem + R(4), R(5)); return R(3); }
uint32_t S2_SDL_memmove(qrx_mos_t *m) { return S2_SDL_memcpy(m); }
uint32_t S2_SDL_memcmp(qrx_mos_t *m) { return R(5) ? (uint32_t)memcmp(m->mem + R(3), m->mem + R(4), R(5)) : 0; }
uint32_t S2_SDL_strlen(qrx_mos_t *m) { return R(3) ? (uint32_t)qrx_mos_strlen(m, R(3)) : 0; }
uint32_t S2_SDL_strlcpy(qrx_mos_t *m)
{
    uint32_t d = R(3), s = R(4), n = R(5), len = qrx_mos_strlen(m, s);
    if (n) {
        uint32_t k = len < n - 1 ? len : n - 1;
        memmove(m->mem + d, m->mem + s, k);
        WR8(d + k, 0);
    }
    return len;
}
uint32_t S2_SDL_strlcat(qrx_mos_t *m)
{
    uint32_t d = R(3), s = R(4), n = R(5), dl = qrx_mos_strlen(m, d), sl = qrx_mos_strlen(m, s);
    if (dl < n) {
        uint32_t k = sl < n - dl - 1 ? sl : n - dl - 1;
        memmove(m->mem + d + dl, m->mem + s, k);
        WR8(d + dl + k, 0);
    }
    return dl + sl;
}
uint32_t S2_SDL_strdup(qrx_mos_t *m)
{
    uint32_t len = qrx_mos_strlen(m, R(3)), p = qrx_mos_alloc(m, len + 1, 0);
    if (p)
        memmove(m->mem + p, m->mem + R(3), len + 1);
    return p;
}
uint32_t S2_SDL_strchr(qrx_mos_t *m)
{
    uint32_t p = R(3);
    uint8_t c = (uint8_t)R(4), x;
    for (;; p++) {
        x = RD8(p);
        if (x == c)
            return p;
        if (!x)
            return 0;
    }
}
uint32_t S2_SDL_strcmp(qrx_mos_t *m)
{
    char a[1024], b[1024];
    qrx_mos_str(m, R(3), a, sizeof(a));
    qrx_mos_str(m, R(4), b, sizeof(b));
    return (uint32_t)strcmp(a, b);
}
uint32_t S2_SDL_strncmp(qrx_mos_t *m)
{
    char a[1024], b[1024];
    qrx_mos_str(m, R(3), a, sizeof(a));
    qrx_mos_str(m, R(4), b, sizeof(b));
    return (uint32_t)strncmp(a, b, R(5));
}
uint32_t S2_SDL_strcasecmp(qrx_mos_t *m)
{
    char a[1024], b[1024];
    qrx_mos_str(m, R(3), a, sizeof(a));
    qrx_mos_str(m, R(4), b, sizeof(b));
    return (uint32_t)strcasecmp(a, b);
}
uint32_t S2_SDL_strncasecmp(qrx_mos_t *m)
{
    char a[1024], b[1024];
    qrx_mos_str(m, R(3), a, sizeof(a));
    qrx_mos_str(m, R(4), b, sizeof(b));
    return (uint32_t)strncasecmp(a, b, R(5));
}
uint32_t S2_SDL_abs(qrx_mos_t *m) { return (int32_t)R(3) < 0 ? -R(3) : R(3); }
uint32_t S2_SDL_isdigit(qrx_mos_t *m) { return R(3) >= '0' && R(3) <= '9'; }
uint32_t S2_SDL_isspace(qrx_mos_t *m) { return R(3) == ' ' || (R(3) >= 9 && R(3) <= 13); }
uint32_t S2_SDL_toupper(qrx_mos_t *m) { return R(3) >= 'a' && R(3) <= 'z' ? R(3) - 32 : R(3); }
uint32_t S2_SDL_tolower(qrx_mos_t *m) { return R(3) >= 'A' && R(3) <= 'Z' ? R(3) + 32 : R(3); }

/* ------------------------------------------------------------------------- time and CPU */

uint32_t S2_SDL_GetTicks(qrx_mos_t *m)
{
    (void)m;
    if (!T.t0)
        T.t0 = qrx_mos_now_ms();
    return (uint32_t)(qrx_mos_now_ms() - T.t0);
}
uint32_t S2_SDL_GetTicks64(qrx_mos_t *m)
{
    uint64_t t;
    if (!T.t0)
        T.t0 = qrx_mos_now_ms();
    t = qrx_mos_now_ms() - T.t0;
    R(4) = (uint32_t)t;                 /* a 64-bit result: r3 (high), r4 (low) */
    return (uint32_t)(t >> 32);
}
uint32_t S2_SDL_GetPerformanceCounter(qrx_mos_t *m)
{
    struct timespec ts;
    uint64_t t;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    t = (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
    R(4) = (uint32_t)t;
    return (uint32_t)(t >> 32);
}
uint32_t S2_SDL_GetPerformanceFrequency(qrx_mos_t *m) { R(4) = 1000000u; return 0; }
uint32_t S2_SDL_Delay(qrx_mos_t *m) { sleep_ms(m, R(3)); return 0; }
uint32_t S2_SDL_GetCPUCount(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S2_SDL_GetCPUCacheLineSize(qrx_mos_t *m) { (void)m; return 32; }
uint32_t S2_SDL_HasAltiVec(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_GetSystemRAM(qrx_mos_t *m) { (void)m; return 1024; }

/* ----------------------------------------------------------------------------- events */

uint32_t S2_SDL_PollEvent(qrx_mos_t *m)
{
    uint32_t ev = R(3);
    pump(m);
    if (S.qh == S.qt)
        return 0;
    if (ev) {
        qrx_mos_put(m, ev, S.q[S.qh].ev, 56);
        S.qh = (S.qh + 1u) % EVQ;
    }
    return 1;
}
uint32_t S2_SDL_WaitEvent(qrx_mos_t *m)
{
    uint32_t ev = R(3);
    while (!m->exited) {
        R(3) = ev;
        if (S2_SDL_PollEvent(m))
            return 1;
        sleep_ms(m, 10);
    }
    return 0;
}
uint32_t S2_SDL_WaitEventTimeout(qrx_mos_t *m)
{
    uint32_t ev = R(3);
    uint64_t end = qrx_mos_now_ms() + R(4);
    while (!m->exited) {
        R(3) = ev;
        if (S2_SDL_PollEvent(m))
            return 1;
        if (qrx_mos_now_ms() >= end)
            return 0;
        sleep_ms(m, 5);
    }
    return 0;
}
uint32_t S2_SDL_PumpEvents(qrx_mos_t *m) { pump(m); return 0; }
uint32_t S2_SDL_HasEvent(qrx_mos_t *m) { (void)m; return S.qh != S.qt; }
uint32_t S2_SDL_FlushEvent(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_FlushEvents(qrx_mos_t *m) { (void)m; S.qh = S.qt; return 0; }
uint32_t S2_SDL_SetEventFilter(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_EventState(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S2_SDL_StartTextInput(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_StopTextInput(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_GetModState(qrx_mos_t *m) { (void)m; return S.mod; }
uint32_t S2_SDL_GetKeyboardFocus(qrx_mos_t *m) { (void)m; return T.win; }
uint32_t S2_SDL_GetMouseFocus(qrx_mos_t *m) { (void)m; return T.win; }
uint32_t S2_SDL_GetMouseState(qrx_mos_t *m)
{
    int x = S.mx, y = S.my;
    logical(&x, &y);
    if (R(3)) WR32(R(3), (uint32_t)x);
    if (R(4)) WR32(R(4), (uint32_t)y);
    return S.buttons;
}
uint32_t S2_SDL_ShowCursor(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S2_SDL_SetRelativeMouseMode(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_CreateSystemCursor(qrx_mos_t *m) { return qrx_mos_alloc(m, 16, CLEAR); }
uint32_t S2_SDL_CreateColorCursor(qrx_mos_t *m) { return qrx_mos_alloc(m, 16, CLEAR); }
uint32_t S2_SDL_CreateCursor(qrx_mos_t *m) { return qrx_mos_alloc(m, 16, CLEAR); }
uint32_t S2_SDL_SetCursor(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_FreeCursor(qrx_mos_t *m) { if (R(3)) qrx_mos_dealloc(m, R(3)); return 0; }

/* joysticks and game controllers: none */
uint32_t S2_SDL_NumJoysticks(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_JoystickOpen(qrx_mos_t *m) { set_error2(m, "No joysticks"); return 0; }
uint32_t S2_SDL_JoystickClose(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_JoystickEventState(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_JoystickNumAxes(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_JoystickGetAxis(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_JoystickInstanceID(qrx_mos_t *m) { (void)m; return (uint32_t)-1; }
uint32_t S2_SDL_IsGameController(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_GameControllerOpen(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_GameControllerNameForIndex(qrx_mos_t *m) { (void)m; return 0; }

/* ---------------------------------------------------------------------------- video */

/* SDL_DisplayMode: format 0, w 4, h 8, refresh_rate 12, driverdata 16 */
static void display_mode(qrx_mos_t *m, uint32_t dm)
{
    if (!dm)
        return;
    WR32(dm, PF_ARGB8888);
    WR32(dm + 4, 1024);
    WR32(dm + 8, 768);
    WR32(dm + 12, 60);
    WR32(dm + 16, 0);
}
uint32_t S2_SDL_GetNumVideoDisplays(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S2_SDL_GetNumDisplayModes(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S2_SDL_GetDisplayMode(qrx_mos_t *m) { display_mode(m, R(5)); return 0; }
uint32_t S2_SDL_GetDesktopDisplayMode(qrx_mos_t *m) { display_mode(m, R(4)); return 0; }
uint32_t S2_SDL_GetCurrentDisplayMode(qrx_mos_t *m) { display_mode(m, R(4)); return 0; }
uint32_t S2_SDL_GetWindowDisplayMode(qrx_mos_t *m) { display_mode(m, R(4)); return 0; }
uint32_t S2_SDL_SetWindowDisplayMode(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_GetWindowDisplayIndex(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_GetDisplayBounds(qrx_mos_t *m)
{
    if (R(4)) { WR32(R(4), 0); WR32(R(4) + 4, 0); WR32(R(4) + 8, 1024); WR32(R(4) + 12, 768); }
    return 0;
}

static void win_close(qrx_mos_t *m)
{
    if (S.glwin && S.glwin == S.gwin)
        gl_detach();
#if defined(__AROS__)
    if (S.gwin)
        qrx_mos_gui_close_window(m, S.gwin);
#endif
    S.gwin = 0;
    if (T.win)
        qrx_mos_dealloc(m, T.win);
    T.win = 0;
}

/* SDL_CreateWindow(title, x, y, w, h, flags): the guest handle holds its id at 0 */
uint32_t S2_SDL_CreateWindow(qrx_mos_t *m)
{
    char title[200] = "SDL";
    int w = (int)R(6), h = (int)R(7);
    uint32_t flags = R(8);
    if (w <= 0) w = 640;
    if (h <= 0) h = 480;
    if (R(3))
        qrx_mos_str(m, R(3), title, sizeof(title));
    win_close(m);
    S.v2 = 1;
    S.caption = qrx_mos_perm_str(m, title);
    S.gwin = open_screen(m, w, h);
    T.win = qrx_mos_alloc(m, 64, CLEAR);
    WR32(T.win, 1);
    T.ww = w;
    T.wh = h;
    T.wflags = (flags & (SDL2_WINDOW_OPENGL | SDL2_WINDOW_FULLSCREEN | 0x1000u | 0x20u)) | SDL2_WINDOW_SHOWN |
               SDL2_WINDOW_INPUT_FOCUS | SDL2_WINDOW_MOUSE_FOCUS;
    S.focus = 1;
    if (!S.keys)
        S.keys = qrx_mos_alloc(m, 512, CLEAR);
    if (m->trace)
        qrx_mos_log(m, "sdl2: window \"%s\" %dx%d flags %x: %08x", title, w, h, flags, S.gwin);
    return T.win;
}
uint32_t S2_SDL_DestroyWindow(qrx_mos_t *m) { if (R(3) && R(3) == T.win) win_close(m); return 0; }
uint32_t S2_SDL_GetWindowID(qrx_mos_t *m) { return R(3) ? 1 : 0; }
uint32_t S2_SDL_GetWindowFromID(qrx_mos_t *m) { return R(3) == 1 ? T.win : 0; }
uint32_t S2_SDL_GetWindowFlags(qrx_mos_t *m) { (void)m; return T.wflags; }
uint32_t S2_SDL_SetWindowTitle(qrx_mos_t *m)
{
    char b[200];
    if (R(4)) {
        qrx_mos_str(m, R(4), b, sizeof(b));
        S.caption = qrx_mos_perm_str(m, b);
#if defined(__AROS__)
        if (S.gwin) {
            struct Window *w = (struct Window *)qrx_mos_gui_host_window(m, S.gwin);
            if (w)
                SetWindowTitles(w, (CONST_STRPTR)(m->mem + S.caption), (CONST_STRPTR)-1);
        }
#endif
    }
    return 0;
}
uint32_t S2_SDL_SetWindowIcon(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_SetWindowPosition(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_SetWindowSize(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_GetWindowSize(qrx_mos_t *m)
{
    if (R(4)) WR32(R(4), (uint32_t)T.ww);
    if (R(5)) WR32(R(5), (uint32_t)T.wh);
    return 0;
}
uint32_t S2_SDL_GetWindowPosition(qrx_mos_t *m)
{
    if (R(4)) WR32(R(4), 0);
    if (R(5)) WR32(R(5), 0);
    return 0;
}
uint32_t S2_SDL_RaiseWindow(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_ShowWindow(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_HideWindow(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_SetWindowFullscreen(qrx_mos_t *m) { (void)m; return 0; }   /* stays a window */
uint32_t S2_SDL_SetWindowGrab(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_SetWindowResizable(qrx_mos_t *m) { (void)m; return 0; }

/* --------------------------------------------------------------------------- surfaces */

/* SDL2's SDL_PixelFormat (44 bytes): format 0, palette 4, BitsPerPixel 8, BytesPerPixel 9,
 * R/G/B/Amask 12..24, R/G/B/Aloss 28..31, R/G/B/Ashift 32..35, refcount 36, next 40 */
static int pf_masks(uint32_t f, int *bpp, uint32_t mk[4])
{
    switch (f) {
    case PF_ARGB8888: *bpp = 32; mk[0] = 0xFF0000; mk[1] = 0xFF00; mk[2] = 0xFF; mk[3] = 0xFF000000u; return 1;
    case PF_RGB888: *bpp = 32; mk[0] = 0xFF0000; mk[1] = 0xFF00; mk[2] = 0xFF; mk[3] = 0; return 1;
    case PF_RGBA8888: *bpp = 32; mk[0] = 0xFF000000u; mk[1] = 0xFF0000; mk[2] = 0xFF00; mk[3] = 0xFF; return 1;
    case PF_ABGR8888: *bpp = 32; mk[0] = 0xFF; mk[1] = 0xFF00; mk[2] = 0xFF0000; mk[3] = 0xFF000000u; return 1;
    case PF_BGRA8888: *bpp = 32; mk[0] = 0xFF00; mk[1] = 0xFF0000; mk[2] = 0xFF000000u; mk[3] = 0xFF; return 1;
    case PF_RGB565: *bpp = 16; mk[0] = 0xF800; mk[1] = 0x7E0; mk[2] = 0x1F; mk[3] = 0; return 1;
    case PF_RGB555: *bpp = 15; mk[0] = 0x7C00; mk[1] = 0x3E0; mk[2] = 0x1F; mk[3] = 0; return 1;
    case PF_ARGB1555: *bpp = 16; mk[0] = 0x7C00; mk[1] = 0x3E0; mk[2] = 0x1F; mk[3] = 0x8000; return 1;
    case PF_RGB24: *bpp = 24; mk[0] = 0xFF0000; mk[1] = 0xFF00; mk[2] = 0xFF; mk[3] = 0; return 1;
    case PF_BGR24: *bpp = 24; mk[0] = 0xFF; mk[1] = 0xFF00; mk[2] = 0xFF0000; mk[3] = 0; return 1;
    }
    return 0;
}

static uint32_t pf_of_masks(int bpp, const uint32_t mk[4])
{
    static const uint32_t all[] = { PF_ARGB8888, PF_RGB888, PF_RGBA8888, PF_ABGR8888, PF_BGRA8888, PF_RGB565,
                                    PF_RGB555, PF_ARGB1555, PF_RGB24, PF_BGR24 };
    unsigned i;
    for (i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
        int b;
        uint32_t k[4];
        pf_masks(all[i], &b, k);
        if ((b == bpp || (bpp == 16 && b == 15)) && k[0] == mk[0] && k[1] == mk[1] && k[2] == mk[2] && k[3] == mk[3])
            return all[i];
    }
    return bpp == 32 ? PF_ARGB8888 : bpp == 16 ? PF_RGB565 : bpp == 24 ? PF_RGB24 : 0x13000801u;
}

static uint32_t format2(qrx_mos_t *m, uint32_t f)
{
    uint32_t p = qrx_mos_alloc(m, 44, CLEAR), mk[4] = { 0, 0, 0, 0 };
    int bpp = 8, i;
    if (!p)
        return 0;
    if (!pf_masks(f, &bpp, mk))
        f = 0x13000801u;                /* SDL_PIXELFORMAT_INDEX8 */
    WR32(p, f);
    WR8(p + 8, bpp);
    WR8(p + 9, bpp == 15 ? 2 : (bpp + 7) / 8);
    for (i = 0; i < 4; i++) {
        int sh = 0, len = 0;
        uint32_t v = mk[i];
        while (v && !(v & 1u)) { v >>= 1; sh++; }
        while (v & 1u) { v >>= 1; len++; }
        WR32(p + 12 + 4 * i, mk[i]);
        WR8(p + 28 + i, mk[i] ? 8 - len : 8);
        WR8(p + 32 + i, sh);
    }
    WR32(p + 36, 1);
    return p;
}

/* SDL2's SDL_Surface (60 bytes): flags 0, format 4, w 8, h 12, pitch 16, pixels 20, userdata 24,
 * locked 28, list_blitmap 32, clip_rect 36, map 52, refcount 56 */
static uint32_t surface2(qrx_mos_t *m, int w, int h, uint32_t f, uint32_t pixels, int pitch)
{
    uint32_t s = qrx_mos_alloc(m, 64, CLEAR), fm = format2(m, f);
    int Bpp;
    if (!s || !fm)
        return 0;
    Bpp = RD8(fm + 9);
    if (!pixels) {
        pitch = (w * Bpp + 3) & ~3;
        pixels = qrx_mos_alloc(m, (uint32_t)(pitch * h) + 4u, CLEAR);
        if (!pixels)
            return 0;
    } else
        WR32(s, 1);                     /* SDL_PREALLOC */
    WR32(s + 4, fm);
    WR32(s + 8, (uint32_t)w);
    WR32(s + 12, (uint32_t)h);
    WR32(s + 16, (uint32_t)pitch);
    WR32(s + 20, pixels);
    WR32(s + 44, (uint32_t)w);
    WR32(s + 48, (uint32_t)h);
    WR32(s + 56, 1);
    return s;
}
uint32_t S2_SDL_CreateRGBSurfaceWithFormat(qrx_mos_t *m) { return surface2(m, (int)R(4), (int)R(5), R(7), 0, 0); }
uint32_t S2_SDL_CreateRGBSurfaceWithFormatFrom(qrx_mos_t *m) { return surface2(m, (int)R(4), (int)R(5), R(8), R(3), (int)R(7)); }
uint32_t S2_SDL_CreateRGBSurface(qrx_mos_t *m)
{
    uint32_t mk[4] = { R(7), R(8), R(9), R(10) };
    return surface2(m, (int)R(4), (int)R(5), pf_of_masks((int)R(6), mk), 0, 0);
}
uint32_t S2_SDL_CreateRGBSurfaceFrom(qrx_mos_t *m)
{
    tgl_args_t a = SDL_ARGS(m, 3);
    uint32_t px = tgl_i(&a), w = tgl_i(&a), h = tgl_i(&a), d = tgl_i(&a), pitch = tgl_i(&a), mk[4];
    mk[0] = tgl_i(&a); mk[1] = tgl_i(&a); mk[2] = tgl_i(&a); mk[3] = tgl_i(&a);
    return surface2(m, (int)w, (int)h, pf_of_masks((int)d, mk), px, (int)pitch);
}
static void surfx_drop(uint32_t s);
uint32_t S2_SDL_FreeSurface(qrx_mos_t *m)
{
    uint32_t s = R(3);
    if (!s)
        return 0;
    if (RD32(s + 56) > 1) {
        WR32(s + 56, RD32(s + 56) - 1);
        return 0;
    }
    if (!(RD32(s) & 1u) && RD32(s + 20))
        qrx_mos_dealloc(m, RD32(s + 20));
    surfx_drop(s);
    if (RD32(s + 4))
        qrx_mos_dealloc(m, RD32(s + 4));
    qrx_mos_dealloc(m, s);
    return 0;
}
uint32_t S2_SDL_LockSurface(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_UnlockSurface(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_GetRGBA(qrx_mos_t *m)
{
    tgl_args_t a = SDL_ARGS(m, 3);
    uint32_t px = tgl_i(&a), f = tgl_i(&a), out[4], i;
    for (i = 0; i < 4; i++)
        out[i] = tgl_i(&a);
    for (i = 0; i < 4; i++) {
        uint32_t mk = f ? RD32(f + 12 + 4 * i) : 0, v;
        int sh = f ? RD8(f + 32 + i) : 0, loss = f ? RD8(f + 28 + i) : 8;
        if (!mk)
            v = i == 3 ? 255 : 0;
        else {
            v = ((px & mk) >> sh) << loss;
            if (loss)
                v |= v >> (8 - loss);
        }
        if (out[i])
            WR8(out[i], v);
    }
    return 0;
}
uint32_t S2_SDL_MapRGBA(qrx_mos_t *m)
{
    uint32_t f = R(3), c[4] = { R(4), R(5), R(6), R(7) }, v = 0, i;
    for (i = 0; i < 4; i++) {
        uint32_t mk = RD32(f + 12 + 4 * i);
        if (mk)
            v |= ((c[i] & 0xFFu) >> RD8(f + 28 + i) << RD8(f + 32 + i)) & mk;
    }
    return v;
}
uint32_t S2_SDL_MapRGB(qrx_mos_t *m) { R(7) = 255; return S2_SDL_MapRGBA(m); }

/* ---------------------------------------------------------------------------- renderer */

static tex2_t *tex_of(uint32_t g)
{
    unsigned i;
    for (i = 0; g && i < NTEX; i++)
        if (T.tex[i].g == g)
            return &T.tex[i];
    return NULL;
}

/* SDL_RendererInfo: name 0, flags 4, num_texture_formats 8, texture_formats[16] 12,
 * max_texture_width 76, max_texture_height 80 */
static void renderer_info(qrx_mos_t *m, uint32_t info)
{
    static const uint32_t f[] = { PF_ARGB8888, PF_RGB888, PF_RGBA8888, PF_ABGR8888, PF_BGRA8888, PF_RGB565,
                                  PF_RGB555, PF_ARGB1555, PF_RGB24, PF_BGR24 };
    unsigned i;
    if (!info)
        return;
    if (!T.err)
        T.err = qrx_mos_perm_str(m, "MorphOS");
    WR32(info, qrx_mos_perm_str(m, "software"));
    WR32(info + 4, 0x1u | 0x8u);       /* SDL_RENDERER_SOFTWARE | SDL_RENDERER_TARGETTEXTURE */
    WR32(info + 8, sizeof(f) / sizeof(f[0]));
    for (i = 0; i < 16; i++)
        WR32(info + 12 + 4 * i, i < sizeof(f) / sizeof(f[0]) ? f[i] : 0);
    WR32(info + 76, 4096);
    WR32(info + 80, 4096);
}
uint32_t S2_SDL_GetNumRenderDrivers(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S2_SDL_GetRenderDriverInfo(qrx_mos_t *m) { renderer_info(m, R(4)); return 0; }
uint32_t S2_SDL_GetRendererInfo(qrx_mos_t *m) { renderer_info(m, R(4)); return 0; }

static int frame2(void)
{
    if (T.frame && T.fw == T.ww && T.fh == T.wh)
        return 1;
    free(T.frame);
    T.fw = T.ww;
    T.fh = T.wh;
    T.frame = (uint32_t *)calloc((size_t)T.fw * (size_t)T.fh, 4);
    return T.frame != NULL;
}

uint32_t S2_SDL_CreateRenderer(qrx_mos_t *m)
{
    if (!R(3) || R(3) != T.win) {
        set_error2(m, "Invalid window");
        return 0;
    }
    if (!T.ren)
        T.ren = qrx_mos_alloc(m, 32, CLEAR);
    T.lw = T.lh = 0;
    T.dc[0] = T.dc[1] = T.dc[2] = 0;
    T.dc[3] = 255;
    frame2();
    if (m->trace)
        qrx_mos_log(m, "sdl2: renderer %08x for %dx%d", T.ren, T.ww, T.wh);
    return T.ren;
}
uint32_t S2_SDL_GetRenderer(qrx_mos_t *m) { (void)m; return T.ren; }
uint32_t S2_SDL_DestroyRenderer(qrx_mos_t *m)
{
    if (R(3) && R(3) == T.ren) {
        qrx_mos_dealloc(m, T.ren);
        T.ren = 0;
    }
    return 0;
}
uint32_t S2_SDL_RenderSetLogicalSize(qrx_mos_t *m) { T.lw = (int)R(4); T.lh = (int)R(5); return 0; }
uint32_t S2_SDL_RenderGetLogicalSize(qrx_mos_t *m)
{
    if (R(4)) WR32(R(4), (uint32_t)T.lw);
    if (R(5)) WR32(R(5), (uint32_t)T.lh);
    return 0;
}
uint32_t S2_SDL_GetRendererOutputSize(qrx_mos_t *m)
{
    if (R(4)) WR32(R(4), (uint32_t)T.ww);
    if (R(5)) WR32(R(5), (uint32_t)T.wh);
    return 0;
}
uint32_t S2_SDL_SetRenderDrawColor(qrx_mos_t *m)
{
    T.dc[0] = (uint8_t)R(4);
    T.dc[1] = (uint8_t)R(5);
    T.dc[2] = (uint8_t)R(6);
    T.dc[3] = (uint8_t)R(7);
    return 0;
}
uint32_t S2_SDL_SetRenderDrawBlendMode(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_RenderClear(qrx_mos_t *m)
{
    size_t i, n;
    uint32_t c = 0xFF000000u | (uint32_t)T.dc[0] << 16 | (uint32_t)T.dc[1] << 8 | T.dc[2];
    (void)m;
    if (!frame2())
        return (uint32_t)-1;
    n = (size_t)T.fw * (size_t)T.fh;
    for (i = 0; i < n; i++)
        T.frame[i] = c;
    return 0;
}

/* the window rectangle of a logical one */
static void to_window(int *x, int *y, int *w, int *h)
{
    if (T.lw > 0 && T.lh > 0) {
        double sx = (double)T.fw / T.lw, sy = (double)T.fh / T.lh, sc = sx < sy ? sx : sy;
        double ox = (T.fw - T.lw * sc) / 2, oy = (T.fh - T.lh * sc) / 2;
        int x1 = (int)(ox + *x * sc), y1 = (int)(oy + *y * sc);
        int x2 = (int)(ox + (*x + *w) * sc), y2 = (int)(oy + (*y + *h) * sc);
        *x = x1; *y = y1; *w = x2 - x1; *h = y2 - y1;
    }
}

uint32_t S2_SDL_RenderFillRect(qrx_mos_t *m)
{
    int x = 0, y = 0, w, h, i, j;
    uint32_t c = 0xFF000000u | (uint32_t)T.dc[0] << 16 | (uint32_t)T.dc[1] << 8 | T.dc[2];
    if (!frame2())
        return (uint32_t)-1;
    w = T.lw > 0 ? T.lw : T.fw;
    h = T.lh > 0 ? T.lh : T.fh;
    if (R(4)) {
        x = (int)RD32(R(4)); y = (int)RD32(R(4) + 4); w = (int)RD32(R(4) + 8); h = (int)RD32(R(4) + 12);
    }
    to_window(&x, &y, &w, &h);
    for (j = y < 0 ? 0 : y; j < y + h && j < T.fh; j++)
        for (i = x < 0 ? 0 : x; i < x + w && i < T.fw; i++)
            T.frame[(size_t)j * T.fw + i] = c;
    return 0;
}

uint32_t S2_SDL_CreateTexture(qrx_mos_t *m)
{
    uint32_t f = R(4);
    int w = (int)R(6), h = (int)R(7), bpp;
    uint32_t mk[4];
    unsigned i;
    for (i = 0; i < NTEX && T.tex[i].g; i++)
        ;
    if (i == NTEX || w <= 0 || h <= 0 || !pf_masks(f, &bpp, mk)) {
        set_error2(m, "Texture format not supported");
        if (m->trace)
            qrx_mos_log(m, "sdl2: no texture of format %08x %dx%d", f, w, h);
        return 0;
    }
    T.tex[i].px = (uint32_t *)calloc((size_t)w * (size_t)h, 4);
    if (!T.tex[i].px)
        return 0;
    T.tex[i].g = qrx_mos_alloc(m, 16, CLEAR);
    T.tex[i].fmt = f;
    T.tex[i].w = w;
    T.tex[i].h = h;
    T.tex[i].blend = 0;
    memset(T.tex[i].mod, 255, 4);
    WR32(T.tex[i].g, f);
    WR32(T.tex[i].g + 4, (uint32_t)w);
    WR32(T.tex[i].g + 8, (uint32_t)h);
    if (m->trace)
        qrx_mos_log(m, "sdl2: texture %08x format %08x %dx%d", T.tex[i].g, f, w, h);
    return T.tex[i].g;
}
uint32_t S2_SDL_DestroyTexture(qrx_mos_t *m)
{
    tex2_t *t = tex_of(R(3));
    if (t) {
        free(t->px);
        if (t->lock)
            qrx_mos_dealloc(m, t->lock);
        qrx_mos_dealloc(m, t->g);
        memset(t, 0, sizeof(*t));
    }
    return 0;
}
uint32_t S2_SDL_QueryTexture(qrx_mos_t *m)
{
    tex2_t *t = tex_of(R(3));
    if (!t)
        return (uint32_t)-1;
    if (R(4)) WR32(R(4), t->fmt);
    if (R(5)) WR32(R(5), 1);
    if (R(6)) WR32(R(6), (uint32_t)t->w);
    if (R(7)) WR32(R(7), (uint32_t)t->h);
    return 0;
}
uint32_t S2_SDL_SetTextureBlendMode(qrx_mos_t *m) { tex2_t *t = tex_of(R(3)); if (t) t->blend = R(4) == 1; return 0; }
uint32_t S2_SDL_SetTextureColorMod(qrx_mos_t *m)
{
    tex2_t *t = tex_of(R(3));
    if (t) { t->mod[0] = (uint8_t)R(4); t->mod[1] = (uint8_t)R(5); t->mod[2] = (uint8_t)R(6); }
    return 0;
}
uint32_t S2_SDL_SetTextureAlphaMod(qrx_mos_t *m) { tex2_t *t = tex_of(R(3)); if (t) t->mod[3] = (uint8_t)R(4); return 0; }

/* a guest pixel of format f to 0xAARRGGBB */
static uint32_t to_argb(const uint8_t *p, uint32_t f)
{
    uint32_t v;
    switch (f) {
    case PF_RGB24: return 0xFF000000u | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
    case PF_BGR24: return 0xFF000000u | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
    case PF_RGB565: case PF_RGB555: case PF_ARGB1555: {
        uint32_t r, g, b, a = 255;
        v = (uint32_t)p[0] << 8 | p[1];
        if (f == PF_RGB565) {
            r = (v >> 11) & 31; g = (v >> 5) & 63; b = v & 31;
            r = r << 3 | r >> 2; g = g << 2 | g >> 4; b = b << 3 | b >> 2;
        } else {
            r = (v >> 10) & 31; g = (v >> 5) & 31; b = v & 31;
            r = r << 3 | r >> 2; g = g << 3 | g >> 2; b = b << 3 | b >> 2;
            if (f == PF_ARGB1555 && !(v & 0x8000u))
                a = 0;
        }
        return a << 24 | r << 16 | g << 8 | b;
    }
    }
    v = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
    switch (f) {
    case PF_RGB888: return v | 0xFF000000u;
    case PF_RGBA8888: return v >> 8 | v << 24;
    case PF_ABGR8888: return (v & 0xFF00FF00u) | (v & 0xFF) << 16 | (v >> 16 & 0xFF);
    case PF_BGRA8888: return (v & 0xFF) << 24 | (v >> 8 & 0xFF) << 16 | (v >> 16 & 0xFF) << 8 | v >> 24;
    }
    return v;                           /* ARGB8888 */
}

/* SDL_UpdateTexture(texture, rect, pixels, pitch) */
uint32_t S2_SDL_UpdateTexture(qrx_mos_t *m)
{
    tex2_t *t = tex_of(R(3));
    int x = 0, y = 0, w, h, i, j, Bpp, bpp;
    uint32_t px = R(5), pitch = R(6), mk[4];
    if (!t || !px)
        return (uint32_t)-1;
    w = t->w;
    h = t->h;
    if (R(4)) {
        x = (int)RD32(R(4)); y = (int)RD32(R(4) + 4); w = (int)RD32(R(4) + 8); h = (int)RD32(R(4) + 12);
    }
    pf_masks(t->fmt, &bpp, mk);
    Bpp = bpp == 15 ? 2 : bpp / 8;
    for (j = 0; j < h; j++) {
        const uint8_t *s = m->mem + px + (uint32_t)j * pitch;
        uint32_t *d;
        if (y + j < 0 || y + j >= t->h)
            continue;
        d = t->px + (size_t)(y + j) * t->w;
        if (t->fmt == PF_ARGB8888 || t->fmt == PF_RGB888) {
            uint32_t or_ = t->fmt == PF_RGB888 ? 0xFF000000u : 0;
            for (i = 0; i < w; i++, s += 4)
                if (x + i >= 0 && x + i < t->w)
                    d[x + i] = ((uint32_t)s[0] << 24 | (uint32_t)s[1] << 16 | (uint32_t)s[2] << 8 | s[3]) | or_;
        } else
            for (i = 0; i < w; i++, s += Bpp)
                if (x + i >= 0 && x + i < t->w)
                    d[x + i] = to_argb(s, t->fmt);
    }
    return 0;
}

/* SDL_RenderCopy(renderer, texture, srcrect, dstrect): nearest neighbour; flip: 1 horizontal,
 * 2 vertical (SDL_RenderCopyEx) */
static uint32_t rcopy(qrx_mos_t *m, tex2_t *t, uint32_t srect, uint32_t drect, uint32_t flip)
{
    int sx = 0, sy = 0, sw, sh, dx = 0, dy = 0, dw, dh, i, j;
    if (!t || !frame2())
        return (uint32_t)-1;
    sw = t->w;
    sh = t->h;
    if (srect) {
        sx = (int)RD32(srect); sy = (int)RD32(srect + 4); sw = (int)RD32(srect + 8); sh = (int)RD32(srect + 12);
    }
    dw = T.lw > 0 ? T.lw : T.fw;
    dh = T.lh > 0 ? T.lh : T.fh;
    if (drect) {
        dx = (int)RD32(drect); dy = (int)RD32(drect + 4); dw = (int)RD32(drect + 8); dh = (int)RD32(drect + 12);
    }
    to_window(&dx, &dy, &dw, &dh);
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0)
        return 0;
    for (j = dy < 0 ? 0 : dy; j < dy + dh && j < T.fh; j++) {
        int ty = sy + (int)((int64_t)((flip & 2u) ? dy + dh - 1 - j : j - dy) * sh / dh);
        uint32_t *o = T.frame + (size_t)j * T.fw;
        const uint32_t *row;
        if (ty < 0 || ty >= t->h)
            continue;
        row = t->px + (size_t)ty * t->w;
        for (i = dx < 0 ? 0 : dx; i < dx + dw && i < T.fw; i++) {
            int tx = sx + (int)((int64_t)((flip & 1u) ? dx + dw - 1 - i : i - dx) * sw / dw);
            uint32_t c;
            if (tx < 0 || tx >= t->w)
                continue;
            c = row[tx];
            if (t->blend) {
                uint32_t a = (c >> 24) * t->mod[3] / 255, o2 = o[i], r, g, b;
                if (!a)
                    continue;
                r = ((c >> 16 & 255) * t->mod[0] / 255 * a + (o2 >> 16 & 255) * (255 - a)) / 255;
                g = ((c >> 8 & 255) * t->mod[1] / 255 * a + (o2 >> 8 & 255) * (255 - a)) / 255;
                b = ((c & 255) * t->mod[2] / 255 * a + (o2 & 255) * (255 - a)) / 255;
                c = 0xFF000000u | r << 16 | g << 8 | b;
            }
            o[i] = c;
        }
    }
    return 0;
}

uint32_t S2_SDL_RenderCopy(qrx_mos_t *m) { return rcopy(m, tex_of(R(4)), R(5), R(6), 0); }
/* SDL_RenderCopyEx(renderer, texture, srcrect, dstrect, angle (f1), center, flip): flips; a
 * rotation is drawn unrotated */
uint32_t S2_SDL_RenderCopyEx(qrx_mos_t *m)
{
    static int said;
    double ang = tgl_f(&(tgl_args_t){ .m = m, .f = 1 });
    if (ang != 0.0 && !said++)
        qrx_mos_log(m, "sdl2: SDL_RenderCopyEx draws without its rotation (%g degrees)", ang);
    return rcopy(m, tex_of(R(4)), R(5), R(6), R(8));
}

uint32_t S2_SDL_RenderPresent(qrx_mos_t *m)
{
#if defined(__AROS__)
    if (T.frame && S.gwin && frame_buf(T.fw, T.fh)) {
        size_t i, n = (size_t)T.fw * (size_t)T.fh;
        for (i = 0; i < n; i++) {
            uint32_t c = T.frame[i];
            S.frame[4 * i] = 255;
            S.frame[4 * i + 1] = (uint8_t)(c >> 16);
            S.frame[4 * i + 2] = (uint8_t)(c >> 8);
            S.frame[4 * i + 3] = (uint8_t)c;
        }
        present_argb(m, S.gwin, S.frame, T.fw, T.fh);
    }
#endif
    pump(m);
    if (m->deadline_ms && qrx_mos_now_ms() >= m->deadline_ms)
        qrx_mos_stop(m, "time limit (--seconds)");
    return 0;
}

/* -------------------------------------------------------------------------------- OpenGL */

uint32_t S2_SDL_GL_SetAttribute(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_GL_GetAttribute(qrx_mos_t *m)
{
    static const int v[] = { 8, 8, 8, 8, 32, 32, 1, 24, 8, 0, 0, 0, 0, 0, 0, 0, 0, 1, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0 };
    if (R(4))
        WR32(R(4), R(3) < sizeof(v) / sizeof(v[0]) ? (uint32_t)v[R(3)] : 0u);
    return 0;
}
uint32_t S2_SDL_GL_CreateContext(qrx_mos_t *m)
{
    if (!R(3) || R(3) != T.win)
        return 0;
    if (!S.tglbase)
        S.tglbase = qrx_mos_find_lib(m, "tinygl.library", 0);
    if (!T.glctx)
        T.glctx = new_glc(m);
    if (!gl_attach(m, S.gwin, T.ww, T.wh)) {
        set_error2(m, "Couldn't initialize TinyGL context");
        return 0;
    }
    if (T.glc_var)
        WR32(T.glc_var, T.glctx);
    if (T.tgl_var)
        WR32(T.tgl_var, S.tglbase);
    S.glc = T.glctx;
    return T.glctx;
}
uint32_t S2_SDL_GL_MakeCurrent(qrx_mos_t *m)
{
    if (T.glc_var)
        WR32(T.glc_var, R(4));
    return 0;
}
uint32_t S2_SDL_GL_DeleteContext(qrx_mos_t *m)
{
    if (R(3) && R(3) == T.glctx) {
        if (S.glwin == S.gwin)
            gl_detach();
        if (T.glc_var)
            WR32(T.glc_var, 0);
        qrx_mos_dealloc(m, T.glctx);
        T.glctx = 0;
        S.glc = 0;
    }
    return 0;
}
uint32_t S2_SDL_GL_GetDrawableSize(qrx_mos_t *m) { return S2_SDL_GetWindowSize(m); }
uint32_t S2_SDL_GL_SetSwapInterval(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_GL_GetSwapInterval(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S2_SDL_GL_SwapWindow(qrx_mos_t *m)
{
    present_gl(m);
    pump(m);
    if (m->deadline_ms && qrx_mos_now_ms() >= m->deadline_ms)
        qrx_mos_stop(m, "time limit (--seconds)");
    return 0;
}

/* --------------------------------------------------------------------------------- audio */

/* SDL_AudioSpec: freq 0, format 4, channels 6, silence 7, samples 8, padding 10, size 12,
 * callback 16, userdata 20 */
uint32_t S2_SDL_GetNumAudioDrivers(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S2_SDL_GetAudioDriver(qrx_mos_t *m) { return R(3) == 0 ? qrx_mos_perm_str(m, "ahi") : 0; }
uint32_t S2_SDL_GetCurrentAudioDriver(qrx_mos_t *m) { return qrx_mos_perm_str(m, "ahi"); }
uint32_t S2_SDL_GetNumAudioDevices(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S2_SDL_GetAudioDeviceName(qrx_mos_t *m) { return R(3) == 0 ? qrx_mos_perm_str(m, "ahi.device") : 0; }

static int afmt_ok(uint32_t f)
{
    return f == 0x0008u || f == 0x8008u || f == 0x8010u || f == 0x9010u || f == 0x0010u || f == 0x1010u ||
           f == 0x8120u || f == 0x9120u;
}

static uint32_t open_audio2(qrx_mos_t *m, uint32_t want, uint32_t have)
{
    uint32_t f, n;
    if (!want)
        return 0;
    if (T.aopen) {
        set_error2(m, "Audio device already open");
        return 0;
    }
    T.freq = RD32(want);
    f = RD16(want + 4);
    T.ach = RD8(want + 6);
    T.asamples = RD16(want + 8);
    T.cb = RD32(want + 16);
    T.ud = RD32(want + 20);
    if (!T.freq) T.freq = 22050;
    if (!afmt_ok(f)) f = 0x9010u;
    if (T.ach != 1 && T.ach != 2) T.ach = 2;
    if (!T.asamples) T.asamples = 1024;
    T.afmt = f;
    n = T.asamples * T.ach * ((f & 0xFFu) / 8u);
    T.alen = n;
    T.abuf = qrx_mos_alloc(m, n, CLEAR);
    if (!T.abuf || !T.cb) {
        set_error2(m, T.cb ? "Out of memory" : "SDL_QueueAudio is not supported");
        return 0;
    }
    if (have) {
        WR32(have, T.freq);
        WR16(have + 4, f);
        WR8(have + 6, T.ach);
        WR8(have + 7, (f & 0x8000u) ? 0 : 0x80);
        WR16(have + 8, T.asamples);
        WR32(have + 12, n);
        WR32(have + 16, T.cb);
        WR32(have + 20, T.ud);
    }
    T.aopen = 1;
    T.apaused = 1;
    T.aphase = 0;
    if (m->trace)
        qrx_mos_log(m, "sdl2: audio %u Hz, format %04x, %u channels, %u samples", T.freq, f, T.ach, T.asamples);
    return 2;                           /* the device id (1 is the legacy SDL_OpenAudio's) */
}
uint32_t S2_SDL_OpenAudioDevice(qrx_mos_t *m) { return open_audio2(m, R(5), R(6)); }
uint32_t S2_SDL_OpenAudio(qrx_mos_t *m) { return open_audio2(m, R(3), R(4)) ? 0 : (uint32_t)-1; }
uint32_t S2_SDL_PauseAudioDevice(qrx_mos_t *m) { T.apaused = R(4) != 0; audio2_pump(m); return 0; }
uint32_t S2_SDL_PauseAudio(qrx_mos_t *m) { T.apaused = R(3) != 0; audio2_pump(m); return 0; }
uint32_t S2_SDL_LockAudioDevice(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_UnlockAudioDevice(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_LockAudio(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_UnlockAudio(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_GetAudioDeviceStatus(qrx_mos_t *m) { (void)m; return T.aopen ? (T.apaused ? 2 : 1) : 0; }
uint32_t S2_SDL_CloseAudioDevice(qrx_mos_t *m)
{
    if (T.aopen && T.abuf)
        qrx_mos_dealloc(m, T.abuf);
    T.aopen = 0;
    T.abuf = 0;
    return 0;
}
uint32_t S2_SDL_CloseAudio(qrx_mos_t *m) { return S2_SDL_CloseAudioDevice(m); }

static int32_t asample(const uint8_t *p, uint32_t f);

/* powersdl.library's audio (SDL 1.2, base in r3, arguments from r4): the same device as
 * sdl2.library's, the program's callback fills it; SDL_mixer linked into a program mixes with
 * SDL_MixAudio. The SDL_AudioSpec has the same layout in both. */
uint32_t S_SDL_OpenAudio(qrx_mos_t *m)
{
    if (!open_audio2(m, R(4), R(5))) {
        char e[256];
        qrx_mos_str(m, S2_SDL_GetError(m), e, sizeof(e));
        set_error(m, e[0] ? e : "No audio device");
        return (uint32_t)-1;
    }
    return 0;
}
uint32_t S_SDL_PauseAudio(qrx_mos_t *m) { T.apaused = R(4) != 0; audio2_pump(m); return 0; }
uint32_t S_SDL_CloseAudio(qrx_mos_t *m) { return S2_SDL_CloseAudioDevice(m); }
uint32_t S_SDL_LockAudio(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_UnlockAudio(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDL_GetAudioStatus(qrx_mos_t *m) { (void)m; return T.aopen ? (T.apaused ? 2 : 1) : 0; }
uint32_t S_SDL_AudioDriverName(qrx_mos_t *m)
{
    if (!R(4) || (int32_t)R(5) < 4)
        return 0;
    qrx_mos_put(m, R(4), "ahi", 4);
    return R(4);
}
/* SDL_MixAudio(dst, src, len, volume): src added to dst in the open device's format, volume 0-128 */
uint32_t S_SDL_MixAudio(qrx_mos_t *m)
{
    uint32_t dst = R(4), src = R(5), len = R(6), f = T.aopen ? T.afmt : 0x9010u, i;
    int vol = (int)R(7), B = (int)(f & 0xFFu) / 8;
    if (!dst || !src || vol <= 0 || B < 1 || !qrx_mos_valid(m, dst, len) || !qrx_mos_valid(m, src, len))
        return 0;
    if (vol > 128)
        vol = 128;
    for (i = 0; i + (uint32_t)B <= len; i += (uint32_t)B) {
        uint8_t *d = m->mem + dst + i;
        int32_t v = asample(d, f) + asample(m->mem + src + i, f) * vol / 128;
        v = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
        switch (f) {
        case 0x0008u: d[0] = (uint8_t)((v >> 8) + 128); break;
        case 0x8008u: d[0] = (uint8_t)(int8_t)(v >> 8); break;
        case 0x8010u: d[0] = (uint8_t)v; d[1] = (uint8_t)(v >> 8); break;
        case 0x9010u: d[0] = (uint8_t)(v >> 8); d[1] = (uint8_t)v; break;
        case 0x0010u: v += 32768; d[0] = (uint8_t)v; d[1] = (uint8_t)(v >> 8); break;
        case 0x1010u: v += 32768; d[0] = (uint8_t)(v >> 8); d[1] = (uint8_t)v; break;
        default: return 0;              /* (float: not mixed) */
        }
    }
    return 0;
}

/* one sample of the program's buffer as a signed 16-bit value */
static int32_t asample(const uint8_t *p, uint32_t f)
{
    switch (f) {
    case 0x0008u: return ((int32_t)p[0] - 128) << 8;
    case 0x8008u: return (int32_t)(int8_t)p[0] << 8;
    case 0x8010u: return (int16_t)(p[0] | p[1] << 8);
    case 0x9010u: return (int16_t)(p[0] << 8 | p[1]);
    case 0x0010u: return (int32_t)(p[0] | p[1] << 8) - 32768;
    case 0x1010u: return (int32_t)(p[0] << 8 | p[1]) - 32768;
    case 0x8120u: case 0x9120u: {
        uint32_t v = f == 0x9120u ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]
                                  : (uint32_t)p[3] << 24 | (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
        float x;
        memcpy(&x, &v, 4);
        x = x > 1.0f ? 1.0f : x < -1.0f ? -1.0f : x;
        return (int32_t)(x * 32767.0f);
    }
    }
    return 0;
}

static void audio2_pump(qrx_mos_t *m)
{
    static uint32_t *out;
    static size_t cap;
    static int busy;
    int q;
    if (!T.aopen || T.apaused || busy || (q = qrx_mos_ahi_raw_queued()) < 0)
        return;
    busy = 1;                           /* (the callback may call into SDL again) */
    while ((uint32_t)q < MIX_LEAD && !m->exited) {
        uint32_t args[3], Bps = (T.afmt & 0xFFu) / 8u, fr = Bps * T.ach, n = 0, took;
        double step = (double)T.freq / 48000.0;
        /* the frames of one buffer at 48 kHz: 22050 Hz with 4096 samples are 8916 */
        size_t need = (size_t)((double)T.asamples / step) + 2u;
        if (need > cap) {
            uint32_t *o = (uint32_t *)realloc(out, need * sizeof(*out));
            if (!o)
                break;
            out = o;
            cap = need;
        }
        memset(m->mem + T.abuf, (T.afmt & 0x8000u) ? 0 : 0x80, T.alen);
        args[0] = T.ud;
        args[1] = T.abuf;
        args[2] = T.alen;
        qrx_mos_call_ppc(m, T.cb, args, 3);
        while (T.aphase < T.asamples && n < cap) {
            const uint8_t *p = m->mem + T.abuf + (uint32_t)T.aphase * fr;
            int32_t l = asample(p, T.afmt), r = T.ach == 2 ? asample(p + Bps, T.afmt) : l;
            l = l > 32767 ? 32767 : l < -32768 ? -32768 : l;
            r = r > 32767 ? 32767 : r < -32768 ? -32768 : r;
            out[n++] = ((uint32_t)(uint16_t)l << 16) | (uint16_t)r;
            T.aphase += step;
        }
        T.aphase -= T.asamples;
        took = qrx_mos_ahi_raw_push(out, n);
        q += (int)took;
        if (took < n)
            break;
    }
    busy = 0;
}

/* ------------------------------------------------------------------------------- the rest */

uint32_t S2_SDL_Quit(qrx_mos_t *m)
{
    S2_SDL_CloseAudioDevice(m);
    win_close(m);
    return 0;
}
uint32_t S2_SDL_GetBasePath(qrx_mos_t *m) { return qrx_mos_perm_str(m, "PROGDIR:"); }
uint32_t S2_SDL_GetPrefPath(qrx_mos_t *m) { return qrx_mos_perm_str(m, "PROGDIR:"); }

/* ----------------------------------------------------------------------- RWops (SDL2) */

/* SDL2's SDL_RWops: size 0, seek 4, read 8, write 12, close 16, type 20, here the host slot at 24.
 * The function pointers are sdl2.library's own SDL_RWsize/seek/read/write/close vectors, which
 * take the same arguments; a program's own RWops are called through its pointers. */
#define RW2_MAGIC 0x51525832u

static uint32_t rw2_new(qrx_mos_t *m, FILE *f, uint32_t mem, uint32_t size)
{
    uint32_t rw, i;
    for (i = 0; i < 64 && S.rw[i].used; i++)
        ;
    if (i == 64 || !(rw = qrx_mos_alloc(m, 40, CLEAR))) {
        if (f)
            fclose(f);
        return 0;
    }
    S.rw[i].used = 1;
    S.rw[i].f = f;
    S.rw[i].mem = mem;
    S.rw[i].size = size;
    S.rw[i].pos = 0;
    {
        static const char *const ops[] = { "SDL_RWsize", "SDL_RWseek", "SDL_RWread", "SDL_RWwrite", "SDL_RWclose" };
        unsigned k, j;
        for (k = 0; k < 5; k++)
            for (j = 0; j < sizeof(sdl2_funcs) / sizeof(sdl2_funcs[0]); j++)
                if (!strcmp(sdl2_funcs[j].name, ops[k]))
                    WR32(rw + 4 * k, vec(m, "sdl2.library", -sdl2_funcs[j].lvo));
    }
    WR32(rw + 20, RW2_MAGIC);
    WR32(rw + 24, i + 1);
    return rw;
}

static sdl_rw_t *rw2_get(qrx_mos_t *m, uint32_t rw)
{
    uint32_t i;
    if (!rw || RD32(rw + 20) != RW2_MAGIC)
        return NULL;
    i = RD32(rw + 24);
    return i >= 1 && i <= 64 && S.rw[i - 1].used ? &S.rw[i - 1] : NULL;
}

static int64_t rw2_seek(qrx_mos_t *m, uint32_t rw, int64_t off, int whence)
{
    sdl_rw_t *r = rw2_get(m, rw);
    if (!r) {
        /* SysV: rw in r3, the 64-bit offset in r5:r6, whence in r7; the result in r3:r4 */
        uint32_t fn = rw ? RD32(rw + 4) : 0, b[5] = { rw, 0, (uint32_t)((uint64_t)off >> 32), (uint32_t)off, (uint32_t)whence };
        return fn ? (int64_t)(int32_t)qrx_mos_call_ppc(m, fn, b, 5) : -1;
    }
    if (r->f) {
        if (fseek(r->f, (long)off, whence))
            return -1;
        return ftell(r->f);
    }
    {
        int64_t p = whence == 0 ? off : whence == 1 ? (int64_t)r->pos + off : (int64_t)r->size + off;
        if (p < 0 || p > (int64_t)r->size)
            return -1;
        r->pos = (uint32_t)p;
        return p;
    }
}

static uint32_t rw2_read(qrx_mos_t *m, uint32_t rw, uint32_t dst, uint32_t size, uint32_t n)
{
    sdl_rw_t *r = rw2_get(m, rw);
    uint32_t want, got;
    if (!r) {
        uint32_t fn = rw ? RD32(rw + 8) : 0, a[4] = { rw, dst, size, n };
        return fn ? qrx_mos_call_ppc(m, fn, a, 4) : 0;
    }
    if (!size || !n)
        return 0;
    want = size * n;
    if (r->f)
        got = (uint32_t)fread(m->mem + dst, 1, want, r->f);
    else {
        got = r->pos < r->size ? r->size - r->pos : 0;
        if (got > want)
            got = want;
        memmove(m->mem + dst, m->mem + r->mem + r->pos, got);
        r->pos += got;
    }
    return got / size;
}

static int rw2_close(qrx_mos_t *m, uint32_t rw)
{
    sdl_rw_t *r = rw2_get(m, rw);
    if (!r) {
        uint32_t fn = rw ? RD32(rw + 16) : 0, a[1] = { rw };
        return fn ? (int)qrx_mos_call_ppc(m, fn, a, 1) : -1;
    }
    if (r->f)
        fclose(r->f);
    memset(r, 0, sizeof(*r));
    WR32(rw + 20, 0);
    qrx_mos_dealloc(m, rw);
    return 0;
}

static FILE *open_guest(qrx_mos_t *m, uint32_t name, const char *mode)
{
    char n[512], host[1024];
    FILE *f;
    qrx_mos_str(m, name, n, sizeof(n));
    if (!qrx_mos_host_path(m, n, host, sizeof(host)) || !(f = fopen(host, mode))) {
        char e[600];
        snprintf(e, sizeof(e), "Couldn't open %s", n);
        set_error(m, e);
        return NULL;
    }
    return f;
}

uint32_t S2_SDL_RWFromFile(qrx_mos_t *m)
{
    char mode[8] = "rb";
    FILE *f;
    if (R(4))
        qrx_mos_str(m, R(4), mode, sizeof(mode));
    f = open_guest(m, R(3), mode[0] ? mode : "rb");
    return f ? rw2_new(m, f, 0, 0) : 0;
}
uint32_t S2_SDL_RWFromMem(qrx_mos_t *m) { return rw2_new(m, NULL, R(3), R(4)); }
uint32_t S2_SDL_RWFromConstMem(qrx_mos_t *m) { return rw2_new(m, NULL, R(3), R(4)); }
uint32_t S2_SDL_RWsize(qrx_mos_t *m)
{
    sdl_rw_t *r = rw2_get(m, R(3));
    int64_t n = -1;
    if (r && r->f) {
        long p = ftell(r->f);
        fseek(r->f, 0, SEEK_END);
        n = ftell(r->f);
        fseek(r->f, p, SEEK_SET);
    } else if (r)
        n = r->size;
    R(4) = (uint32_t)n;
    return (uint32_t)((uint64_t)n >> 32);
}
uint32_t S2_SDL_RWseek(qrx_mos_t *m)
{
    int64_t off = (int64_t)((uint64_t)R(5) << 32 | R(6)), p = rw2_seek(m, R(3), off, (int)R(7));
    R(4) = (uint32_t)p;
    return (uint32_t)((uint64_t)p >> 32);
}
uint32_t S2_SDL_RWtell(qrx_mos_t *m)
{
    int64_t p = rw2_seek(m, R(3), 0, 1);
    R(4) = (uint32_t)p;
    return (uint32_t)((uint64_t)p >> 32);
}
uint32_t S2_SDL_RWread(qrx_mos_t *m) { return rw2_read(m, R(3), R(4), R(5), R(6)); }
uint32_t S2_SDL_RWwrite(qrx_mos_t *m)
{
    sdl_rw_t *r = rw2_get(m, R(3));
    uint32_t want = R(5) * R(6);
    if (!r || !R(5))
        return 0;
    if (r->f)
        return (uint32_t)(fwrite(m->mem + R(4), 1, want, r->f) / R(5));
    if (r->pos + want > r->size)
        want = r->size - r->pos;
    memmove(m->mem + r->mem + r->pos, m->mem + R(4), want);
    r->pos += want;
    return want / R(5);
}
uint32_t S2_SDL_RWclose(qrx_mos_t *m) { return (uint32_t)rw2_close(m, R(3)); }

/* the whole of a RWops in host memory (freed by the caller) */
static uint8_t *rw2_slurp(qrx_mos_t *m, uint32_t rw, uint32_t *len)
{
    uint32_t tmp, got = 0, cap = 1u << 16;
    uint8_t *d = NULL;
    *len = 0;
    if (!rw || !(tmp = qrx_mos_alloc(m, 65536, 0)))
        return NULL;
    for (;;) {
        uint32_t n = rw2_read(m, rw, tmp, 1, 65536);
        uint8_t *nd;
        if (!n || n > 65536)
            break;
        if (!d || got + n > cap) {
            while (got + n > cap)
                cap *= 2;
            nd = (uint8_t *)realloc(d, cap);
            if (!nd)
                break;
            d = nd;
        }
        memcpy(d + got, m->mem + tmp, n);
        got += n;
        if (got > (64u << 20))
            break;
    }
    qrx_mos_dealloc(m, tmp);
    *len = got;
    return d;
}

static uint8_t *file_slurp(qrx_mos_t *m, uint32_t name, uint32_t *len)
{
    FILE *f = open_guest(m, name, "rb");
    uint8_t *d = NULL;
    long n;
    *len = 0;
    if (!f)
        return NULL;
    if (!fseek(f, 0, SEEK_END) && (n = ftell(f)) > 0 && n < (64L << 20) && !fseek(f, 0, SEEK_SET) &&
        (d = (uint8_t *)malloc((size_t)n)) && fread(d, 1, (size_t)n, f) == (size_t)n)
        *len = (uint32_t)n;
    else {
        free(d);
        d = NULL;
    }
    fclose(f);
    return d;
}

/* ------------------------------------------------------------------ WAV, audio conversion */

/* SDL_LoadWAV_RW(src, freesrc, spec, &buf, &len): PCM 8/16 bit as it is (U8, S16LSB) */
/* a WAVE file's PCM samples into a new guest buffer (SDL_FreeWAV), its format into spec */
static uint32_t load_wav(qrx_mos_t *m, uint8_t *d, uint32_t n, uint32_t spec, uint32_t pbuf, uint32_t plen)
{
    uint32_t p = 12, buf, rate = 0, ch = 0, bits = 0, fmt = 0, data = 0, dlen = 0;
    if (!d || n < 12 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WAVE", 4)) {
        free(d);
        set_error(m, "Not a WAVE file");
        return 0;
    }
    while (p + 8 <= n) {
        uint32_t len = d[p + 4] | d[p + 5] << 8 | d[p + 6] << 16 | (uint32_t)d[p + 7] << 24;
        if (!memcmp(d + p, "fmt ", 4) && len >= 16 && p + 24 <= n) {
            fmt = d[p + 8] | d[p + 9] << 8;
            ch = d[p + 10] | d[p + 11] << 8;
            rate = d[p + 12] | d[p + 13] << 8 | d[p + 14] << 16 | (uint32_t)d[p + 15] << 24;
            bits = d[p + 22] | d[p + 23] << 8;
        } else if (!memcmp(d + p, "data", 4)) {
            data = p + 8;
            dlen = len > n - data ? n - data : len;
            break;
        }
        p += 8 + len + (len & 1);
    }
    if ((fmt != 1 && fmt != 3) || !data || !ch || (bits != 8 && bits != 16 && !(fmt == 3 && bits == 32))) {
        free(d);
        set_error(m, "Unsupported WAVE format");
        return 0;
    }
    buf = qrx_mos_alloc(m, dlen ? dlen : 1, 0);
    if (!buf) {
        free(d);
        return 0;
    }
    memcpy(m->mem + buf, d + data, dlen);
    free(d);
    if (spec) {
        WR32(spec, rate);
        WR16(spec + 4, fmt == 3 ? 0x8120u : bits == 8 ? 0x0008u : 0x8010u);
        WR8(spec + 6, ch);
        WR8(spec + 7, bits == 8 ? 0x80 : 0);
        WR16(spec + 8, 4096);
        WR32(spec + 12, 0);
        WR32(spec + 16, 0);
        WR32(spec + 20, 0);
    }
    if (pbuf) WR32(pbuf, buf);
    if (plen) WR32(plen, dlen);
    return spec;
}
uint32_t S2_SDL_LoadWAV_RW(qrx_mos_t *m)
{
    uint32_t src = R(3), n;
    uint8_t *d = rw2_slurp(m, src, &n);
    if (R(4))
        rw2_close(m, src);
    return load_wav(m, d, n, R(5), R(6), R(7));
}
uint32_t S2_SDL_FreeWAV(qrx_mos_t *m) { if (R(3)) qrx_mos_dealloc(m, R(3)); return 0; }

/* powersdl's (SDL 1.2) SDL_LoadWAV_RW(src, freesrc, spec, &buf, &len): SDL_mixer linked into a
 * program loads its samples with it */
static uint8_t *rw12_slurp(qrx_mos_t *m, uint32_t rw, uint32_t *len);
uint32_t S_SDL_LoadWAV_RW(qrx_mos_t *m)
{
    uint32_t src = R(4), n;
    uint8_t *d = rw12_slurp(m, src, &n);
    if (R(5) && src)
        rw_close(m, src);
    return load_wav(m, d, n, R(6), R(7), R(8));
}
uint32_t S_SDL_FreeWAV(qrx_mos_t *m) { if (R(4)) qrx_mos_dealloc(m, R(4)); return 0; }

/* SDL_AudioCVT (packed): needed 0, src_format 4, dst_format 6, rate_incr 8, buf 16, len 20,
 * len_cvt 24, len_mult 28, len_ratio 32, filters 40, filter_index 80; here the channels and
 * rates in filters[0..3] (the program never calls them itself) */
static void wr_double(qrx_mos_t *m, uint32_t a, double v)
{
    uint64_t b;
    memcpy(&b, &v, 8);
    WR32(a, (uint32_t)(b >> 32));
    WR32(a + 4, (uint32_t)b);
}

uint32_t S2_SDL_BuildAudioCVT(qrx_mos_t *m)
{
    uint32_t cvt = R(3), sf = R(4) & 0xFFFFu, sc = R(5) & 0xFFu, sr = R(6), df = R(7) & 0xFFFFu, dc = R(8) & 0xFFu, dr = R(9);
    double ratio;
    uint32_t mult;
    if (!cvt || !afmt_ok(sf) || !afmt_ok(df) || !sc || !dc || !sr || !dr) {
        set_error(m, "Invalid audio conversion");
        return (uint32_t)-1;
    }
    memset(m->mem + cvt, 0, 84);
    ratio = (double)((df & 0xFF) / 8 * dc) / (double)((sf & 0xFF) / 8 * sc) * (double)dr / (double)sr;
    mult = (uint32_t)ratio + 1u;
    if (mult < 1)
        mult = 1;
    WR32(cvt, sf != df || sc != dc || sr != dr);
    WR16(cvt + 4, sf);
    WR16(cvt + 6, df);
    wr_double(m, cvt + 8, (double)dr / (double)sr);
    WR32(cvt + 28, mult);
    wr_double(m, cvt + 32, ratio);
    WR32(cvt + 40, sc);
    WR32(cvt + 44, sr);
    WR32(cvt + 48, dc);
    WR32(cvt + 52, dr);
    return RD32(cvt);
}

static void put_sample(uint8_t *p, uint32_t f, int32_t v)
{
    switch (f) {
    case 0x0008u: p[0] = (uint8_t)((v >> 8) + 128); break;
    case 0x8008u: p[0] = (uint8_t)(v >> 8); break;
    case 0x8010u: p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); break;
    case 0x9010u: p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; break;
    case 0x0010u: v += 32768; p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); break;
    case 0x1010u: v += 32768; p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; break;
    case 0x8120u: case 0x9120u: {
        float x = (float)v / 32768.0f;
        uint32_t b;
        memcpy(&b, &x, 4);
        if (f == 0x9120u) { p[0] = (uint8_t)(b >> 24); p[1] = (uint8_t)(b >> 16); p[2] = (uint8_t)(b >> 8); p[3] = (uint8_t)b; }
        else { p[3] = (uint8_t)(b >> 24); p[2] = (uint8_t)(b >> 16); p[1] = (uint8_t)(b >> 8); p[0] = (uint8_t)b; }
        break;
    }
    }
}

uint32_t S2_SDL_ConvertAudio(qrx_mos_t *m)
{
    uint32_t cvt = R(3), sf = RD16(cvt + 4), df = RD16(cvt + 6), buf = RD32(cvt + 16), len = RD32(cvt + 20);
    uint32_t sc = RD32(cvt + 40), sr = RD32(cvt + 44), dc = RD32(cvt + 48), dr = RD32(cvt + 52);
    uint32_t sB = (sf & 0xFFu) / 8u, dB = (df & 0xFFu) / 8u, inn, outn, i, c;
    uint8_t *in;
    if (!buf || !sc || !dc || !sr || !dr)
        return (uint32_t)-1;
    if (!RD32(cvt)) {
        WR32(cvt + 24, len);
        return 0;
    }
    inn = len / (sB * sc);
    outn = (uint32_t)((uint64_t)inn * dr / sr);
    in = (uint8_t *)malloc(len ? len : 1);
    if (!in)
        return (uint32_t)-1;
    memcpy(in, m->mem + buf, len);
    for (i = 0; i < outn; i++) {
        uint32_t s = (uint32_t)((uint64_t)i * sr / dr);
        const uint8_t *fr = in + (size_t)s * sB * sc;
        int32_t v[2];
        v[0] = asample(fr, sf);
        v[1] = sc > 1 ? asample(fr + sB, sf) : v[0];
        for (c = 0; c < dc; c++) {
            int32_t x = dc == 1 && sc > 1 ? (v[0] + v[1]) / 2 : v[c < 2 ? c : 1];
            put_sample(m->mem + buf + (i * dc + c) * dB, df, x);
        }
    }
    free(in);
    WR32(cvt + 24, outn * dc * dB);
    return 0;
}

/* powersdl's: the same SDL_AudioCVT, the arguments one register further on (base in r3) */
static uint32_t shifted(qrx_mos_t *m, uint32_t (*fn)(qrx_mos_t *))
{
    uint32_t keep[8], i, r;
    for (i = 0; i < 8; i++) {
        keep[i] = R(3 + i);
        R(3 + i) = R(4 + i);
    }
    r = fn(m);
    for (i = 0; i < 8; i++)
        R(3 + i) = keep[i];
    return r;
}
uint32_t S_SDL_BuildAudioCVT(qrx_mos_t *m) { return shifted(m, S2_SDL_BuildAudioCVT); }
uint32_t S_SDL_ConvertAudio(qrx_mos_t *m) { return shifted(m, S2_SDL_ConvertAudio); }

/* ------------------------------------------------------------------- surface conversion */

static void from_argb(uint8_t *p, uint32_t f, uint32_t c)
{
    uint32_t a = c >> 24, r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255, v;
    switch (f) {
    case PF_RGB24: p[0] = (uint8_t)r; p[1] = (uint8_t)g; p[2] = (uint8_t)b; return;
    case PF_BGR24: p[0] = (uint8_t)b; p[1] = (uint8_t)g; p[2] = (uint8_t)r; return;
    case PF_RGB565: v = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3; p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; return;
    case PF_RGB555: case PF_ARGB1555:
        v = (r >> 3) << 10 | (g >> 3) << 5 | b >> 3 | (f == PF_ARGB1555 && a >= 128 ? 0x8000u : 0);
        p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; return;
    case PF_RGBA8888: v = r << 24 | g << 16 | b << 8 | a; break;
    case PF_ABGR8888: v = a << 24 | b << 16 | g << 8 | r; break;
    case PF_BGRA8888: v = b << 24 | g << 16 | r << 8 | a; break;
    default: v = c; break;              /* ARGB8888, RGB888 */
    }
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

/* SDL_ConvertSurfaceFormat(src, format, flags) */
uint32_t S2_SDL_ConvertSurfaceFormat(qrx_mos_t *m)
{
    uint32_t src = R(3), f = R(4), sf, dst, sp, dp, spitch, dpitch;
    int w, h, x, y, sB, dB, bpp;
    uint32_t mk[4];
    if (!src || !pf_masks(f, &bpp, mk)) {
        set_error(m, "Unsupported pixel format");
        return 0;
    }
    sf = RD32(RD32(src + 4));
    w = (int)RD32(src + 8);
    h = (int)RD32(src + 12);
    if (!pf_masks(sf, &bpp, mk)) {
        set_error(m, "Unsupported pixel format");
        return 0;
    }
    sB = RD8(RD32(src + 4) + 9);
    dst = surface2(m, w, h, f, 0, 0);
    if (!dst)
        return 0;
    dB = RD8(RD32(dst + 4) + 9);
    sp = RD32(src + 20);
    dp = RD32(dst + 20);
    spitch = RD32(src + 16);
    dpitch = RD32(dst + 16);
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++)
            from_argb(m->mem + dp + (uint32_t)y * dpitch + (uint32_t)(x * dB), f,
                      to_argb(m->mem + sp + (uint32_t)y * spitch + (uint32_t)(x * sB), sf));
    return dst;
}

/* SDL2 surface state the guest structure has no public room for: colour key, blend mode and
 * colour/alpha modulation, by surface address */
typedef struct {
    uint32_t s, key;
    int keyed, blend, blend_set;
    uint8_t mod[4];
} surfx_t;
static surfx_t surfx[512];

static surfx_t *surfx_of(qrx_mos_t *m, uint32_t s, int make)
{
    unsigned i, free_i = 512;
    for (i = 0; i < 512; i++) {
        if (surfx[i].s == s)
            return &surfx[i];
        if (!surfx[i].s && free_i == 512)
            free_i = i;
    }
    if (!make || free_i == 512)
        return NULL;
    memset(&surfx[free_i], 0, sizeof(surfx[free_i]));
    surfx[free_i].s = s;
    memset(surfx[free_i].mod, 255, 4);
    (void)m;
    return &surfx[free_i];
}
static void surfx_drop(uint32_t s)
{
    unsigned i;
    for (i = 0; i < 512; i++)
        if (surfx[i].s == s)
            surfx[i].s = 0;
}
/* SDL_BLENDMODE_BLEND for a surface with an alpha mask unless the program set another */
static int surf_blend(qrx_mos_t *m, uint32_t s)
{
    surfx_t *x = surfx_of(m, s, 0);
    if (x && x->blend_set)
        return x->blend;
    return RD32(RD32(s + 4) + 24) ? 1 : 0;
}

static uint32_t px_rd(const uint8_t *p, int B)
{
    switch (B) {
    case 1: return p[0];
    case 2: return (uint32_t)p[0] << 8 | p[1];
    case 3: return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
    }
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}
static void px_wr(uint8_t *p, int B, uint32_t v)
{
    switch (B) {
    case 1: p[0] = (uint8_t)v; return;
    case 2: p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; return;
    case 3: p[0] = (uint8_t)(v >> 16); p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)v; return;
    }
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

/* the surface's pixel at (x,y) as 0xAARRGGBB; INDEX8 through its palette (grey without one) */
static uint32_t surf_argb(qrx_mos_t *m, uint32_t s, uint32_t f, int B, const uint8_t *p)
{
    if (B == 1) {
        uint32_t pal = RD32(RD32(s + 4) + 4), n, c;
        if (pal && (n = RD32(pal)) && p[0] < n) {
            c = RD32(pal + 4) + 4u * p[0];        /* SDL_Color r, g, b, a */
            return (uint32_t)RD8(c + 3) << 24 | (uint32_t)RD8(c) << 16 | (uint32_t)RD8(c + 1) << 8 | RD8(c + 2);
        }
        return 0xFF000000u | (uint32_t)p[0] * 0x010101u;
    }
    return to_argb(p, f);
}

static int clip_get(qrx_mos_t *m, uint32_t s, int *x, int *y, int *w, int *h)
{
    *x = (int)RD32(s + 36); *y = (int)RD32(s + 40); *w = (int)RD32(s + 44); *h = (int)RD32(s + 48);
    return *w > 0 && *h > 0;
}

/* blit src rectangle (sx,sy,w,h) to dst at (dx,dy), all inside both surfaces */
static void blit2(qrx_mos_t *m, uint32_t src, int sx, int sy, uint32_t dst, int dx, int dy, int w, int h)
{
    uint32_t sf = RD32(RD32(src + 4)), df = RD32(RD32(dst + 4));
    int sB = RD8(RD32(src + 4) + 9), dB = RD8(RD32(dst + 4) + 9), i, j;
    uint32_t sp = RD32(src + 20), dp = RD32(dst + 20), spitch = RD32(src + 16), dpitch = RD32(dst + 16);
    surfx_t *x = surfx_of(m, src, 0);
    int keyed = x && x->keyed, blend = surf_blend(m, src);
    uint8_t mod[4] = { 255, 255, 255, 255 };
    if (x)
        memcpy(mod, x->mod, 4);
    if (!sp || !dp || w <= 0 || h <= 0)
        return;
    if (sf == df && !keyed && !blend && sB == dB && mod[0] == 255 && mod[1] == 255 && mod[2] == 255) {
        for (j = 0; j < h; j++)
            memmove(m->mem + dp + (uint32_t)(dy + j) * dpitch + (uint32_t)(dx * dB),
                    m->mem + sp + (uint32_t)(sy + j) * spitch + (uint32_t)(sx * sB), (size_t)w * (size_t)sB);
        return;
    }
    for (j = 0; j < h; j++) {
        const uint8_t *s = m->mem + sp + (uint32_t)(sy + j) * spitch + (uint32_t)(sx * sB);
        uint8_t *d = m->mem + dp + (uint32_t)(dy + j) * dpitch + (uint32_t)(dx * dB);
        for (i = 0; i < w; i++, s += sB, d += dB) {
            uint32_t c, a, o, r, g, b;
            if (keyed && px_rd(s, sB) == x->key)
                continue;
            c = surf_argb(m, src, sf, sB, s);
            if (mod[0] != 255 || mod[1] != 255 || mod[2] != 255)
                c = (c & 0xFF000000u) | ((c >> 16 & 255) * mod[0] / 255) << 16 | ((c >> 8 & 255) * mod[1] / 255) << 8 |
                    (c & 255) * mod[2] / 255;
            if (blend) {
                a = (c >> 24) * mod[3] / 255;
                if (!a)
                    continue;
                if (a < 255) {
                    o = dB == 1 ? 0 : to_argb(d, df);
                    r = ((c >> 16 & 255) * a + (o >> 16 & 255) * (255 - a)) / 255;
                    g = ((c >> 8 & 255) * a + (o >> 8 & 255) * (255 - a)) / 255;
                    b = ((c & 255) * a + (o & 255) * (255 - a)) / 255;
                    c = ((o >> 24) + a * (255 - (o >> 24)) / 255) << 24 | r << 16 | g << 8 | b;
                }
            }
            if (dB == 1)
                d[0] = (uint8_t)((c >> 16 & 255) * 30 / 100 + (c >> 8 & 255) * 59 / 100 + (c & 255) * 11 / 100);
            else
                from_argb(d, df, c);
        }
    }
}

/* SDL_UpperBlit(src, srcrect, dst, dstrect): clips to src and to dst's clip rectangle, writes the
 * rectangle drawn back to dstrect */
uint32_t S2_SDL_UpperBlit(qrx_mos_t *m)
{
    uint32_t src = R(3), sr = R(4), dst = R(5), dr = R(6);
    int sx = 0, sy = 0, w, h, dx = 0, dy = 0, cx, cy, cw, ch;
    if (!src || !dst) {
        set_error2(m, "SDL_UpperBlit: passed a NULL surface");
        return (uint32_t)-1;
    }
    w = (int)RD32(src + 8);
    h = (int)RD32(src + 12);
    if (sr) {
        sx = (int)RD32(sr); sy = (int)RD32(sr + 4); w = (int)RD32(sr + 8); h = (int)RD32(sr + 12);
    }
    if (dr) {
        dx = (int)RD32(dr); dy = (int)RD32(dr + 4);
    }
    if (sx < 0) { dx -= sx; w += sx; sx = 0; }
    if (sy < 0) { dy -= sy; h += sy; sy = 0; }
    if (sx + w > (int)RD32(src + 8)) w = (int)RD32(src + 8) - sx;
    if (sy + h > (int)RD32(src + 12)) h = (int)RD32(src + 12) - sy;
    clip_get(m, dst, &cx, &cy, &cw, &ch);
    if (dx < cx) { sx += cx - dx; w -= cx - dx; dx = cx; }
    if (dy < cy) { sy += cy - dy; h -= cy - dy; dy = cy; }
    if (dx + w > cx + cw) w = cx + cw - dx;
    if (dy + h > cy + ch) h = cy + ch - dy;
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    if (dr) {
        WR32(dr, (uint32_t)dx); WR32(dr + 4, (uint32_t)dy); WR32(dr + 8, (uint32_t)w); WR32(dr + 12, (uint32_t)h);
    }
    blit2(m, src, sx, sy, dst, dx, dy, w, h);
    return 0;
}
/* SDL_LowerBlit: the rectangles are already clipped */
uint32_t S2_SDL_LowerBlit(qrx_mos_t *m)
{
    uint32_t src = R(3), sr = R(4), dst = R(5), dr = R(6);
    if (!src || !dst || !sr || !dr)
        return S2_SDL_UpperBlit(m);
    blit2(m, src, (int)RD32(sr), (int)RD32(sr + 4), dst, (int)RD32(dr), (int)RD32(dr + 4), (int)RD32(sr + 8),
          (int)RD32(sr + 12));
    return 0;
}

/* SDL_UpperBlitScaled(src, srcrect, dst, dstrect): nearest neighbour */
uint32_t S2_SDL_UpperBlitScaled(qrx_mos_t *m)
{
    uint32_t src = R(3), sr = R(4), dst = R(5), dr = R(6);
    int sx = 0, sy = 0, sw, sh, dx = 0, dy = 0, dw, dh, cx, cy, cw, ch, i, j;
    uint32_t sf, df;
    int sB, dB;
    if (!src || !dst)
        return (uint32_t)-1;
    sw = (int)RD32(src + 8); sh = (int)RD32(src + 12);
    dw = (int)RD32(dst + 8); dh = (int)RD32(dst + 12);
    if (sr) { sx = (int)RD32(sr); sy = (int)RD32(sr + 4); sw = (int)RD32(sr + 8); sh = (int)RD32(sr + 12); }
    if (dr) { dx = (int)RD32(dr); dy = (int)RD32(dr + 4); dw = (int)RD32(dr + 8); dh = (int)RD32(dr + 12); }
    if (sw == dw && sh == dh)
        return S2_SDL_UpperBlit(m);
    if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0)
        return 0;
    sf = RD32(RD32(src + 4)); df = RD32(RD32(dst + 4));
    sB = RD8(RD32(src + 4) + 9); dB = RD8(RD32(dst + 4) + 9);
    clip_get(m, dst, &cx, &cy, &cw, &ch);
    for (j = dy < cy ? cy : dy; j < dy + dh && j < cy + ch; j++) {
        int ty = sy + (int)((int64_t)(j - dy) * sh / dh);
        if (ty < 0 || ty >= (int)RD32(src + 12))
            continue;
        for (i = dx < cx ? cx : dx; i < dx + dw && i < cx + cw; i++) {
            int tx = sx + (int)((int64_t)(i - dx) * sw / dw);
            uint8_t *s, *d;
            uint32_t c;
            if (tx < 0 || tx >= (int)RD32(src + 8))
                continue;
            s = m->mem + RD32(src + 20) + (uint32_t)ty * RD32(src + 16) + (uint32_t)(tx * sB);
            d = m->mem + RD32(dst + 20) + (uint32_t)j * RD32(dst + 16) + (uint32_t)(i * dB);
            c = surf_argb(m, src, sf, sB, s);
            if (surf_blend(m, src) && (c >> 24) < 128)
                continue;
            from_argb(d, df, c);
        }
    }
    return 0;
}
uint32_t S2_SDL_LowerBlitScaled(qrx_mos_t *m) { return S2_SDL_UpperBlitScaled(m); }

static void fill2(qrx_mos_t *m, uint32_t dst, uint32_t rect, uint32_t color)
{
    int x, y, w, h, cx, cy, cw, ch, i, j, B = RD8(RD32(dst + 4) + 9);
    uint32_t dp = RD32(dst + 20), pitch = RD32(dst + 16);
    clip_get(m, dst, &cx, &cy, &cw, &ch);
    x = cx; y = cy; w = cw; h = ch;
    if (rect) {
        x = (int)RD32(rect); y = (int)RD32(rect + 4); w = (int)RD32(rect + 8); h = (int)RD32(rect + 12);
    }
    if (x < cx) { w -= cx - x; x = cx; }
    if (y < cy) { h -= cy - y; y = cy; }
    if (x + w > cx + cw) w = cx + cw - x;
    if (y + h > cy + ch) h = cy + ch - y;
    if (!dp || w <= 0 || h <= 0)
        return;
    for (j = 0; j < h; j++) {
        uint8_t *d = m->mem + dp + (uint32_t)(y + j) * pitch + (uint32_t)(x * B);
        for (i = 0; i < w; i++, d += B)
            px_wr(d, B, color);
    }
}
/* SDL_FillRect(dst, rect, color): color is a pixel value of dst's format */
uint32_t S2_SDL_FillRect(qrx_mos_t *m)
{
    if (!R(3))
        return (uint32_t)-1;
    fill2(m, R(3), R(4), R(5));
    return 0;
}
uint32_t S2_SDL_FillRects(qrx_mos_t *m)
{
    uint32_t i;
    if (!R(3) || !R(4))
        return (uint32_t)-1;
    for (i = 0; i < R(5); i++)
        fill2(m, R(3), R(4) + 16u * i, R(6));
    return 0;
}

/* SDL_SetClipRect(surface, rect): SDL_TRUE when the rectangle meets the surface */
uint32_t S2_SDL_SetClipRect(qrx_mos_t *m)
{
    uint32_t s = R(3), r = R(4);
    int sw, sh, x = 0, y = 0, w, h;
    if (!s)
        return 0;
    sw = (int)RD32(s + 8); sh = (int)RD32(s + 12);
    w = sw; h = sh;
    if (r) {
        x = (int)RD32(r); y = (int)RD32(r + 4); w = (int)RD32(r + 8); h = (int)RD32(r + 12);
        if (x < 0) { w += x; x = 0; }
        if (y < 0) { h += y; y = 0; }
        if (x + w > sw) w = sw - x;
        if (y + h > sh) h = sh - y;
        if (w < 0) w = 0;
        if (h < 0) h = 0;
    }
    WR32(s + 36, (uint32_t)x); WR32(s + 40, (uint32_t)y); WR32(s + 44, (uint32_t)w); WR32(s + 48, (uint32_t)h);
    return w > 0 && h > 0;
}
uint32_t S2_SDL_GetClipRect(qrx_mos_t *m)
{
    uint32_t s = R(3), r = R(4), i;
    if (s && r)
        for (i = 0; i < 16; i += 4)
            WR32(r + i, RD32(s + 36 + i));
    return 0;
}

/* SDL_SetColorKey(surface, flag, key) */
uint32_t S2_SDL_SetColorKey(qrx_mos_t *m)
{
    surfx_t *x;
    if (!R(3) || !(x = surfx_of(m, R(3), 1)))
        return (uint32_t)-1;
    x->keyed = R(4) != 0;
    x->key = R(5);
    return 0;
}
uint32_t S2_SDL_GetColorKey(qrx_mos_t *m)
{
    surfx_t *x = R(3) ? surfx_of(m, R(3), 0) : NULL;
    if (!x || !x->keyed)
        return (uint32_t)-1;
    if (R(4))
        WR32(R(4), x->key);
    return 0;
}
uint32_t S2_SDL_SetSurfaceBlendMode(qrx_mos_t *m)
{
    surfx_t *x;
    if (!R(3) || !(x = surfx_of(m, R(3), 1)))
        return (uint32_t)-1;
    x->blend = R(4) != 0;               /* BLEND, ADD and MOD are drawn as BLEND */
    x->blend_set = 1;
    return 0;
}
uint32_t S2_SDL_GetSurfaceBlendMode(qrx_mos_t *m)
{
    if (R(3) && R(4))
        WR32(R(4), surf_blend(m, R(3)) ? 1u : 0u);
    return R(3) ? 0 : (uint32_t)-1;
}
uint32_t S2_SDL_SetSurfaceColorMod(qrx_mos_t *m)
{
    surfx_t *x;
    if (!R(3) || !(x = surfx_of(m, R(3), 1)))
        return (uint32_t)-1;
    x->mod[0] = (uint8_t)R(4); x->mod[1] = (uint8_t)R(5); x->mod[2] = (uint8_t)R(6);
    return 0;
}
uint32_t S2_SDL_SetSurfaceAlphaMod(qrx_mos_t *m)
{
    surfx_t *x;
    if (!R(3) || !(x = surfx_of(m, R(3), 1)))
        return (uint32_t)-1;
    x->mod[3] = (uint8_t)R(4);
    return 0;
}
uint32_t S2_SDL_SetSurfaceRLE(qrx_mos_t *m) { (void)m; return 0; }
/* SDL_ConvertSurface(src, fmt, flags): fmt is an SDL_PixelFormat */
uint32_t S2_SDL_ConvertSurface(qrx_mos_t *m)
{
    if (!R(4))
        return 0;
    R(4) = RD32(R(4));
    return S2_SDL_ConvertSurfaceFormat(m);
}
uint32_t S2_SDL_DuplicateSurface(qrx_mos_t *m)
{
    if (!R(3))
        return 0;
    R(4) = RD32(RD32(R(3) + 4));
    return S2_SDL_ConvertSurfaceFormat(m);
}

/* ----------------------------------------------------------------- renderer, continued */

/* SDL_CreateTextureFromSurface(renderer, surface): ARGB8888; the colour key becomes alpha 0 */
uint32_t S2_SDL_CreateTextureFromSurface(qrx_mos_t *m)
{
    uint32_t s = R(4), g, sf, sp, pitch;
    int w, h, B, x, y, keyed;
    surfx_t *sx;
    tex2_t *t;
    if (!s)
        return 0;
    w = (int)RD32(s + 8);
    h = (int)RD32(s + 12);
    sf = RD32(RD32(s + 4));
    B = RD8(RD32(s + 4) + 9);
    sp = RD32(s + 20);
    pitch = RD32(s + 16);
    sx = surfx_of(m, s, 0);
    keyed = sx && sx->keyed;
    R(4) = PF_ARGB8888;
    R(5) = 0;
    R(6) = (uint32_t)w;
    R(7) = (uint32_t)h;
    g = S2_SDL_CreateTexture(m);
    if (!g || !(t = tex_of(g)) || !sp)
        return g;
    for (y = 0; y < h; y++) {
        const uint8_t *p = m->mem + sp + (uint32_t)y * pitch;
        for (x = 0; x < w; x++, p += B) {
            uint32_t c = surf_argb(m, s, sf, B, p);
            if (keyed && px_rd(p, B) == sx->key)
                c &= 0x00FFFFFFu;
            t->px[(size_t)y * w + x] = c;
        }
    }
    t->blend = keyed || surf_blend(m, s);
    if (sx)
        memcpy(t->mod, sx->mod, 4);
    return g;
}

/* SDL_LockTexture(texture, rect, &pixels, &pitch): a guest buffer in the texture's format,
 * written back by SDL_UnlockTexture */
uint32_t S2_SDL_LockTexture(qrx_mos_t *m)
{
    tex2_t *t = tex_of(R(3));
    int x = 0, y = 0, w, h, i, j, bpp, B;
    uint32_t mk[4], pitch;
    if (!t)
        return (uint32_t)-1;
    w = t->w; h = t->h;
    if (R(4)) { x = (int)RD32(R(4)); y = (int)RD32(R(4) + 4); w = (int)RD32(R(4) + 8); h = (int)RD32(R(4) + 12); }
    pf_masks(t->fmt, &bpp, mk);
    B = bpp == 15 ? 2 : bpp / 8;
    pitch = (uint32_t)(w * B);
    if (t->lock)
        qrx_mos_dealloc(m, t->lock);
    t->lock = qrx_mos_alloc(m, pitch * (uint32_t)h + 4u, 0);
    if (!t->lock)
        return (uint32_t)-1;
    t->lx = x; t->ly = y; t->lw = w; t->lh = h;
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++)
            if (x + i >= 0 && x + i < t->w && y + j >= 0 && y + j < t->h)
                from_argb(m->mem + t->lock + (uint32_t)j * pitch + (uint32_t)(i * B), t->fmt,
                          t->px[(size_t)(y + j) * t->w + x + i]);
    if (R(5)) WR32(R(5), t->lock);
    if (R(6)) WR32(R(6), pitch);
    return 0;
}
uint32_t S2_SDL_UnlockTexture(qrx_mos_t *m)
{
    tex2_t *t = tex_of(R(3));
    int bpp, B;
    uint32_t mk[4], rect;
    if (!t || !t->lock)
        return 0;
    pf_masks(t->fmt, &bpp, mk);
    B = bpp == 15 ? 2 : bpp / 8;
    rect = qrx_mos_alloc(m, 16, 0);
    if (rect) {
        WR32(rect, (uint32_t)t->lx); WR32(rect + 4, (uint32_t)t->ly);
        WR32(rect + 8, (uint32_t)t->lw); WR32(rect + 12, (uint32_t)t->lh);
        R(4) = rect;
        R(5) = t->lock;
        R(6) = (uint32_t)(t->lw * B);
        S2_SDL_UpdateTexture(m);
        qrx_mos_dealloc(m, rect);
    }
    qrx_mos_dealloc(m, t->lock);
    t->lock = 0;
    return 0;
}

static void dot2(int x, int y, uint32_t c)
{
    int w = 1, h = 1, i, j;
    to_window(&x, &y, &w, &h);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    for (j = y; j < y + h; j++)
        for (i = x; i < x + w; i++)
            if (i >= 0 && j >= 0 && i < T.fw && j < T.fh)
                T.frame[(size_t)j * T.fw + i] = c;
}
static void line2(int x1, int y1, int x2, int y2, uint32_t c)
{
    int dx = abs(x2 - x1), dy = -abs(y2 - y1), sx = x1 < x2 ? 1 : -1, sy = y1 < y2 ? 1 : -1, e = dx + dy, n = 0;
    for (;;) {
        dot2(x1, y1, c);
        if ((x1 == x2 && y1 == y2) || ++n > 20000)
            break;
        if (2 * e >= dy) { e += dy; x1 += sx; }
        if (2 * e <= dx) { e += dx; y1 += sy; }
    }
}
static uint32_t dcolor(void) { return 0xFF000000u | (uint32_t)T.dc[0] << 16 | (uint32_t)T.dc[1] << 8 | T.dc[2]; }
uint32_t S2_SDL_RenderDrawPoint(qrx_mos_t *m)
{
    if (!frame2())
        return (uint32_t)-1;
    dot2((int)R(4), (int)R(5), dcolor());
    return 0;
}
uint32_t S2_SDL_RenderDrawPoints(qrx_mos_t *m)
{
    uint32_t i;
    if (!frame2() || !R(4))
        return (uint32_t)-1;
    for (i = 0; i < R(5); i++)
        dot2((int)RD32(R(4) + 8 * i), (int)RD32(R(4) + 8 * i + 4), dcolor());
    return 0;
}
uint32_t S2_SDL_RenderDrawLine(qrx_mos_t *m)
{
    if (!frame2())
        return (uint32_t)-1;
    line2((int)R(4), (int)R(5), (int)R(6), (int)R(7), dcolor());
    return 0;
}
uint32_t S2_SDL_RenderDrawLines(qrx_mos_t *m)
{
    uint32_t i;
    if (!frame2() || !R(4))
        return (uint32_t)-1;
    for (i = 1; i < R(5); i++)
        line2((int)RD32(R(4) + 8 * (i - 1)), (int)RD32(R(4) + 8 * (i - 1) + 4), (int)RD32(R(4) + 8 * i),
              (int)RD32(R(4) + 8 * i + 4), dcolor());
    return 0;
}
static void rect2(qrx_mos_t *m, uint32_t r)
{
    int x = 0, y = 0, w = T.lw > 0 ? T.lw : T.fw, h = T.lh > 0 ? T.lh : T.fh;
    uint32_t c = dcolor();
    if (r) { x = (int)RD32(r); y = (int)RD32(r + 4); w = (int)RD32(r + 8); h = (int)RD32(r + 12); }
    if (w <= 0 || h <= 0)
        return;
    line2(x, y, x + w - 1, y, c);
    line2(x, y + h - 1, x + w - 1, y + h - 1, c);
    line2(x, y, x, y + h - 1, c);
    line2(x + w - 1, y, x + w - 1, y + h - 1, c);
}
uint32_t S2_SDL_RenderDrawRect(qrx_mos_t *m)
{
    if (!frame2())
        return (uint32_t)-1;
    rect2(m, R(4));
    return 0;
}
uint32_t S2_SDL_RenderDrawRects(qrx_mos_t *m)
{
    uint32_t i;
    if (!frame2() || !R(4))
        return (uint32_t)-1;
    for (i = 0; i < R(5); i++)
        rect2(m, R(4) + 16 * i);
    return 0;
}
uint32_t S2_SDL_RenderFillRects(qrx_mos_t *m)
{
    uint32_t i, rects = R(4), n = R(5);
    for (i = 0; rects && i < n; i++) {
        R(4) = rects + 16 * i;
        S2_SDL_RenderFillRect(m);
    }
    return 0;
}

/* ---------------------------------------------------------------------- sdl2_image.library */

#define qrx_os4_png_decode qrx_mos_sdl_png_decode
#include "qrx_os4_png.c"
#undef qrx_os4_png_decode

const qrx_mos_libdef_t qrx_mos_sdl2_image_lib = {
    "sdl2_image.library", 53, 30, 256, sdl2_image_funcs, sizeof(sdl2_image_funcs) / sizeof(sdl2_image_funcs[0])
};

static uint32_t img_surface(qrx_mos_t *m, uint8_t *d, uint32_t n)
{
    uint32_t w = 0, h = 0, s;
    uint8_t *px = d ? qrx_mos_sdl_png_decode(d, n, &w, &h) : NULL;
    free(d);
    if (!px) {
        set_error(m, "Unsupported image format");
        return 0;
    }
    s = surface2(m, (int)w, (int)h, PF_ARGB8888, 0, 0);
    if (s) {
        uint32_t y, pitch = RD32(s + 16), p = RD32(s + 20);
        for (y = 0; y < h; y++)
            memcpy(m->mem + p + y * pitch, px + (size_t)y * w * 4u, (size_t)w * 4u);
    }
    free(px);
    return s;
}
uint32_t S2_IMG_Init(qrx_mos_t *m) { return R(3) & 0x2u; }       /* IMG_INIT_PNG */
uint32_t S2_IMG_Quit(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_IMG_Load(qrx_mos_t *m)
{
    uint32_t n;
    uint8_t *d = file_slurp(m, R(3), &n);
    return img_surface(m, d, n);
}
uint32_t S2_IMG_Load_RW(qrx_mos_t *m)
{
    uint32_t n;
    uint8_t *d = rw2_slurp(m, R(3), &n);
    if (R(4))
        rw2_close(m, R(3));
    return img_surface(m, d, n);
}

/* ---------------------------------------------------------------------- sdl2_mixer.library */

const qrx_mos_libdef_t qrx_mos_sdl2_mixer_lib = {
    "sdl2_mixer.library", 53, 30, 256, sdl2_mixer_funcs, sizeof(sdl2_mixer_funcs) / sizeof(sdl2_mixer_funcs[0])
};

/* the same channels as powersdl_mixer's (48 kHz stereo S16MSB chunks) */
uint32_t S2_Mix_Init(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_Mix_Quit(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_Mix_OpenAudio(qrx_mos_t *m) { (void)m; X.open = 1; return 0; }
uint32_t S2_Mix_OpenAudioDevice(qrx_mos_t *m) { (void)m; X.open = 1; return 0; }
uint32_t S2_Mix_CloseAudio(qrx_mos_t *m) { return S_Mix_CloseAudio(m); }
uint32_t S2_Mix_AllocateChannels(qrx_mos_t *m) { return S_Mix_AllocateChannels(m); }
uint32_t S2_Mix_QuerySpec(qrx_mos_t *m) { return S_Mix_QuerySpec(m); }
uint32_t S2_Mix_LoadWAV(qrx_mos_t *m)
{
    uint32_t n, c;
    uint8_t *d = file_slurp(m, R(3), &n);
    c = d ? wav_chunk(m, d, n) : 0;
    free(d);
    return c;
}
uint32_t S2_Mix_LoadWAV_RW(qrx_mos_t *m)
{
    uint32_t n, c;
    uint8_t *d = rw2_slurp(m, R(3), &n);
    if (R(4))
        rw2_close(m, R(3));
    c = d ? wav_chunk(m, d, n) : 0;
    free(d);
    return c;
}
uint32_t S2_Mix_FreeChunk(qrx_mos_t *m) { return S_Mix_FreeChunk(m); }
uint32_t S2_Mix_LoadMUS(qrx_mos_t *m) { return S_Mix_LoadMUS(m); }
static uint32_t mus2_rw(qrx_mos_t *m, uint32_t rw, uint32_t freesrc)
{
    uint32_t n;
    uint8_t *d = rw2_slurp(m, rw, &n);
    if (freesrc)
        rw2_close(m, rw);
    return mus_new(m, d, n, "_RW");
}
uint32_t S2_Mix_LoadMUS_RW(qrx_mos_t *m) { return mus2_rw(m, R(3), R(4)); }
uint32_t S2_Mix_LoadMUSType_RW(qrx_mos_t *m) { return mus2_rw(m, R(3), R(5)); }
uint32_t S2_Mix_FreeMusic(qrx_mos_t *m) { return S_Mix_FreeMusic(m); }
uint32_t S2_Mix_GetMusicType(qrx_mos_t *m) { return S_Mix_GetMusicType(m); }
uint32_t S2_Mix_HookMusicFinished(qrx_mos_t *m) { return S_Mix_HookMusicFinished(m); }
uint32_t S2_Mix_PlayMusic(qrx_mos_t *m) { return S_Mix_PlayMusic(m); }
uint32_t S2_Mix_FadeInMusic(qrx_mos_t *m) { return S_Mix_FadeInMusic(m); }
uint32_t S2_Mix_FadeInMusicPos(qrx_mos_t *m) { return S_Mix_FadeInMusicPos(m); }
uint32_t S2_Mix_VolumeMusic(qrx_mos_t *m) { return S_Mix_VolumeMusic(m); }
uint32_t S2_Mix_GetMusicVolume(qrx_mos_t *m) { (void)m; return (uint32_t)MU.vol; }
uint32_t S2_Mix_HaltMusic(qrx_mos_t *m) { return S_Mix_HaltMusic(m); }
uint32_t S2_Mix_FadeOutMusic(qrx_mos_t *m) { return S_Mix_FadeOutMusic(m); }
uint32_t S2_Mix_FadingMusic(qrx_mos_t *m) { return S_Mix_FadingMusic(m); }
uint32_t S2_Mix_PauseMusic(qrx_mos_t *m) { return S_Mix_PauseMusic(m); }
uint32_t S2_Mix_ResumeMusic(qrx_mos_t *m) { return S_Mix_ResumeMusic(m); }
uint32_t S2_Mix_RewindMusic(qrx_mos_t *m) { return S_Mix_RewindMusic(m); }
uint32_t S2_Mix_PausedMusic(qrx_mos_t *m) { return S_Mix_PausedMusic(m); }
uint32_t S2_Mix_PlayingMusic(qrx_mos_t *m) { return S_Mix_PlayingMusic(m); }
uint32_t S2_Mix_PlayChannelTimed(qrx_mos_t *m) { return S_Mix_PlayChannelTimed(m); }
uint32_t S2_Mix_PlayChannel(qrx_mos_t *m) { R(6) = (uint32_t)-1; return S_Mix_PlayChannelTimed(m); }
uint32_t S2_Mix_HaltChannel(qrx_mos_t *m) { return S_Mix_HaltChannel(m); }
uint32_t S2_Mix_Volume(qrx_mos_t *m) { return S_Mix_Volume(m); }
uint32_t S2_Mix_VolumeChunk(qrx_mos_t *m) { return S_Mix_VolumeChunk(m); }
uint32_t S2_Mix_Playing(qrx_mos_t *m) { return S_Mix_Playing(m); }
uint32_t S2_Mix_Pause(qrx_mos_t *m) { return S_Mix_Pause(m); }
uint32_t S2_Mix_Resume(qrx_mos_t *m) { return S_Mix_Resume(m); }

/* ------------------------------------------------------------------------ sdl2_ttf.library */

/* No TrueType rasteriser here: text is drawn with the 8x8 glyph set (qrx_font8x8.h), scaled to
 * the point size, anti-aliased by 4x4 supersampling; the font file must exist. */
#include "qrx_font8x8.h"

const qrx_mos_libdef_t qrx_mos_sdl2_ttf_lib = {
    "sdl2_ttf.library", 53, 30, 256, sdl2_ttf_funcs, sizeof(sdl2_ttf_funcs) / sizeof(sdl2_ttf_funcs[0])
};

static int ttf_inited;
uint32_t S2_TTF_Init(qrx_mos_t *m) { (void)m; ttf_inited++; return 0; }
uint32_t S2_TTF_Quit(qrx_mos_t *m) { (void)m; if (ttf_inited) ttf_inited--; return 0; }
uint32_t S2_TTF_WasInit(qrx_mos_t *m) { (void)m; return (uint32_t)ttf_inited; }

/* TTF_Font (guest): its height in pixels at 0 */
static uint32_t ttf_open(qrx_mos_t *m, uint32_t name, int pt)
{
    FILE *f = open_guest(m, name, "rb");
    uint32_t font;
    if (!f)
        return 0;
    fclose(f);
    font = qrx_mos_alloc(m, 16, CLEAR);
    if (font)
        WR32(font, (uint32_t)(pt > 0 ? pt : 12));
    return font;
}
uint32_t S2_TTF_OpenFont(qrx_mos_t *m) { return ttf_open(m, R(3), (int)R(4)); }
uint32_t S2_TTF_OpenFontIndex(qrx_mos_t *m) { return ttf_open(m, R(3), (int)R(4)); }
uint32_t S2_TTF_CloseFont(qrx_mos_t *m) { if (R(3)) qrx_mos_dealloc(m, R(3)); return 0; }
uint32_t S2_TTF_FontHeight(qrx_mos_t *m) { return R(3) ? RD32(R(3)) : 0; }
uint32_t S2_TTF_FontAscent(qrx_mos_t *m) { return R(3) ? RD32(R(3)) * 7 / 8 : 0; }
uint32_t S2_TTF_FontDescent(qrx_mos_t *m) { return R(3) ? (uint32_t)-(int32_t)(RD32(R(3)) / 8) : 0; }
uint32_t S2_TTF_FontLineSkip(qrx_mos_t *m) { return R(3) ? RD32(R(3)) + 1 : 0; }

/* the characters of a UTF-8 string (Latin-1 and above as '?') */
static unsigned utf8_chars(qrx_mos_t *m, uint32_t s, uint8_t *out, unsigned max)
{
    unsigned n = 0;
    uint8_t c;
    while (s && n < max && (c = RD8(s)) != 0) {
        s++;
        if (c >= 0x80) {
            while ((RD8(s) & 0xC0u) == 0x80u)
                s++;
            c = '?';
        }
        out[n++] = c;
    }
    return n;
}
static int ttf_adv(int h) { return h / 2 > 1 ? h / 2 : 1; }       /* a monospaced cell: half the height */

uint32_t S2_TTF_SizeUTF8(qrx_mos_t *m)
{
    uint8_t t[1024];
    int h = R(3) ? (int)RD32(R(3)) : 12;
    unsigned n = utf8_chars(m, R(4), t, sizeof(t));
    if (R(5)) WR32(R(5), (uint32_t)(n * (unsigned)ttf_adv(h)));
    if (R(6)) WR32(R(6), (uint32_t)h);
    return 0;
}
uint32_t S2_TTF_SizeText(qrx_mos_t *m) { return S2_TTF_SizeUTF8(m); }

/* TTF_RenderUTF8_Blended(font, text, &color): an ARGB8888 surface, the text's alpha */
static uint32_t ttf_render(qrx_mos_t *m, int blended)
{
    uint8_t t[1024], col[4] = { 255, 255, 255, 255 };
    int h = R(3) ? (int)RD32(R(3)) : 12, adv = ttf_adv(h), w, x, y;
    unsigned n = utf8_chars(m, R(4), t, sizeof(t)), i;
    uint32_t s, px, pitch;
    if (R(5))
        for (i = 0; i < 4; i++)
            col[i] = RD8(R(5) + i);
    w = (int)n * adv;
    if (w <= 0)
        w = 1;
    s = surface2(m, w, h, PF_ARGB8888, 0, 0);
    if (!s)
        return 0;
    px = RD32(s + 20);
    pitch = RD32(s + 16);
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            unsigned ch = t[x / adv], cov = 0, sx, sy;
            const uint8_t *g = ch >= QRX_FONT_FIRST && ch <= QRX_FONT_LAST ? qrx_glyph8x8[ch - QRX_FONT_FIRST] : NULL;
            uint32_t a;
            if (!g)
                continue;
            for (sy = 0; sy < 4; sy++)
                for (sx = 0; sx < 4; sx++) {
                    int gx = (int)(((x % adv) * 4 + (int)sx) * 8 / (adv * 4)), gy = (int)((y * 4 + (int)sy) * 8 / (h * 4));
                    if (gx < 8 && gy < 8 && (g[gy] >> gx & 1u))
                        cov++;
                }
            a = blended ? cov * 255u / 16u * col[3] / 255u : (cov >= 8 ? 255u : 0u);
            if (a) {
                uint32_t v = a << 24 | (uint32_t)col[0] << 16 | (uint32_t)col[1] << 8 | col[2];
                WR32(px + (uint32_t)y * pitch + (uint32_t)x * 4u, v);
            }
        }
    return s;
}
uint32_t S2_TTF_RenderUTF8_Blended(qrx_mos_t *m) { return ttf_render(m, 1); }
uint32_t S2_TTF_RenderText_Blended(qrx_mos_t *m) { return ttf_render(m, 1); }
uint32_t S2_TTF_RenderUTF8_Solid(qrx_mos_t *m) { return ttf_render(m, 0); }
uint32_t S2_TTF_RenderText_Solid(qrx_mos_t *m) { return ttf_render(m, 0); }

/* -------------------------------------------------------------- powersdl_image.library */

/* SDL_image 1.2 for powersdl's surfaces (base in r12, arguments from r3): BMP through
 * SDL_LoadBMP_RW (palette and all), PNG and JPEG decoded here into 32-bit surfaces (an alpha mask
 * only when the picture has transparent pixels). */
#define qrx_os4_jpeg_decode qrx_mos_sdl_jpeg_decode
#include "qrx_os4_jpeg.c"
#undef qrx_os4_jpeg_decode

const qrx_mos_libdef_t qrx_mos_powersdl_image_lib = {
    "powersdl_image.library", 16, 0, 256, img_funcs, sizeof(img_funcs) / sizeof(img_funcs[0])
};

/* the rest of a powersdl RWops from its position, in host memory */
static uint8_t *rw12_slurp(qrx_mos_t *m, uint32_t rw, uint32_t *len)
{
    int start, end;
    uint32_t tmp;
    uint8_t *d = NULL;
    *len = 0;
    if (!rw || (start = rw_seek(m, rw, 0, 1)) < 0 || (end = rw_seek(m, rw, 0, 2)) <= start ||
        end - start > (64 << 20) || rw_seek(m, rw, start, 0) != start)
        return NULL;
    if ((tmp = qrx_mos_alloc(m, (uint32_t)(end - start), 0)) != 0) {
        int got = rw_read(m, rw, tmp, 1, (uint32_t)(end - start));
        if (got > 0 && (d = (uint8_t *)malloc((size_t)got)) != NULL) {
            memcpy(d, m->mem + tmp, (size_t)got);
            *len = (uint32_t)got;
        }
        qrx_mos_dealloc(m, tmp);
    }
    rw_seek(m, rw, start, 0);
    return d;
}

static uint32_t img12_surface(qrx_mos_t *m, uint8_t *d, uint32_t n)
{
    uint32_t w = 0, h = 0, s = 0, i;
    uint8_t *px = NULL;
    int alpha = 0;
    if (d && n >= 2 && d[0] == 'B' && d[1] == 'M') {
        uint32_t mem = qrx_mos_alloc(m, n, 0), rw, r4 = R(4), r5 = R(5);
        if (mem && (qrx_mos_put(m, mem, d, n), rw = rw_new(m, NULL, mem, n)) != 0) {
            R(4) = rw;
            R(5) = 1;
            s = S_SDL_LoadBMP_RW(m);
            R(4) = r4;
            R(5) = r5;
        }
        if (mem)
            qrx_mos_dealloc(m, mem);
        free(d);
        if (!s)
            set_error(m, "Unsupported BMP file");
        return s;
    }
    if (d)
        px = qrx_mos_sdl_png_decode(d, n, &w, &h);
    if (!px && d)
        px = qrx_mos_sdl_jpeg_decode(d, n, &w, &h);
    free(d);
    if (!px) {
        set_error(m, "Unsupported image format");
        return 0;
    }
    for (i = 0; i < w * h && !alpha; i++)
        alpha = px[4 * i] != 255;
    s = make_surface(m, 0, (int)w, (int)h, 32, 0x00FF0000u, 0x0000FF00u, 0x000000FFu, alpha ? 0xFF000000u : 0, 0, 0);
    if (s) {
        uint32_t y, pitch = RD16(s + 16), p = RD32(s + 20);
        for (y = 0; y < h; y++)
            qrx_mos_put(m, p + y * pitch, px + (size_t)y * w * 4u, w * 4u);
    }
    free(px);
    return s;
}
static uint32_t img12_rw(qrx_mos_t *m, uint32_t rw, uint32_t freesrc)
{
    uint32_t n;
    uint8_t *d = rw12_slurp(m, rw, &n);
    if (freesrc && rw)
        rw_close(m, rw);
    return img12_surface(m, d, n);
}
uint32_t S_IMG_Load(qrx_mos_t *m)
{
    uint32_t n;
    uint8_t *d = file_slurp(m, R(3), &n);
    if (!d) {
        char name[256], e[300];
        qrx_mos_str(m, R(3), name, sizeof(name));
        snprintf(e, sizeof(e), "Couldn't open %s", name);
        set_error(m, e);
        return 0;
    }
    return img12_surface(m, d, n);
}
uint32_t S_IMG_Load_RW(qrx_mos_t *m) { return img12_rw(m, R(3), R(4)); }
uint32_t S_IMG_LoadTyped_RW(qrx_mos_t *m) { return img12_rw(m, R(3), R(4)); }
uint32_t S_IMG_LoadBMP_RW(qrx_mos_t *m) { return img12_rw(m, R(3), 0); }
uint32_t S_IMG_LoadPNG_RW(qrx_mos_t *m) { return img12_rw(m, R(3), 0); }
uint32_t S_IMG_LoadJPG_RW(qrx_mos_t *m) { return img12_rw(m, R(3), 0); }
uint32_t S_IMG_InvertAlpha(qrx_mos_t *m) { (void)m; return 0; }

/* the SDL_version {major, minor, patch} of a library, made once */
static uint32_t lib_version(qrx_mos_t *m, uint32_t *slot, int a, int b, int c)
{
    if (!*slot && (*slot = qrx_mos_perm(m, 4, 4)) != 0) {
        WR8(*slot, a);
        WR8(*slot + 1, b);
        WR8(*slot + 2, c);
    }
    return *slot;
}
static uint32_t ver_mix, ver_img2, ver_mix2, ver_ttf2;
uint32_t S_Mix_Linked_Version(qrx_mos_t *m) { return lib_version(m, &ver_mix, 1, 2, 6); }
uint32_t S2_IMG_Linked_Version(qrx_mos_t *m) { return lib_version(m, &ver_img2, 2, 8, 0); }
uint32_t S2_Mix_Linked_Version(qrx_mos_t *m) { return lib_version(m, &ver_mix2, 2, 8, 0); }
uint32_t S2_TTF_Linked_Version(qrx_mos_t *m) { return lib_version(m, &ver_ttf2, 2, 22, 0); }
/* the first bytes of the RWops, which stays where it was */
static int img12_magic(qrx_mos_t *m, const uint8_t *magic, unsigned n)
{
    uint32_t rw = R(3), tmp;
    int start, ok = 0;
    if (!rw || (start = rw_seek(m, rw, 0, 1)) < 0 || !(tmp = qrx_mos_alloc(m, 8, CLEAR)))
        return 0;
    if (rw_read(m, rw, tmp, 1, n) == (int)n)
        ok = !memcmp(m->mem + tmp, magic, n);
    rw_seek(m, rw, start, 0);
    qrx_mos_dealloc(m, tmp);
    return ok;
}
uint32_t S_IMG_isBMP(qrx_mos_t *m) { return (uint32_t)img12_magic(m, (const uint8_t *)"BM", 2); }
uint32_t S_IMG_isPNG(qrx_mos_t *m) { return (uint32_t)img12_magic(m, (const uint8_t *)"\x89PNG", 4); }
uint32_t S_IMG_isJPG(qrx_mos_t *m) { return (uint32_t)img12_magic(m, (const uint8_t *)"\xFF\xD8", 2); }
uint32_t S_IMG_isGIF(qrx_mos_t *m) { return (uint32_t)img12_magic(m, (const uint8_t *)"GIF", 3); }
uint32_t S_IMG_Linked_Version(qrx_mos_t *m)
{
    static uint32_t ver;
    return lib_version(m, &ver, 1, 2, 10);
}

/* ---------------------------------------------------------------- powersdl_ttf.library */

/* SDL_ttf 2.0 for powersdl's surfaces with qrx_ttf (TrueType and CFF outlines, no hinting): a
 * TTF_Font is a guest block {host slot, point size, style}; sizes are pixels at 72 dpi, as
 * SDL_ttf sets them. Blended text is a 32-bit surface with alpha, Solid the same with only
 * opaque pixels, Shaded an opaque one on the background colour. */
const qrx_mos_libdef_t qrx_mos_powersdl_ttf_lib = {
    "powersdl_ttf.library", 16, 0, 256, ttf_funcs, sizeof(ttf_funcs) / sizeof(ttf_funcs[0])
};

#define TTF12_FONTS 64
static struct { qrx_ttf_t *f; float scale; int asc, desc, skip; } ttf12[TTF12_FONTS];
static int ttf12_inited;
static uint32_t ttf12_style, ttf12_version;      /* the style of the font being drawn */

static int ttf12_slot(qrx_mos_t *m, uint32_t font)
{
    uint32_t i = font ? RD32(font) : 0;
    return i >= 1 && i <= TTF12_FONTS && ttf12[i - 1].f ? (int)i - 1 : -1;
}
static uint32_t ttf12_new(qrx_mos_t *m, qrx_ttf_t *f, int pt)
{
    uint32_t i, font;
    int a, d, g, u;
    if (!f) {
        set_error(m, "Couldn't load font file");
        return 0;
    }
    for (i = 0; i < TTF12_FONTS && ttf12[i].f; i++)
        ;
    if (i == TTF12_FONTS || !(font = qrx_mos_alloc(m, 16, CLEAR))) {
        qrx_ttf_close(f);
        set_error(m, "Out of memory");
        return 0;
    }
    if (pt <= 0)
        pt = 12;
    u = qrx_ttf_units(f);
    qrx_ttf_vmetrics(f, &a, &d, &g);
    ttf12[i].f = f;
    ttf12[i].scale = (float)pt / (float)(u > 0 ? u : 2048);
    ttf12[i].asc = (int)ceilf((float)a * ttf12[i].scale);
    ttf12[i].desc = (int)floorf((float)d * ttf12[i].scale);
    ttf12[i].skip = (int)ceilf((float)(a - d + g) * ttf12[i].scale);
    WR32(font, i + 1);
    WR32(font + 4, (uint32_t)pt);
    return font;
}
uint32_t S_TTF_Init(qrx_mos_t *m) { (void)m; ttf12_inited++; return 0; }
uint32_t S_TTF_Quit(qrx_mos_t *m) { (void)m; if (ttf12_inited) ttf12_inited--; return 0; }
uint32_t S_TTF_WasInit(qrx_mos_t *m) { (void)m; return (uint32_t)ttf12_inited; }
uint32_t S_TTF_Linked_Version(qrx_mos_t *m)
{
    return lib_version(m, &ttf12_version, 2, 0, 9);
}
uint32_t S_TTF_ByteSwappedUNICODE(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_TTF_OpenFont(qrx_mos_t *m)
{
    uint32_t n;
    uint8_t *d = file_slurp(m, R(3), &n);
    qrx_ttf_t *f = d ? qrx_ttf_open(d, n) : NULL;
    free(d);
    return ttf12_new(m, f, (int)R(4));
}
uint32_t S_TTF_OpenFontIndex(qrx_mos_t *m) { return S_TTF_OpenFont(m); }
uint32_t S_TTF_OpenFontRW(qrx_mos_t *m)
{
    uint32_t n, rw = R(3), freesrc = R(4);
    uint8_t *d = rw12_slurp(m, rw, &n);
    qrx_ttf_t *f = d ? qrx_ttf_open(d, n) : NULL;
    free(d);
    if (freesrc && rw)
        rw_close(m, rw);
    return ttf12_new(m, f, (int)R(5));
}
uint32_t S_TTF_OpenFontIndexRW(qrx_mos_t *m) { return S_TTF_OpenFontRW(m); }
uint32_t S_TTF_CloseFont(qrx_mos_t *m)
{
    int i = ttf12_slot(m, R(3));
    if (i >= 0) {
        qrx_ttf_close(ttf12[i].f);
        ttf12[i].f = NULL;
    }
    if (R(3))
        qrx_mos_dealloc(m, R(3));
    return 0;
}
uint32_t S_TTF_FontHeight(qrx_mos_t *m) { int i = ttf12_slot(m, R(3)); return i < 0 ? 0 : (uint32_t)(ttf12[i].asc - ttf12[i].desc); }
uint32_t S_TTF_FontAscent(qrx_mos_t *m) { int i = ttf12_slot(m, R(3)); return i < 0 ? 0 : (uint32_t)ttf12[i].asc; }
uint32_t S_TTF_FontDescent(qrx_mos_t *m) { int i = ttf12_slot(m, R(3)); return i < 0 ? 0 : (uint32_t)ttf12[i].desc; }
uint32_t S_TTF_FontLineSkip(qrx_mos_t *m) { int i = ttf12_slot(m, R(3)); return i < 0 ? 0 : (uint32_t)ttf12[i].skip; }
uint32_t S_TTF_FontFaces(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S_TTF_FontFaceIsFixedWidth(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_TTF_GetFontStyle(qrx_mos_t *m) { return R(3) ? RD32(R(3) + 8) : 0; }
uint32_t S_TTF_SetFontStyle(qrx_mos_t *m) { if (R(3)) WR32(R(3) + 8, R(4)); return 0; }
uint32_t S_TTF_GetFontOutline(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_TTF_SetFontOutline(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_TTF_GetFontHinting(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_TTF_SetFontHinting(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_TTF_GetFontKerning(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S_TTF_SetFontKerning(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_TTF_GlyphIsProvided(qrx_mos_t *m)
{
    int i = ttf12_slot(m, R(3));
    return i < 0 ? 0 : (uint32_t)qrx_ttf_glyph(ttf12[i].f, R(4) & 0xFFFFu);
}

/* the text as code points: 0 Latin-1 (TTF_*Text), 1 UTF-8, 2 UCS-2 (TTF_*UNICODE) */
static unsigned ttf12_text(qrx_mos_t *m, uint32_t s, int kind, uint32_t *out, unsigned max)
{
    unsigned n = 0;
    while (s && n < max) {
        uint32_t c;
        if (kind == 2) {
            c = RD16(s);
            s += 2;
            if (c == 0xFEFFu || c == 0xFFFEu)
                continue;
        } else {
            c = RD8(s++);
            if (kind == 1 && c >= 0x80) {
                int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
                c &= 0x3Fu >> more;
                while (more-- > 0 && (RD8(s) & 0xC0u) == 0x80u)
                    c = c << 6 | (RD8(s++) & 0x3Fu);
            }
        }
        if (!c)
            break;
        out[n++] = c;
    }
    return n;
}
static int ttf12_width(int i, const uint32_t *t, unsigned n)
{
    float pen = 0;
    int prev = -1;
    unsigned k;
    for (k = 0; k < n; k++) {
        int g = qrx_ttf_glyph(ttf12[i].f, t[k]);
        if (prev >= 0)
            pen += (float)qrx_ttf_kern(ttf12[i].f, prev, g) * ttf12[i].scale;
        pen += (float)qrx_ttf_advance(ttf12[i].f, g) * ttf12[i].scale;
        prev = g;
    }
    return (int)ceilf(pen);
}
static uint32_t ttf12_size(qrx_mos_t *m, int kind)
{
    uint32_t t[1024];
    int i = ttf12_slot(m, R(3));
    unsigned n;
    if (i < 0)
        return (uint32_t)-1;
    n = ttf12_text(m, R(4), kind, t, 1024);
    if (R(5)) WR32(R(5), (uint32_t)ttf12_width(i, t, n));
    if (R(6)) WR32(R(6), (uint32_t)(ttf12[i].asc - ttf12[i].desc));
    return 0;
}
uint32_t S_TTF_SizeText(qrx_mos_t *m) { return ttf12_size(m, 0); }
uint32_t S_TTF_SizeUTF8(qrx_mos_t *m) { return ttf12_size(m, 1); }
uint32_t S_TTF_SizeUNICODE(qrx_mos_t *m) { return ttf12_size(m, 2); }
/* TTF_GlyphMetrics(font, ch, &minx, &maxx, &miny, &maxy, &advance) */
uint32_t S_TTF_GlyphMetrics(qrx_mos_t *m)
{
    int i = ttf12_slot(m, R(3)), g, w = 0, h = 0, x0 = 0, y0 = 0;
    uint8_t *cov;
    if (i < 0)
        return (uint32_t)-1;
    g = qrx_ttf_glyph(ttf12[i].f, R(4) & 0xFFFFu);
    cov = qrx_ttf_render(ttf12[i].f, g, ttf12[i].scale, 0, 0, &w, &h, &x0, &y0);
    free(cov);
    if (R(5)) WR32(R(5), (uint32_t)x0);
    if (R(6)) WR32(R(6), (uint32_t)(x0 + w));
    if (R(7)) WR32(R(7), (uint32_t)-(y0 + h));
    if (R(8)) WR32(R(8), (uint32_t)-y0);
    if (R(9)) WR32(R(9), (uint32_t)(int)ceilf((float)qrx_ttf_advance(ttf12[i].f, g) * ttf12[i].scale));
    return 0;
}

/* mode 0 Solid, 1 Blended, 2 Shaded; fg and bg point at SDL_Colors (r, g, b, unused) */
static uint32_t ttf12_draw(qrx_mos_t *m, int i, const uint32_t *t, unsigned n, int mode, uint32_t fg, uint32_t bg)
{
    uint8_t c[3] = { 255, 255, 255 }, b[3] = { 0, 0, 0 };
    int w, h = ttf12[i].asc - ttf12[i].desc, style, prev = -1;
    uint32_t s, px, pitch;
    float pen = 0, shear, bold;
    unsigned k;
    if (fg) { c[0] = RD8(fg); c[1] = RD8(fg + 1); c[2] = RD8(fg + 2); }
    if (bg) { b[0] = RD8(bg); b[1] = RD8(bg + 1); b[2] = RD8(bg + 2); }
    style = (int)ttf12_style;
    shear = (style & 2) ? 0.2f : 0.0f;                          /* TTF_STYLE_ITALIC */
    bold = (style & 1) ? (float)h / 24.0f + 0.5f : 0.0f;         /* TTF_STYLE_BOLD */
    w = ttf12_width(i, t, n) + (int)ceilf(bold) + (int)ceilf(shear * (float)ttf12[i].asc);
    if (w <= 0)
        w = 1;
    if (h <= 0)
        h = 1;
    s = make_surface(m, 0, w, h, 32, 0x00FF0000u, 0x0000FF00u, 0x000000FFu, mode == 2 ? 0 : 0xFF000000u, 0, 0);
    if (!s)
        return 0;
    px = RD32(s + 20);
    pitch = RD16(s + 16);
    if (mode == 2) {
        int x, y;
        for (y = 0; y < h; y++)
            for (x = 0; x < w; x++)
                WR32(px + (uint32_t)y * pitch + (uint32_t)x * 4u, 0xFF000000u | (uint32_t)b[0] << 16 | (uint32_t)b[1] << 8 | b[2]);
    }
    for (k = 0; k < n; k++) {
        int g = qrx_ttf_glyph(ttf12[i].f, t[k]), gw, gh, gx, gy, x, y;
        uint8_t *cov;
        if (prev >= 0)
            pen += (float)qrx_ttf_kern(ttf12[i].f, prev, g) * ttf12[i].scale;
        cov = qrx_ttf_render(ttf12[i].f, g, ttf12[i].scale, shear, bold, &gw, &gh, &gx, &gy);
        for (y = 0; cov && y < gh; y++)
            for (x = 0; x < gw; x++) {
                int dx = (int)floorf(pen + 0.5f) + gx + x, dy = ttf12[i].asc + gy + y;
                unsigned a = cov[y * gw + x];
                uint32_t o;
                if (!a || dx < 0 || dy < 0 || dx >= w || dy >= h)
                    continue;
                o = px + (uint32_t)dy * pitch + (uint32_t)dx * 4u;
                if (mode == 0) {
                    if (a >= 128)
                        WR32(o, 0xFF000000u | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2]);
                } else if (mode == 1) {
                    unsigned old = RD8(o), na = a > old ? a : old;
                    WR32(o, (uint32_t)na << 24 | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2]);
                } else {
                    uint32_t v = RD32(o), r = (v >> 16) & 255, gg = (v >> 8) & 255, bb = v & 255;
                    r = (r * (255 - a) + c[0] * a) / 255;
                    gg = (gg * (255 - a) + c[1] * a) / 255;
                    bb = (bb * (255 - a) + c[2] * a) / 255;
                    WR32(o, 0xFF000000u | r << 16 | gg << 8 | bb);
                }
            }
        free(cov);
        pen += (float)qrx_ttf_advance(ttf12[i].f, g) * ttf12[i].scale;
        prev = g;
    }
    if ((style & 4) && h > 2) {                                   /* TTF_STYLE_UNDERLINE */
        int x, y = ttf12[i].asc + 1 < h ? ttf12[i].asc + 1 : h - 1;
        for (x = 0; x < w; x++)
            WR32(px + (uint32_t)y * pitch + (uint32_t)x * 4u, 0xFF000000u | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2]);
    }
    return s;
}
static uint32_t ttf12_render(qrx_mos_t *m, int kind, int mode)
{
    uint32_t t[1024];
    int i = ttf12_slot(m, R(3));
    unsigned n;
    if (i < 0) {
        set_error(m, "Passed a NULL font");
        return 0;
    }
    ttf12_style = RD32(R(3) + 8);
    if (kind == 3) {                                              /* a glyph */
        t[0] = R(4) & 0xFFFFu;
        n = 1;
    } else
        n = ttf12_text(m, R(4), kind, t, 1024);
    return ttf12_draw(m, i, t, n, mode, R(5), mode == 2 ? R(6) : 0);
}
uint32_t S_TTF_RenderText_Solid(qrx_mos_t *m) { return ttf12_render(m, 0, 0); }
uint32_t S_TTF_RenderUTF8_Solid(qrx_mos_t *m) { return ttf12_render(m, 1, 0); }
uint32_t S_TTF_RenderUNICODE_Solid(qrx_mos_t *m) { return ttf12_render(m, 2, 0); }
uint32_t S_TTF_RenderGlyph_Solid(qrx_mos_t *m) { return ttf12_render(m, 3, 0); }
uint32_t S_TTF_RenderText_Blended(qrx_mos_t *m) { return ttf12_render(m, 0, 1); }
uint32_t S_TTF_RenderUTF8_Blended(qrx_mos_t *m) { return ttf12_render(m, 1, 1); }
uint32_t S_TTF_RenderUNICODE_Blended(qrx_mos_t *m) { return ttf12_render(m, 2, 1); }
uint32_t S_TTF_RenderGlyph_Blended(qrx_mos_t *m) { return ttf12_render(m, 3, 1); }
uint32_t S_TTF_RenderText_Shaded(qrx_mos_t *m) { return ttf12_render(m, 0, 2); }
uint32_t S_TTF_RenderUTF8_Shaded(qrx_mos_t *m) { return ttf12_render(m, 1, 2); }
uint32_t S_TTF_RenderUNICODE_Shaded(qrx_mos_t *m) { return ttf12_render(m, 2, 2); }
uint32_t S_TTF_RenderGlyph_Shaded(qrx_mos_t *m) { return ttf12_render(m, 3, 2); }

/* TinyGL has no extension functions to hand out: programs take their path without them */
uint32_t S2_SDL_GL_GetProcAddress(qrx_mos_t *m) { (void)m; return 0; }
/* tglGetProcAddress(context, name): no extension entry points, so programs take their plain GL path
 * (PolyPanzer asks for the VBO functions). */
uint32_t S_tglGetProcAddress(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_GL_ExtensionSupported(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S2_SDL_GL_GetCurrentContext(qrx_mos_t *m) { (void)m; return T.glctx; }
uint32_t S2_SDL_GL_GetCurrentWindow(qrx_mos_t *m) { (void)m; return T.glctx ? T.win : 0; }

/* ---------------------------------------------------------------- powersdl_net.library */

/* SDL_net 1.2 (base in r12, arguments from r3 on) without a network: the library opens and its
 * packets and UDP sockets exist, but no name resolves and nothing is sent or received. Bloboats
 * opens a UDP socket at its start (it ends the program when that fails) and resolves its
 * highscore server only to upload new times. UDPpacket: channel 0, data 4, len 8, maxlen 12,
 * status 16, address (host 20, port 24). */
const qrx_mos_libdef_t qrx_mos_powersdl_net_lib = {
    "powersdl_net.library", 16, 0, 256, net_funcs, sizeof(net_funcs) / sizeof(net_funcs[0])
};

static uint32_t net_version;
uint32_t S_SDLNet_Linked_Version(qrx_mos_t *m) { return lib_version(m, &net_version, 1, 2, 7); }
uint32_t S_SDLNet_Init(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDLNet_Quit(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDLNet_ResolveHost(qrx_mos_t *m)
{
    uint32_t a = R(3);
    if (!R(4) && a && qrx_mos_valid(m, a, 8)) {   /* no host: INADDR_ANY, for a server */
        WR32(a, 0);
        WR16(a + 4, (uint16_t)R(5));
        return 0;
    }
    set_error(m, "No network: the host name cannot be resolved");
    return (uint32_t)-1;
}
uint32_t S_SDLNet_ResolveIP(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDLNet_TCP_Open(qrx_mos_t *m) { set_error(m, "No network"); return 0; }
uint32_t S_SDLNet_TCP_Accept(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDLNet_TCP_GetPeerAddress(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDLNet_TCP_Send(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDLNet_TCP_Recv(qrx_mos_t *m) { (void)m; return (uint32_t)-1; }
uint32_t S_SDLNet_TCP_Close(qrx_mos_t *m) { (void)m; return 0; }
static uint32_t net_packet(qrx_mos_t *m, uint32_t size)
{
    uint32_t p = qrx_mos_alloc(m, 28, 1u << 16), d = size ? qrx_mos_alloc(m, size, 1u << 16) : 0;
    if (!p || (size && !d)) {
        if (p) qrx_mos_dealloc(m, p);
        if (d) qrx_mos_dealloc(m, d);
        set_error(m, "Out of memory");
        return 0;
    }
    WR32(p + 0, (uint32_t)-1);
    WR32(p + 4, d);
    WR32(p + 12, size);
    return p;
}
static void net_packet_free(qrx_mos_t *m, uint32_t p)
{
    if (!p || !qrx_mos_valid(m, p, 28))
        return;
    if (RD32(p + 4))
        qrx_mos_dealloc(m, RD32(p + 4));
    qrx_mos_dealloc(m, p);
}
uint32_t S_SDLNet_AllocPacket(qrx_mos_t *m) { return net_packet(m, R(3)); }
uint32_t S_SDLNet_ResizePacket(qrx_mos_t *m)
{
    uint32_t p = R(3), n = R(4), d;
    if (!p || !qrx_mos_valid(m, p, 28) || !(d = qrx_mos_alloc(m, n ? n : 1, 1u << 16)))
        return p ? RD32(p + 12) : 0;
    if (RD32(p + 4))
        qrx_mos_dealloc(m, RD32(p + 4));
    WR32(p + 4, d);
    WR32(p + 12, n);
    return n;
}
uint32_t S_SDLNet_FreePacket(qrx_mos_t *m) { net_packet_free(m, R(3)); return 0; }
uint32_t S_SDLNet_AllocPacketV(qrx_mos_t *m)
{
    uint32_t n = R(3), v, i;
    if (n > 4096 || !(v = qrx_mos_alloc(m, (n + 1) * 4, 1u << 16)))
        return 0;
    for (i = 0; i < n; i++)
        WR32(v + 4 * i, net_packet(m, R(4)));
    return v;
}
uint32_t S_SDLNet_FreePacketV(qrx_mos_t *m)
{
    uint32_t v = R(3), i;
    for (i = 0; v && i < 4096 && qrx_mos_valid(m, v + 4 * i, 4) && RD32(v + 4 * i); i++)
        net_packet_free(m, RD32(v + 4 * i));
    if (v)
        qrx_mos_dealloc(m, v);
    return 0;
}
uint32_t S_SDLNet_UDP_Open(qrx_mos_t *m)
{
    uint32_t s = qrx_mos_alloc(m, 16, 1u << 16);
    if (s)
        WR16(s, (uint16_t)R(3));
    return s;
}
uint32_t S_SDLNet_UDP_Bind(qrx_mos_t *m) { return (int32_t)R(4) < 0 ? 0 : R(4); }
uint32_t S_SDLNet_UDP_Unbind(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDLNet_UDP_GetPeerAddress(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDLNet_UDP_SendV(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDLNet_UDP_Send(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDLNet_UDP_RecvV(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDLNet_UDP_Recv(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDLNet_UDP_Close(qrx_mos_t *m) { if (R(3)) qrx_mos_dealloc(m, R(3)); return 0; }
uint32_t S_SDLNet_AllocSocketSet(qrx_mos_t *m) { (void)m; return qrx_mos_alloc(m, 16, 1u << 16); }
uint32_t S_SDLNet_AddSocket(qrx_mos_t *m) { (void)m; return 1; }
uint32_t S_SDLNet_DelSocket(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDLNet_CheckSockets(qrx_mos_t *m) { (void)m; return 0; }
uint32_t S_SDLNet_FreeSocketSet(qrx_mos_t *m) { if (R(3)) qrx_mos_dealloc(m, R(3)); return 0; }
