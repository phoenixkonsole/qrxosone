/* QRX OS One 22.5.12 - qrx-win32: DirectX 3 HLE (DirectDraw, DirectSound, DirectInput).
 *
 * COM objects live in guest memory as { vtable pointer, host index }; every
 * vtable slot is an HLE thunk (stdcall, "this" first).  Surfaces are plain guest
 * memory, so Lock() hands the program a pointer it can write to directly; the
 * primary surface is shown in the cooperative-level window (8-bit through the
 * palette, 16-bit RGB565, 32-bit).  DirectSound buffers keep their data and a
 * play cursor that advances with the clock (no audio output yet); DirectInput
 * reports the keyboard/mouse state of the window system.
 *
 * Implemented: IDirectDraw, IDirectDraw2, IDirectDrawSurface(1-3), IDirectDrawPalette,
 * IDirectDrawClipper, IDirectSound, IDirectSoundBuffer, IDirectInputA,
 * IDirectInputDeviceA.  Not implemented: Direct3D, overlays, DirectDraw4/7. */
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include "qrxwin.h"

#define FN(name) static uint32_t name(qwin *w, uint32_t *a)
#define C (&w->cpu)
#define RD32(x) x86_rd32(C, (x))
#define WR16(x, v) x86_wr16(C, (x), (uint16_t)(v))
#define WR8(x, v) x86_wr8(C, (x), (uint8_t)(v))
#define WR32(x, v) x86_wr32(C, (x), (v))
#define UNUSED (void)w; (void)a

#define DD_OK 0u
#define E_NOINTERFACE 0x80004002u
#define E_FAIL_ 0x80004005u
#define DDERR_INVALIDPARAMS 0x80070057u
#define DDERR_NOTFOUND 0x887600FFu
#define DDERR_GENERIC E_FAIL_
#define DDERR_NOPALETTEATTACHED 0x8876023Cu

/* ------------------------------------------------------------------ host objects */
enum { OB_FREE, OB_DD, OB_SURF, OB_PAL, OB_CLIP, OB_DS, OB_DSB, OB_DI, OB_DID };
typedef struct dxobj {
    int type, refs, idx;
    uint32_t guest;                  /* guest COM object (vtable, index) */
    /* DirectDraw */
    uint32_t hwnd;
    int mw, mh, mbpp, exclusive;
    uint32_t clipper;                /* a surface's clipper, as the guest knows it */
    int drawn[4];                       /* surface: where the last Blt on it went */
    /* surface */
    int sw, sh, bpp, pitch, primary, back, offscreen;
    uint32_t mem, caps;
    uint32_t rm, gm, bm, am;         /* pixel format masks, 0: the default for the depth */
    uint32_t pal_mirror, gen;        /* host side: palette in guest memory, content generation */
    int attached;                    /* next surface of the flip chain */
    int nback;                       /* primary: back buffers in its chain */
    int nmip;                        /* mipmap: levels after this one in its chain (via attached) */
    int pal;                         /* palette object index or -1 */
    int ck_on; uint32_t ck_lo, ck_hi;
    uint32_t fourcc, cmem, csize;    /* DXT1-5: the compressed data the program sees; mem holds it decoded (ARGB) */
    uint32_t ownmem;                 /* SetSurfaceDesc: the program's memory replaced ours (keep ours to free) */
    int rtg, fb;                     /* RTG direct: mem is display buffer fb (QW_FB_BASE + fb * QW_FB_STRIDE) */
    uint32_t dc;                     /* GetDC: memory DC, its bitmap and the original pixels */
    uint32_t dcbm, *dcorig;
    int dd;                          /* owning DirectDraw object */
    /* palette */
    uint32_t ent[256];               /* 0x00RRGGBB */
    /* DirectSound buffer */
    uint32_t size, rate, align, bps, chans, bits;
    int playing, looping;
    uint64_t t0; uint32_t pos0;
    int primbuf;
    int32_t vol, pan; uint32_t freq;
    uint32_t nn, noff[16], nev[16], nlast;   /* IDirectSoundNotify positions and their events */
    uint8_t npend[16]; int nplay;
    /* DirectInput device */
    int kind;                        /* 1 keyboard, 2 mouse, 3 the QRX gamepad */
    int32_t jmin, jmax;              /* gamepad: DIPROP_RANGE of its axes */
    int lastx, lasty;
    uint8_t prevkeys[256];
    uint32_t event;                  /* SetEventNotification handle */
    uint8_t prevbtn[3];
    uint32_t kq_read;                /* keyboard: the next entry of g_kq this device reports */
    uint32_t mq_read;                /* mouse: the next entry of g_mq this device reports */
    uint8_t mlatch[3];               /* mouse: pressed since the last GetDeviceState */
    int di8;                         /* made by IDirectInput8: DirectInput 8 device types */
} dxobj;
/* The objects live in blocks of DX_CHUNK, made as they are needed: 3DMark 99 keeps well over
 * 1000 surfaces (mipmap levels) at once, 3DMark2000 over 4000. */
#define DX_CHUNK 1024
#define DX_MAX 32768
#define QRX_PAD_GUID1 0x51525831u            /* Data1 of the QRX gamepad's instance GUID ("QRX1") */
int qw_dd_mode_bpp;                 /* the mode the program last set: GDI answers for it too */
static dxobj *g_chunk[DX_MAX / DX_CHUNK];
static int g_onum;                          /* slots made so far, a multiple of DX_CHUNK */
#define DXO(i) (g_chunk[(i) / DX_CHUNK][(i) % DX_CHUNK])
/* SetCursorPos moved the pointer: not a movement DirectInput reports (user.c) */
void qw_di_cursor_moved(int dx, int dy)
{
    int i;
    for (i = 0; i < g_onum; i++) if (DXO(i).type == OB_DID && DXO(i).kind == 2) { DXO(i).lastx += dx; DXO(i).lasty += dy; }
}
#define DD_VER_TAG 0x51520000u                /* +8 of an IDirectDraw interface: which version it is */
static uint32_t g_vt[40];           /* guest vtables per interface */
enum { VT_DD, VT_DD2, VT_SURF, VT_PAL, VT_CLIP, VT_DS, VT_DSB, VT_DI, VT_DID };
#define VT_B3D 20
#define VT_L3D 28
#define VT_GAMMA 29
#define VT_DSN 30

static int obj_new(qwin *w, int type, int vt)
{
    static int hint;
    int i, n;
    for (n = 0; n <= g_onum; n++) {
        i = n < g_onum ? (hint + n) % g_onum : g_onum;
        if (i == g_onum) {                  /* all taken: one more block */
            if (g_onum >= DX_MAX || !(g_chunk[g_onum / DX_CHUNK] = calloc(DX_CHUNK, sizeof(dxobj)))) break;
            g_onum += DX_CHUNK;
        }
        if (DXO(i).type != OB_FREE) continue;
        hint = i + 1;
        memset(&DXO(i), 0, sizeof(DXO(i)));
        DXO(i).idx = i;
        DXO(i).type = type; DXO(i).refs = 1; DXO(i).pal = -1; DXO(i).attached = -1; DXO(i).dd = -1;
        DXO(i).guest = qw_alloc(w, 64);     /* surfaces publish their layout to the host: see publish() */
        WR32(DXO(i).guest, g_vt[vt]);
        WR32(DXO(i).guest + 4, (uint32_t)i);
        return i;
    }
    qw_log(w, "DirectX: too many objects");
    return -1;
}
static dxobj *ob(qwin *w, uint32_t guest, int type)
{
    uint32_t i;
    if (!guest) return NULL;
    i = RD32(guest + 4);
    if (i >= (uint32_t)g_onum || DXO(i).type != type) return NULL;
    return &DXO(i);
}
static int idx_of(const dxobj *o) { return o->idx; }

/* ------------------------------------------------------------------ RTG direct */
/* In exclusive 8-bit mode the primary surface (and its back buffer) are the display
 * buffers of the own screen: their guest pages are mapped onto the frame buffer memory
 * the backend hands out (on AROS: the RTG card's screen bitmaps), so the program's
 * Lock/Blt writes land in video memory without any copy, and Flip is a page flip.
 * Whole pages are mapped; the last, partial page of a buffer is an ordinary guest
 * page copied into the frame buffer when the buffer is shown. */
static struct {
    qwnd *t;
    int n, pitch, sh;
    uint32_t bytes, full;            /* buffer size, part of it in whole pages */
    uint8_t *host[2];
} g_fb;
static uint32_t fb_guest(int i) { return QW_FB_BASE + (uint32_t)i * QW_FB_STRIDE; }
static int fb_map(qwin *w, int i)
{
    uint32_t g = fb_guest(i);
    if (g_fb.full && !x86_map_ext(C, g, g_fb.full, g_fb.host[i], 1)) return 0;
    if (g_fb.bytes > g_fb.full && !x86_is_mapped(C, g + g_fb.full) && !x86_map(C, g + g_fb.full, X86_PAGE_SIZE, 1)) return 0;
    return 1;
}
static void fb_detach(qwin *w, int close)
{
    int i, k;
    qwnd *t = g_fb.t;
    if (!g_fb.n) return;
    for (k = 0; k < g_onum; k++) {                   /* surfaces keep their pixels in ordinary memory */
        dxobj *s = &DXO(k);
        uint32_t m;
        uint8_t *tmp;
        if (s->type != OB_SURF || !s->rtg) continue;
        m = qw_alloc(w, g_fb.bytes + 16u);
        tmp = (uint8_t *)malloc(g_fb.bytes);
        if (m && tmp && x86_read_mem(C, s->mem, tmp, g_fb.bytes)) x86_write_mem(C, m, tmp, g_fb.bytes);
        free(tmp);
        s->mem = m; s->rtg = 0;
    }
    for (i = 0; i < g_fb.n; i++) x86_unmap(C, fb_guest(i), g_fb.full + X86_PAGE_SIZE);
    g_fb.n = 0; g_fb.t = NULL;
    w->fb_lost = NULL;
    if (close && t && w->be->fb_close) w->be->fb_close(w, t);
    if (w->verbose) qw_log(w, "DirectDraw: RTG direct buffers released");
}
static void fb_lost(qwin *w, qwnd *t) { (void)t; fb_detach(w, 0); }
static qwnd *dd_top(qwin *w, dxobj *dd)
{
    qwnd *t = dd && dd->hwnd ? W(w, dd->hwnd) : NULL;
    return t ? win_top(w, t) : NULL;
}
static void fb_attach(qwin *w, dxobj *dd, dxobj *prim)
{
    qwnd *t = dd_top(w, dd);
    const char *e = getenv("QRX_DX_RTG");
    uint8_t *buf[2];
    int need = prim->attached >= 0 ? 2 : 1, pitch = 0, n, i;
    if (e && e[0] == '0') return;
    if (prim->nback > 1) return;                      /* the two RTG pages hold one back buffer */
    if (g_fb.n || !t || !t->be || !w->be->fb_open || !dd->exclusive || prim->bpp != 8 ||
        t->fs_w != prim->sw || t->fs_h != prim->sh) return;
    n = w->be->fb_open(w, t, need, buf, &pitch);
    if (n != need || pitch < prim->sw) {
        if (n > 0) w->be->fb_close(w, t);
        if (w->verbose) qw_log(w, "DirectDraw: no RTG direct display buffers, frames are copied");
        return;
    }
    g_fb.t = t; g_fb.n = n; g_fb.pitch = pitch; g_fb.sh = prim->sh;
    g_fb.bytes = (uint32_t)pitch * (uint32_t)prim->sh;
    g_fb.full = g_fb.bytes & ~X86_PAGE_MASK;
    for (i = 0; i < n; i++) {
        dxobj *s = i ? &DXO(prim->attached) : prim;
        g_fb.host[i] = buf[i];
        memset(buf[i], 0, g_fb.bytes);
        if (!fb_map(w, i)) { qw_log(w, "DirectDraw: mapping the display buffers failed"); fb_detach(w, 1); return; }
        qw_free(w, s->mem);
        s->mem = fb_guest(i); s->pitch = pitch; s->rtg = 1; s->fb = i;
    }
    w->fb_lost = fb_lost;
    if (w->verbose) qw_log(w, "DirectDraw: RTG direct, %d display buffer(s) %dx%d pitch %d mapped at %08x", n, prim->sw, prim->sh, pitch, fb_guest(0));
}
/* show the primary's display buffer: tail page, palette, page flip */
static void fb_show(qwin *w, dxobj *prim, const uint32_t *pal)
{
    static uint32_t grey[256];
    int i = prim->fb;
    uint8_t *a, *tail;
    if (g_fb.bytes > g_fb.full && (tail = x86_host_ptr(C, fb_guest(i) + g_fb.full)) != NULL)
        memcpy(g_fb.host[i] + g_fb.full, tail, g_fb.bytes - g_fb.full);
    if (!pal) { int k; for (k = 0; k < 256; k++) grey[k] = (uint32_t)k * 0x010101u; pal = grey; }
    a = w->be->fb_show(w, g_fb.t, i, pal);
    if (a && a != g_fb.host[i]) {                   /* the backend moved the buffer: follow it */
        g_fb.host[i] = a;
        if (!fb_map(w, i)) { qw_log(w, "DirectDraw: remapping a moved display buffer failed"); fb_detach(w, 1); }
    }
}

/* Two opt-in markers allow the host to time a fixed displayed-frame interval
 * independently of loading and the guest/backend clock. No guest state changes. */
static void frame_marker(qwin *w)
{
    unsigned frame=(unsigned)w->frames;
    if(w->bench_frame_start && (frame==w->bench_frame_start||frame==w->bench_frame_end)){
        char path[320];size_t n=strlen(w->bench_marker_dir);
        const char *separator=n && (w->bench_marker_dir[n-1]==':'||w->bench_marker_dir[n-1]=='/')?"":"/";
        snprintf(path,sizeof path,"%s%sframe-%s.mark",w->bench_marker_dir,separator,frame==w->bench_frame_start?"start":"end");
        FILE *f=fopen(path,"w");
        if(!f){qw_log(w,"frame marker open failed: %s",path);return;}
        fprintf(f,"%u\n",frame);
        if(fclose(f))qw_log(w,"frame marker close failed: %s",path);
    }
}

/* ------------------------------------------------------------------ presentation */
/* show the primary surface in the cooperative window */
/* Real cards show one new frame per display refresh, and games take their pace from
 * that: a Flip or WaitForVerticalBlank here waits for the next 60 Hz tick. */
#define VBL_US 16667u
/* -v: the time between whole frames, which a frame counter does not show. */
static uint32_t g_flip_n, g_flip_max, g_flip_sum, g_flip_hist[6];
static void flip_stat(qwin *w)
{
    static uint64_t last, report;
    uint64_t now = w->be->now(w);
    if (last) {
        uint32_t d = (uint32_t)(now - last);
        g_flip_n++; g_flip_sum += d;
        if (d > g_flip_max) g_flip_max = d;
        g_flip_hist[d < 12 ? 0 : d < 20 ? 1 : d < 34 ? 2 : d < 50 ? 3 : d < 100 ? 4 : 5]++;
    }
    last = now;
    if (!report) report = now;
    if (now - report >= 5000u && g_flip_n) {
        qw_log(w, "Flips: %u in 5 s, %u ms on average, %u at most; under 12 ms %u, 12-20 %u, 20-34 %u, 34-50 %u, 50-100 %u, more %u",
               g_flip_n, g_flip_sum / g_flip_n, g_flip_max, g_flip_hist[0], g_flip_hist[1], g_flip_hist[2], g_flip_hist[3], g_flip_hist[4], g_flip_hist[5]);
        g_flip_n = g_flip_sum = g_flip_max = 0;
        memset(g_flip_hist, 0, sizeof(g_flip_hist));
        report = now;
    }
}
static void vsync_wait(qwin *w)
{
    static uint64_t next_us;
    uint64_t now_us;
    if (w->no_vsync) return;
    now_us = (uint64_t)w->be->now(w) * 1000u;
    if (!next_us || now_us >= next_us + 2u * VBL_US) next_us = now_us;   /* fell behind: do not rush afterwards */
    if (now_us < next_us) qw_thread_sleep(w, (uint32_t)((next_us - now_us + 999u) / 1000u));
    next_us += VBL_US;
}
/* the window of the last exclusive cooperative level: Blood II's renderer makes its primary
   surface with a second DirectDraw object that never had a window */
static uint32_t g_coop_hwnd;
static void present(qwin *w, dxobj *prim)
{
    dxobj *dd = prim->dd >= 0 ? &DXO(prim->dd) : NULL;
    qwnd *t = dd && dd->hwnd ? W(w, dd->hwnd) : g_coop_hwnd ? W(w, g_coop_hwnd) : NULL;
    /* No DirectDraw palette: the screen shows the system palette, which GDI programs set. */
    const uint32_t *pal = prim->pal >= 0 ? DXO(prim->pal).ent : prim->bpp == 8 ? qw_sys_palette() : NULL;
    int x, y, ww, hh, ox = 0, oy = 0, srcw = prim->sw, srch = prim->sh, part = 0;
    {   /* display gamma (QRX_GAMMA, see hle.c) on the colours an 8-bit screen shows */
        static uint32_t gpal[256];
        static uint8_t lut[256];
        static float have = 1.f;
        const char *e = getenv("QRX_GAMMA");
        float g = e ? (float)atof(e) : 1.f;
        if (!(g > 0.2f && g < 5.f)) g = 1.f;
        if (g != have) { int i; have = g; for (i = 0; i < 256; i++) lut[i] = (uint8_t)(255.f * powf((float)i / 255.f, 1.f / g) + 0.5f); }
        if (g != 1.f && pal) {
            int i;
            for (i = 0; i < 256; i++) { uint32_t v = pal[i]; gpal[i] = (v & 0xFF000000u) | (uint32_t)lut[v >> 16 & 255u] << 16 | (uint32_t)lut[v >> 8 & 255u] << 8 | lut[v & 255u]; }
            pal = gpal;
        }
    }
    if (!t) return;
    t = win_top(w, t);
    if (!t) return;
    w->frames++;
    frame_marker(w);
    if (w->verbose) {
        static uint64_t t0;
        static int f0;
        uint64_t now = w->be->now(w);
        if (!t0) { t0 = now; f0 = w->frames; }
        if (now - t0 >= 5000u) {
            qw_log(w, "DirectDraw: %d frames per second", (int)((w->frames - f0) * 1000u / (uint32_t)(now - t0)));
            qw_api_report(w);
            t0 = now; f0 = w->frames;
        }
    }
    if (dd && !dd->exclusive && prim->sw >= 1024) {
        /* Show the part of the desktop-sized primary that lies under the window. */
        int cx = t->x, cy = t->y, cw = t->cw, ch = t->ch;
        /* Some programs draw at a fixed place and expect their window to be there. It is
           elsewhere here, so the window follows the picture when they do not meet. */
        if (prim->drawn[2] > prim->drawn[0] && (prim->drawn[2] <= cx || prim->drawn[0] >= cx + cw || prim->drawn[3] <= cy || prim->drawn[1] >= cy + ch)) {
            cx = prim->drawn[0]; cy = prim->drawn[1];
            if (cw > prim->drawn[2] - cx) cw = prim->drawn[2] - cx;
            if (ch > prim->drawn[3] - cy) ch = prim->drawn[3] - cy;
        }
        const uint32_t *p8 = pal ? pal : qw_sys_palette();
        uint32_t src;
        if (cx < 0) cx = 0;
        if (cy < 0) cy = 0;
        if (cx + cw > prim->sw) cw = prim->sw - cx;
        if (cy + ch > prim->sh) ch = prim->sh - cy;
        if (cw <= 0 || ch <= 0) return;
        src = prim->mem + (uint32_t)cy * (uint32_t)prim->pitch + (uint32_t)cx * (uint32_t)prim->bpp / 8u;
        if (!w->grab_path[0] && t->be && w->be->present_frame && w->be->present_frame(w, t, src, prim->pitch, cw, ch, prim->bpp, p8)) return;
        /* no present_frame (headless tests): copy that part into the window like a full screen */
        ox = cx; oy = cy; srcw = cw; srch = ch; part = 1;
    }
    if (part) goto copy;
    if (t->cw != prim->sw || t->ch != prim->sh) {
        const qhle *mv = qw_find_hle("user32", "MoveWindow");
        uint32_t b[16];
        memset(b, 0, sizeof(b));
        b[0] = t->h; b[1] = 0; b[2] = 0; b[3] = (uint32_t)(prim->sw + t->nl + t->nr); b[4] = (uint32_t)(prim->sh + t->nt + t->nb); b[5] = 1;
        if (mv) mv->fn(w, b);
    }
    if (prim->rtg && g_fb.n) { fb_show(w, prim, pal); return; }
    if (!w->grab_path[0] && t->be && w->be->present_frame) {
        static uint32_t grey8[256];
        const uint32_t *p8 = pal;
        if (!p8) { int i; for (i = 0; i < 256; i++) grey8[i] = (uint32_t)i * 0x010101u; p8 = grey8; }
        if (w->be->present_frame(w, t, prim->mem, prim->pitch, prim->sw, prim->sh, prim->bpp, p8)) return;
    }
    if (prim->bpp >= 16 && t->fs_w == prim->sw && t->fs_h == prim->sh && t->fs_bpp == prim->bpp && t->be && w->be->present_deep &&
        w->be->present_deep(w, t, prim->mem, prim->pitch, prim->sw, prim->sh, prim->bpp)) return;
    if (prim->bpp == 8 && w->be->present8 && t->be) {      /* fast path: 8-bit frame straight to the backend */
        static uint8_t *frame;
        static size_t framen;
        size_t n = (size_t)prim->pitch * (size_t)prim->sh;
        static uint32_t grey[256];
        if (n > framen) { free(frame); frame = (uint8_t *)malloc(n); framen = frame ? n : 0; }
        if (frame) {
            if (!pal) { int i; for (i = 0; i < 256; i++) grey[i] = (uint32_t)i * 0x010101u; pal = grey; }
            x86_read_mem(C, prim->mem, frame, (uint32_t)n);
            w->be->present8(w, t, frame, prim->pitch, pal, prim->sw, prim->sh);
            return;
        }
    }
copy:
    surf_resize(&t->surf, t->cw, t->ch);
    ww = srcw < t->surf.w ? srcw : t->surf.w;
    hh = srch < t->surf.h ? srch : t->surf.h;
    {
        for (y = 0; y < hh; y++) {
            uint32_t *dst = t->surf.pix + (size_t)y * (size_t)t->surf.w;
            uint32_t ga = prim->mem + (uint32_t)((oy + y) * prim->pitch) + (uint32_t)ox * (uint32_t)prim->bpp / 8u;
            /* rows may cross guest pages: read through the page-safe accessors when needed */
            uint8_t *row = x86_host_ptr(C, ga);
            int contiguous = row && ((ga & 0xFFFu) + (uint32_t)prim->pitch <= 0x1000u);
            for (x = 0; x < ww; x++) {
                uint32_t v;
                if (prim->bpp == 8) {
                    uint8_t i8 = contiguous ? row[x] : x86_rd8(C, ga + (uint32_t)x);
                    v = pal ? pal[i8] : (uint32_t)i8 * 0x010101u;
                } else if (prim->bpp == 16) {
                    uint32_t p = contiguous ? (uint32_t)(row[x * 2] | (row[x * 2 + 1] << 8)) : x86_rd16(C, ga + (uint32_t)x * 2);
                    v = ((p >> 11 & 31) << 19) | ((p >> 5 & 63) << 10) | ((p & 31) << 3);
                } else v = (contiguous ? (uint32_t)(row[x * 4] | (row[x * 4 + 1] << 8) | (row[x * 4 + 2] << 16)) : x86_rd32(C, ga + (uint32_t)x * 4)) & 0xFFFFFF;
                dst[x] = v;
            }
        }
    }
    t->present = 1;
    t->px0 = 0; t->py0 = 0; t->px1 = t->surf.w; t->py1 = t->surf.h;
    if (w->be->present) w->be->present(w, t);
}

/* ------------------------------------------------------------------ IUnknown helpers */
static uint32_t addref(dxobj *o) { if (!o) return 0; return (uint32_t)++o->refs; }
/* The objects waits look at: DirectInput devices with an event (SetEventNotification) and
   sound buffers with notification positions. A wait tests them on every poll; going through all
   slots (1024 and more, over 1 KB each) for that made Allegro's input thread, which waits in
   MsgWaitForMultipleObjects, take nearly all the time (Wretcher, AGS 3.2). */
static int g_watch[64], g_nwatch;
static void watch_add(int i) { int k; for (k = 0; k < g_nwatch; k++) if (g_watch[k] == i) return; if (g_nwatch < 64) g_watch[g_nwatch++] = i; }
static void watch_del(int i) { int k; for (k = 0; k < g_nwatch; k++) if (g_watch[k] == i) { g_watch[k] = g_watch[--g_nwatch]; return; } }
static void obj_free(qwin *w, dxobj *o)
{
    watch_del(idx_of(o));
    if (o->rtg) fb_detach(w, 1);                      /* back to ordinary memory first */
    free(o->dcorig);
    if (o->ownmem) { qw_free(w, o->ownmem); o->ownmem = 0; }
    else if (o->mem) qw_free(w, o->mem);              /* each surface/buffer owns exactly one block (Flip swaps them) */
    qw_free(w, o->guest);
    o->type = OB_FREE;
}
static int guid_is(qwin *w, uint32_t g, uint32_t d1) { return g && RD32(g) == d1; }

/* ================================================================== DirectDraw */
/* For Direct3D on the host: +8 w, +12 h, +16 pitch, +20 bpp, +24 mem, +28 generation, +32..+44
 * r,g,b,a masks, +48 colour key on, +52 key, +56 palette as 256 0x00RRGGBB. */
static void publish(qwin *w, dxobj *s)
{
    uint32_t g = s->guest;
    s->gen++;
    WR32(g + 8, (uint32_t)s->sw); WR32(g + 12, (uint32_t)s->sh); WR32(g + 16, (uint32_t)s->pitch); WR32(g + 20, (uint32_t)s->bpp);
    WR32(g + 24, s->mem); WR32(g + 28, s->gen);
    WR32(g + 32, s->rm); WR32(g + 36, s->gm); WR32(g + 40, s->bm); WR32(g + 44, s->am);
    WR32(g + 48, (uint32_t)s->ck_on); WR32(g + 52, s->ck_lo);
    if (s->bpp == 8 && s->pal >= 0) {
        uint32_t k;
        if (!s->pal_mirror) s->pal_mirror = qw_alloc(w, 1024);
        for (k = 0; k < 256; k++) WR32(s->pal_mirror + k * 4, DXO(s->pal).ent[k]);
        WR32(g + 56, s->pal_mirror);
    }
}
static uint32_t new_surface(qwin *w, int dd, int sw, int sh, int bpp, uint32_t caps)
{
    int i = obj_new(w, OB_SURF, VT_SURF);
    dxobj *s;
    if (i < 0) return 0;
    s = &DXO(i);
    s->sw = sw; s->sh = sh; s->bpp = bpp; s->pitch = ((sw * bpp / 8) + 3) & ~3; s->caps = caps; s->dd = dd;
    s->mem = qw_alloc_video(w, (uint32_t)(s->pitch * sh) + 16u);
    if (!s->mem) { qw_log(w, "DirectDraw: no guest memory for %dx%d surface", sw, sh); s->type = OB_FREE; return 0; }
    return (uint32_t)i + 1;
}

static uint32_t d3d_new_root(qwin *w, int ver);
FN(dd_QueryInterface) {
    dxobj *o = ob(w, a[0], OB_DD);
    if (!o) return E_NOINTERFACE;
    if (guid_is(w, a[1], 0xB3A6F3E0u)) {                 /* IID_IDirectDraw2: second vtable on the same object */
        uint32_t g = qw_alloc(w, 12);
        WR32(g, g_vt[VT_DD2]); WR32(g + 4, (uint32_t)idx_of(o)); WR32(g + 8, DD_VER_TAG | 2u);
        o->refs++;
        WR32(a[2], g);
        return DD_OK;
    }
    if (guid_is(w, a[1], 0x9C59509Au) || guid_is(w, a[1], 0x15E65EC0u)) {   /* DD4, DD7: the DD2 table carries their methods */
        uint32_t g = qw_alloc(w, 12);
        WR32(g, g_vt[VT_DD2]); WR32(g + 4, (uint32_t)idx_of(o)); WR32(g + 8, DD_VER_TAG | (guid_is(w, a[1], 0x15E65EC0u) ? 7u : 4u));
        o->refs++;
        WR32(a[2], g);
        return DD_OK;
    }
    if (qw_host_gpu(w)) {
        int ver = guid_is(w, a[1], 0xF5049E77u) ? 7 : guid_is(w, a[1], 0xBB223240u) ? 3 : guid_is(w, a[1], 0x6AAE1EC1u) ? 2 : guid_is(w, a[1], 0x3BBA0080u) ? 1 : 0;
        if (ver) { uint32_t r = d3d_new_root(w, ver); WR32(r + 16, a[0]); WR32(a[2], r); return DD_OK; }   /* +16: its DirectDraw */
    }
    if (guid_is(w, a[1], 0x6C14DB80u)) {                 /* IID_IDirectDraw */
        if (RD32(a[0]) != g_vt[VT_DD]) {                 /* asked of a later version: the version 1 table (SetDisplayMode takes three values there) */
            uint32_t g = qw_alloc(w, 12);
            WR32(g, g_vt[VT_DD]); WR32(g + 4, (uint32_t)idx_of(o)); WR32(g + 8, DD_VER_TAG | 1u);
            o->refs++;
            WR32(a[2], g);
            return DD_OK;
        }
        addref(o); WR32(a[2], a[0]); return DD_OK;
    }
    if (w->verbose) qw_log(w, "IDirectDraw::QueryInterface(%08x-...): not supported", a[1] ? RD32(a[1]) : 0);
    WR32(a[2], 0);
    return E_NOINTERFACE;
}
FN(dd_AddRef) { return addref(ob(w, a[0], OB_DD)); }
FN(dd_Release) { dxobj *o = ob(w, a[0], OB_DD); if (!o) return 0; if (--o->refs > 0) return (uint32_t)o->refs; return 0; }
FN(dd_ok) { UNUSED; return DD_OK; }
FN(dd_CreateClipper) { int i = obj_new(w, OB_CLIP, VT_CLIP); if (i < 0) return E_FAIL_; WR32(a[2], DXO(i).guest); return DD_OK; }
FN(dd_CreatePalette) {                 /* (this, flags, entries, pp, outer) */
    int i = obj_new(w, OB_PAL, VT_PAL), k;
    if (i < 0) return E_FAIL_;
    for (k = 0; k < 256; k++) {
        uint32_t e = a[2] ? RD32(a[2] + (uint32_t)k * 4) : 0;   /* PALETTEENTRY r,g,b,flags */
        DXO(i).ent[k] = ((e & 0xFF) << 16) | (e & 0xFF00) | ((e >> 16) & 0xFF);
    }
    WR32(a[3], DXO(i).guest);
    return DD_OK;
}
static void fill_pf(qwin *w, uint32_t pf, int bpp)
{
    uint32_t i;
    for (i = 0; i < 32; i += 4) WR32(pf + i, 0);
    WR32(pf, 32);
    WR32(pf + 12, (uint32_t)bpp);
    if (bpp == 8) WR32(pf + 4, 0x20 | 0x40);                  /* PALETTEINDEXED8 | RGB */
    else {
        WR32(pf + 4, 0x40);
        if (bpp == 16) { WR32(pf + 16, 0xF800); WR32(pf + 20, 0x07E0); WR32(pf + 24, 0x001F); }
        else { WR32(pf + 16, 0xFF0000); WR32(pf + 20, 0xFF00); WR32(pf + 24, 0xFF); }
    }
}
static void fill_desc(qwin *w, uint32_t d, dxobj *s, uint32_t surfptr)
{
    uint32_t i;
    for (i = 4; i < 108; i += 4) WR32(d + i, 0);
    WR32(d, 108);
    WR32(d + 4, 0x1 | 0x2 | 0x4 | 0x8 | 0x1000 | (surfptr ? 0x800u : 0u));   /* CAPS HEIGHT WIDTH PITCH PIXELFORMAT [LPSURFACE] */
    WR32(d + 8, (uint32_t)s->sh); WR32(d + 12, (uint32_t)s->sw); WR32(d + 16, (uint32_t)s->pitch);
    if (s->primary && s->attached >= 0) { WR32(d + 4, RD32(d + 4) | 0x20); WR32(d + 20, (uint32_t)(s->nback ? s->nback : 1)); }
    if (s->nmip) { WR32(d + 4, RD32(d + 4) | 0x20000u); WR32(d + 24, (uint32_t)s->nmip + 1u); }   /* MIPMAPCOUNT */
    WR32(d + 36, surfptr);
    if (s->ck_on) { WR32(d + 64, s->ck_lo); WR32(d + 68, s->ck_hi); WR32(d + 4, RD32(d + 4) | 0x10000); }
    fill_pf(w, d + 72, s->bpp);
    if (s->rm | s->gm | s->bm) {
        WR32(d + 72 + 16, s->rm); WR32(d + 72 + 20, s->gm); WR32(d + 72 + 24, s->bm); WR32(d + 72 + 28, s->am);
        if (s->am) WR32(d + 72 + 4, RD32(d + 72 + 4) | 1u);   /* ALPHAPIXELS */
    }
    WR32(d + 104, s->caps);
    if (s->fourcc) {
        uint32_t i;
        WR32(d + 4, (RD32(d + 4) & ~0x8u) | 0x80000u);                          /* LINEARSIZE, not PITCH */
        WR32(d + 16, s->csize);
        for (i = 4; i < 32; i += 4) WR32(d + 72 + i, 0);
        WR32(d + 72 + 4, 4); WR32(d + 72 + 8, s->fourcc);                       /* DDPF_FOURCC */
    }
}
/* DXT1/3/5 blocks -> ARGB (DXT2/4 as 3/5) */
static uint32_t dxt_rgb(uint16_t c)
{
    uint32_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    return ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) | (b << 3 | b >> 2);
}
static uint32_t dxt_mix(uint32_t x, uint32_t y, int a, int b, int d)
{
    uint32_t r = 0;
    int k;
    for (k = 0; k < 24; k += 8) r |= ((((x >> k) & 255) * (uint32_t)a + ((y >> k) & 255) * (uint32_t)b) / (uint32_t)d) << k;
    return r;
}
static void dxt_decode(qwin *w, dxobj *s)
{
    int bw = (s->sw + 3) / 4, bh = (s->sh + 3) / 4, bx, by, i, j, bs = s->fourcc == 0x31545844u ? 8 : 16;
    uint32_t src = s->cmem;
    for (by = 0; by < bh; by++) for (bx = 0; bx < bw; bx++, src += (uint32_t)bs) {
        uint8_t blk[16];
        uint32_t pal[4], alpha[16], cb;
        uint16_t c0, c1;
        for (i = 0; i < bs; i++) blk[i] = x86_rd8(C, src + (uint32_t)i);
        cb = bs == 8 ? 0 : 8;
        c0 = (uint16_t)(blk[cb] | blk[cb + 1] << 8); c1 = (uint16_t)(blk[cb + 2] | blk[cb + 3] << 8);
        pal[0] = dxt_rgb(c0); pal[1] = dxt_rgb(c1);
        if (bs == 16 || c0 > c1) { pal[2] = dxt_mix(pal[0], pal[1], 2, 1, 3); pal[3] = dxt_mix(pal[0], pal[1], 1, 2, 3); }
        else { pal[2] = dxt_mix(pal[0], pal[1], 1, 1, 2); pal[3] = 0; }
        for (i = 0; i < 16; i++) alpha[i] = 255;
        if (bs == 8 && c0 <= c1) for (i = 0; i < 16; i++) if (((blk[4 + i / 4] >> ((i & 3) * 2)) & 3) == 3) alpha[i] = 0;
        if (s->fourcc == 0x33545844u || s->fourcc == 0x32545844u)               /* DXT3/2: 4-bit alpha */
            for (i = 0; i < 16; i++) { uint32_t v = (blk[i / 2] >> ((i & 1) * 4)) & 15; alpha[i] = v * 17; }
        else if (bs == 16) {                                                     /* DXT5/4: interpolated alpha */
            uint32_t a0 = blk[0], a1 = blk[1], ap[8];
            uint64_t bits = 0;
            ap[0] = a0; ap[1] = a1;
            if (a0 > a1) for (i = 1; i < 7; i++) ap[i + 1] = (a0 * (uint32_t)(7 - i) + a1 * (uint32_t)i) / 7;
            else { for (i = 1; i < 5; i++) ap[i + 1] = (a0 * (uint32_t)(5 - i) + a1 * (uint32_t)i) / 5; ap[6] = 0; ap[7] = 255; }
            for (i = 0; i < 6; i++) bits |= (uint64_t)blk[2 + i] << (8 * i);
            for (i = 0; i < 16; i++) alpha[i] = ap[(bits >> (3 * i)) & 7];
        }
        for (j = 0; j < 4; j++) for (i = 0; i < 4; i++) {
            int x = bx * 4 + i, y = by * 4 + j, k = j * 4 + i;
            if (x >= s->sw || y >= s->sh) continue;
            x86_wr32(C, s->mem + (uint32_t)(y * s->pitch + x * 4), pal[(blk[cb + 4 + j] >> (i * 2)) & 3] | alpha[k] << 24);
        }
    }
}
static int is_dxt(uint32_t fc) { return fc == 0x31545844u || fc == 0x32545844u || fc == 0x33545844u || fc == 0x34545844u || fc == 0x35545844u; }
static void dxt_attach(qwin *w, dxobj *s, uint32_t fc)
{
    uint32_t bw = (uint32_t)(s->sw + 3) / 4u, bh = (uint32_t)(s->sh + 3) / 4u, i;
    s->fourcc = fc;
    s->csize = bw * bh * (fc == 0x31545844u ? 8u : 16u);
    s->cmem = qw_alloc(w, s->csize);
    for (i = 0; i < s->csize; i += 4) WR32(s->cmem + i, 0);
    s->rm = 0xFF0000; s->gm = 0xFF00; s->bm = 0xFF; s->am = 0xFF000000u;
}
/* Whether the program made a Z buffer surface. Without one the host clears depth at every Present,
   as the hidden-surface removal the devices report (ZBUFFERLESSHSR) would */
static int g_zsurf_made;
static void d3d_tell_zbuf(qwin *w);
FN(dd_CreateSurface) {                  /* (this, desc, pp, outer) */
    dxobj *dd = ob(w, a[0], OB_DD);
    uint32_t d = a[1], flags, caps, id;
    int sw, sh, bpp;
    dxobj *s;
    if (!dd || !d) return DDERR_INVALIDPARAMS;
    flags = RD32(d + 4); caps = ((flags & 1) || RD32(d + 104)) ? RD32(d + 104) : 0x40;   /* Doom95 fills caps without the flag */
    if (w->verbose) qw_log(w, "DirectDraw: CreateSurface flags=%08x caps=%08x back=%u size=%ux%u", flags, caps, RD32(d + 20), RD32(d + 12), RD32(d + 8));
    if ((caps & 0x20000u) && !g_zsurf_made) { g_zsurf_made = 1; d3d_tell_zbuf(w); }                  /* ZBUFFER */
    /* No SetDisplayMode: the desktop's mode. A windowed program draws into a primary surface
     * as large as the desktop, at its window's screen position. */
    if (!dd->mw) { dd->mw = dd->exclusive ? 640 : 1024; dd->mh = dd->exclusive ? 480 : 768; dd->mbpp = qw_needs_256_colours(w) ? 8 : 16; }
    bpp = (flags & 0x1000) ? (int)RD32(d + 84) : dd->mbpp;
    if ((flags & 0x1000) && (RD32(d + 76) & 4u) && is_dxt(RD32(d + 80))) bpp = 32;   /* DXT: kept decoded as ARGB */
    if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) bpp = dd->mbpp;
    if (caps & 0x200) {                                                    /* PRIMARYSURFACE */
        id = new_surface(w, idx_of(dd), dd->mw, dd->mh, dd->mbpp, caps | 0x8000 | 0x4000 | ((caps & 0x10) ? 0x20 : 0));
        if (!id) return E_FAIL_;
        s = &DXO(id - 1); s->primary = 1;
        /* A FLIP primary always has a back buffer, even if the count flag is unset. */
        if (((flags & 0x20) && RD32(d + 20) >= 1) || (caps & 0x10)) {                       /* back buffer(s): one is supported */
            /* A real flip chain: primary -> back 1 -> ... -> back n -> primary. */
            uint32_t want = (flags & 0x20) ? RD32(d + 20) : 1, k;
            dxobj *last = s;
            if (want < 1) want = 1;
            if (want > 7) want = 7;
            for (k = 0; k < want; k++) {
                uint32_t bid = new_surface(w, idx_of(dd), dd->mw, dd->mh, dd->mbpp, (k == 0 ? 0x4u : 0u) | 0x10 | 0x4000);
                if (!bid) return E_FAIL_;
                DXO(bid - 1).back = 1;
                last->attached = (int)bid - 1;
                last = &DXO(bid - 1);
            }
            if (want > 1) last->attached = idx_of(s);
            s->nback = (int)want;
        }
        if (w->verbose) qw_log(w, "DirectDraw: primary %dx%dx%d%s", dd->mw, dd->mh, dd->mbpp, s->attached >= 0 ? " + back buffer" : "");
        fb_attach(w, dd, s);
    } else {
        sw = (flags & 4) ? (int)RD32(d + 12) : dd->mw;
        sh = (flags & 2) ? (int)RD32(d + 8) : dd->mh;
        if (sw <= 0 || sh <= 0 || sw > 4096 || sh > 4096) return DDERR_INVALIDPARAMS;
        id = new_surface(w, idx_of(dd), sw, sh, bpp, (caps | 0x800) & ~0x4000u);
        if (!id) return E_FAIL_;
        s = &DXO(id - 1); s->offscreen = 1;
        /* DDSD_LPSURFACE: the program's own memory, with its pitch (Blitz3D's images) */
        if ((flags & 0x800u) && RD32(d + 36)) { s->mem = RD32(d + 36); if ((flags & 8u) && (int32_t)RD32(d + 16) > 0) s->pitch = (int)RD32(d + 16); publish(w, s); }
        if ((flags & 0x1000) && (RD32(d + 76) & 4u) && is_dxt(RD32(d + 80))) { dxt_attach(w, s, RD32(d + 80)); publish(w, s); }
        if (flags & 0x10000) { s->ck_on = 1; s->ck_lo = RD32(d + 64); s->ck_hi = RD32(d + 68); }
        /* The format the program chose, usually one with alpha for its textures. */
        if ((flags & 0x1000) && (RD32(d + 76) & 0x40u) && bpp >= 16) {
            s->rm = RD32(d + 88); s->gm = RD32(d + 92); s->bm = RD32(d + 96);
            s->am = (RD32(d + 76) & 1u) ? RD32(d + 100) : 0;
            publish(w, s);
        }
        /* MIPMAP | COMPLEX: the smaller levels come with it, each attached to the one before;
           programs walk them with GetAttachedSurface (Final Reality does). Without a count the
           chain goes down to 1x1. Direct3D draws with the top level. */
        if ((caps & 0x400008u) == 0x400008u) {
            int levels = 1, x = sw, y = sh;
            dxobj *last = s;
            while (x > 1 || y > 1) { levels++; x = x > 1 ? x / 2 : 1; y = y > 1 ? y / 2 : 1; }
            if ((flags & 0x20000u) && RD32(d + 24) >= 1 && (int)RD32(d + 24) < levels) levels = (int)RD32(d + 24);
            x = sw; y = sh;
            while (s->nmip < levels - 1) {
                uint32_t mid;
                dxobj *m;
                x = x > 1 ? x / 2 : 1; y = y > 1 ? y / 2 : 1;
                mid = new_surface(w, idx_of(dd), x, y, bpp, ((caps | 0x800) & ~0x4000u) & ~0x200u);
                if (!mid) break;
                m = &DXO(mid - 1);
                m->offscreen = 1;
                m->ck_on = s->ck_on; m->ck_lo = s->ck_lo; m->ck_hi = s->ck_hi;
                m->rm = s->rm; m->gm = s->gm; m->bm = s->bm; m->am = s->am;
                if (s->fourcc) dxt_attach(w, m, s->fourcc);
                if (m->rm | m->gm | m->bm) publish(w, m);
                last->attached = (int)mid - 1;
                last = m;
                s->nmip++;
            }
            if (w->verbose) qw_log(w, "DirectDraw: %dx%d mipmap with %d levels", sw, sh, s->nmip + 1);
        }
    }
    WR32(a[2], s->guest);
    return DD_OK;
}
FN(dd_EnumDisplayModes) {               /* (this, flags, desc, ctx, callback) */
    /* The modes of a Windows graphics card, ascending. Programs index into what they get here:
     * GTA 1 builds a table of its 15, 16 and 32 bit modes and starts its levels in entry 6,
     * so it needs at least seven of them. */
    static const int modes[][3] = {
        { 320, 200, 8 }, { 320, 200, 16 }, { 320, 240, 8 }, { 320, 240, 16 },
        { 400, 300, 8 }, { 400, 300, 16 }, { 512, 384, 8 }, { 512, 384, 16 },
        { 640, 400, 8 }, { 640, 400, 16 }, { 640, 480, 8 }, { 640, 480, 16 },
        { 800, 600, 8 }, { 800, 600, 16 },
        /* added after the old list, so that its entries keep their places: 3DMark2000 starts
           in 1024x768 with 32 bits and refuses to run without that mode */
        { 640, 480, 32 }, { 800, 600, 32 }, { 1024, 768, 8 }, { 1024, 768, 16 }, { 1024, 768, 32 },
        /* and after those: 32-bit low resolutions and the 1280-wide modes AGS asks for with its
           scaling filters (a 320x200 game with the 4x filter needs 1280x800 at 32 bits) */
        { 320, 200, 32 }, { 320, 240, 32 }, { 640, 400, 32 }, { 1280, 720, 32 }, { 1280, 800, 16 },
        { 1280, 800, 32 }, { 1280, 960, 16 }, { 1280, 960, 32 }, { 1280, 1024, 32 }
    };
    uint32_t d = qw_alloc(w, 108);
    dxobj tmp;
    unsigned k;
    for (k = 0; k < sizeof(modes) / sizeof(modes[0]); k++) {
        memset(&tmp, 0, sizeof(tmp));
        tmp.sw = modes[k][0]; tmp.sh = modes[k][1]; tmp.bpp = modes[k][2]; tmp.pitch = tmp.sw * tmp.bpp / 8;
        fill_desc(w, d, &tmp, 0);
        WR32(d + 4, 0x2 | 0x4 | 0x8 | 0x1000 | 0x200000);                 /* + REFRESHRATE */
        WR32(d + 24, 60);
        if (!qw_call(w, a[4], 2, d, a[3], 0, 0)) break;
    }
    qw_free(w, d);
    return DD_OK;
}
FN(dd_GetCaps) {
    uint32_t i, p;
    UNUSED;
    for (i = 1; i < 3; i++) {
        p = a[i];
        if (!p) continue;
        { uint32_t sz = RD32(p), k; for (k = 4; k < sz && k < 400; k += 4) WR32(p + k, 0); }
        WR32(p + 4, 0x40 | 0x40000 | 0x80000);      /* BLT | COLORKEY | PALETTE */
        WR32(p + 12, 0x200);                        /* CKEYCAPS: SRCBLT */
        WR32(p + 24, 0x4 | 0x40);                   /* PALCAPS: 8BIT | PRIMARYSURFACE */
        WR32(p + 60, 8u << 20); WR32(p + 64, 8u << 20);
        /* With the host GPU the driver (not the emulation caps) has 3D: games that pick their
           device from DDCAPS_3D (Shadows of the Empire) otherwise find none and stop. */
        if (i == 1 && qw_host_gpu(w)) {
            uint32_t sz = RD32(p);
            WR32(p + 4, RD32(p + 4) | 0x1u);                         /* DDCAPS_3D */
            if (sz > 56) WR32(p + 56, 0x400u | 0x100u);              /* dwZBufferBitDepths: 16, 32 */
            if (sz >= 136) WR32(p + 132, 0x1000u | 0x2000u | 0x4000u | 0x20000u);   /* ddsCaps: TEXTURE 3DDEVICE VIDEOMEMORY ZBUFFER */
            if (sz >= 380) WR32(p + 364, 0x1000u | 0x2000u | 0x4000u | 0x20000u);   /* DX6's ddsCaps (DDSCAPS2) at the end */
        }
    }
    return DD_OK;
}
FN(dd_GetDisplayMode) {
    dxobj *dd = ob(w, a[0], OB_DD), tmp;
    if (!dd) return DDERR_INVALIDPARAMS;
    memset(&tmp, 0, sizeof(tmp));
    tmp.sw = dd->mw ? dd->mw : 640; tmp.sh = dd->mh ? dd->mh : 480; tmp.bpp = dd->mbpp ? dd->mbpp : 16; tmp.pitch = tmp.sw * tmp.bpp / 8;
    fill_desc(w, a[1], &tmp, 0);
    return DD_OK;
}
FN(dd_GetFourCCCodes) { UNUSED; if (a[1]) WR32(a[1], 0); return DD_OK; }
FN(dd_GetMonitorFrequency) { UNUSED; if (a[1]) WR32(a[1], 60); return DD_OK; }
FN(dd_GetScanLine) { UNUSED; if (a[1]) WR32(a[1], 0); return DD_OK; }
/* A 60 Hz display spends about 2 ms of each 16 in vertical blank. Programs wait
 * for this to change, so a constant answer hangs them. */
FN(dd_GetVerticalBlankStatus) { if (a[1]) WR32(a[1], (uint32_t)w->be->now(w) % 16u < 2u); return DD_OK; }
/* (this, flags, event): BLOCKBEGIN and BLOCKEND wait, the event form is not supported. */
FN(dd_WaitForVerticalBlank) { if (a[1] & 4u) return DDERR_INVALIDPARAMS; vsync_wait(w); return DD_OK; }
FN(dd_SetCooperativeLevel) {
    dxobj *dd = ob(w, a[0], OB_DD);
    if (!dd) return DDERR_INVALIDPARAMS;
    dd->hwnd = a[1];
    if (a[1] && (a[2] & 0x10)) g_coop_hwnd = a[1];
    dd->exclusive = (a[2] & 0x10) != 0;
    if (w->verbose) qw_log(w, "DirectDraw: cooperative level %08x window %08x", a[2], a[1]);
    return DD_OK;
}
/* exclusive 8-bit modes: ask the backend for an own screen of that size (AROS) */
static void fullscreen(qwin *w, dxobj *dd, int on)
{
    qwnd *t = dd->hwnd ? W(w, dd->hwnd) : NULL;
    if (t) t = win_top(w, t);
    if (!t || !w->be->reopen) return;
    fb_detach(w, 1);                                  /* mode change: display buffers go away */
    if (on && !dd->exclusive) return;
    /* The program asked for the whole display. It gets a window of that size and is told
     * its mode was set: the conversion happens when frames are shown. */
    if (on && w->windowed) {
        if (t->force_frame && t->cw == dd->mw && t->ch == dd->mh) return;
        t->force_frame = 1;
        t->nl = t->nr = t->nt = t->nb = 0;
        t->cw = dd->mw; t->ch = dd->mh;
        if (t->be) w->be->reopen(w, t);
        return;
    }
    if (on) {
        const qhle *mv = qw_find_hle("user32", "MoveWindow");
        uint32_t b[16];
        memset(b, 0, sizeof(b));
        if (mv && (t->cw != dd->mw || t->ch != dd->mh)) {
            b[0] = t->h; b[3] = (uint32_t)(dd->mw + t->nl + t->nr); b[4] = (uint32_t)(dd->mh + t->nt + t->nb); b[5] = 1;
            mv->fn(w, b);
        }
        if (t->fs_w == dd->mw && t->fs_h == dd->mh && t->fs_bpp == dd->mbpp) return;
        t->fs_w = dd->mw; t->fs_h = dd->mh; t->fs_bpp = dd->mbpp;
    } else {
        if (!t->fs_w) return;
        t->fs_w = t->fs_h = t->fs_bpp = 0;
    }
    if (t->be) w->be->reopen(w, t);
}
static uint32_t set_mode(qwin *w, uint32_t self, uint32_t mw, uint32_t mh, uint32_t bpp)
{
    dxobj *dd = ob(w, self, OB_DD);
    if (!dd) return DDERR_INVALIDPARAMS;
    if ((bpp != 8 && bpp != 16 && bpp != 32) || mw < 64 || mh < 64 || mw > 1600 || mh > 1200) {
        qw_log(w, "DirectDraw: display mode %ux%ux%u not supported", mw, mh, bpp);
        return 0x8876024Eu;                         /* DDERR_UNSUPPORTEDMODE */
    }
    dd->mw = (int)mw; dd->mh = (int)mh; dd->mbpp = (int)bpp;
    qw_dd_mode_bpp = (int)bpp;
    if (w->verbose) qw_log(w, "DirectDraw: display mode %ux%ux%u", mw, mh, bpp);
    fullscreen(w, dd, 1);
    return DD_OK;
}
/* Alt+Enter: the program keeps its mode, only where the frames go changes. */
void qw_dd_toggle_window(qwin *w)
{
    int i;
    for (i = 0; i < g_onum; i++) {
        dxobj *dd = &DXO(i);
        qwnd *t;
        if (dd->type != OB_DD || !dd->exclusive || !dd->hwnd || !dd->mw) continue;
        t = W(w, dd->hwnd);
        if (t) t = win_top(w, t);
        if (!t || !w->be->reopen) continue;
        fb_detach(w, 1);
        w->windowed = !w->windowed;
        t->frame_direct = 0;
        if (w->windowed) {
            t->force_frame = 1;
            t->fs_w = t->fs_h = t->fs_bpp = 0;
            t->nl = t->nr = t->nt = t->nb = 0;
        } else {
            t->force_frame = 0;
            t->fs_w = dd->mw; t->fs_h = dd->mh; t->fs_bpp = dd->mbpp;
        }
        t->cw = dd->mw; t->ch = dd->mh;
        if (t->be) w->be->reopen(w, t);
        if (w->verbose) qw_log(w, "DirectDraw: Alt+Enter, now %s", w->windowed ? "in a window" : "fullscreen");
        return;
    }
}
FN(dd_RestoreDisplayMode) { dxobj *dd = ob(w, a[0], OB_DD); if (dd) fullscreen(w, dd, 0); return DD_OK; }
FN(dd_SetDisplayMode) { return set_mode(w, a[0], a[1], a[2], a[3]); }
FN(dd2_SetDisplayMode) { return set_mode(w, a[0], a[1], a[2], a[3]); }
FN(dd2_GetAvailableVidMem) { UNUSED; if (a[2]) WR32(a[2], 8u << 20); if (a[3]) WR32(a[3], 8u << 20); return DD_OK; }

/* ------------------------------------------------------------------ surfaces */
static dxobj *sf(qwin *w, uint32_t g) { return ob(w, g, OB_SURF); }
static uint32_t d3d_new_texture(qwin *w, uint32_t surface, int v2);
FN(s_QueryInterface) {
    dxobj *s = sf(w, a[0]);
    uint32_t d1 = a[1] ? RD32(a[1]) : 0;
    if (s && (d1 == 0x2CDCD9E0u || d1 == 0x93281502u)) { WR32(a[2], d3d_new_texture(w, a[0], d1 == 0x93281502u)); return DD_OK; }
    /* DirectX 3: the device is the render target's IID_IDirect3DHALDevice / RGB / MMX / Ramp face */
    if (s && qw_host_gpu(w) && (d1 == 0x84E63DE0u || d1 == 0xA4665C60u || d1 == 0x881949A1u || d1 == 0xF2086B20u)) {
        extern uint32_t qw_d3d1_device(qwin *w, uint32_t surface);
        uint32_t d = qw_d3d1_device(w, a[0]);
        WR32(a[2], d);
        return d ? DD_OK : E_NOINTERFACE;
    }
    if (s && d1 == 0x69C11C3Eu) {                 /* IDirectDrawGammaControl: its own vtable on the surface */
        uint32_t g = qw_alloc(w, 8);
        WR32(g, g_vt[VT_GAMMA]); WR32(g + 4, RD32(a[0] + 4));
        addref(s); WR32(a[2], g); return DD_OK;
    }
    if (s && (d1 == 0x6C14DB81u || d1 == 0x57805885u || d1 == 0xDA044E00u || d1 == 0x0B2B8630u || d1 == 0x06675A80u)) { addref(s); WR32(a[2], s->guest); return DD_OK; }  /* Surface, Surface2, Surface3 */
    if (w->verbose) qw_log(w, "IDirectDrawSurface::QueryInterface(%08x-...): not supported", d1);
    WR32(a[2], 0);
    return E_NOINTERFACE;
}
FN(s_AddRef) { return addref(sf(w, a[0])); }
FN(s_Release) {
    dxobj *s = sf(w, a[0]);
    if (!s) return 0;
    if (--s->refs > 0) return (uint32_t)s->refs;
    if (s->nmip) {
        int k = s->attached, n;
        for (n = 0; n < s->nmip && k >= 0 && DXO(k).type == OB_SURF; n++) {
            int next = DXO(k).attached;
            obj_free(w, &DXO(k));
            k = next;
        }
    }
    if (s->primary) {
        int k = s->attached, n;
        for (n = 0; n < s->nback && k >= 0 && DXO(k).type == OB_SURF && k != idx_of(s); n++) {
            int next = DXO(k).attached;
            obj_free(w, &DXO(k));
            k = next;
        }
    }
    obj_free(w, s);
    return 0;
}
static int rect_of(qwin *w, uint32_t p, int *r, int dw, int dh)
{
    if (!p) { r[0] = 0; r[1] = 0; r[2] = dw; r[3] = dh; return 1; }
    r[0] = (int32_t)RD32(p); r[1] = (int32_t)RD32(p + 4); r[2] = (int32_t)RD32(p + 8); r[3] = (int32_t)RD32(p + 12);
    return r[2] > r[0] && r[3] > r[1];
}
static uint32_t get_px(qwin *w, dxobj *s, int x, int y)
{
    uint32_t a = s->mem + (uint32_t)(y * s->pitch);
    if (s->bpp == 8) return x86_rd8(C, a + (uint32_t)x);
    if (s->bpp == 16) return x86_rd16(C, a + (uint32_t)x * 2);
    return x86_rd32(C, a + (uint32_t)x * 4);
}
static void put_px(qwin *w, dxobj *s, int x, int y, uint32_t v)
{
    uint32_t a = s->mem + (uint32_t)(y * s->pitch);
    if (s->bpp == 8) x86_wr8(C, a + (uint32_t)x, (uint8_t)v);
    else if (s->bpp == 16) x86_wr16(C, a + (uint32_t)x * 2, (uint16_t)v);
    else x86_wr32(C, a + (uint32_t)x * 4, v);
}
/* copy rows with host memcpy when no colour key / scaling is involved (the hot path) */
static void blit(qwin *w, dxobj *d, int *dr, dxobj *s, int *sr, int key, uint32_t klo, uint32_t khi)
{
    int dw = dr[2] - dr[0], dh = dr[3] - dr[1], sw = sr[2] - sr[0], sh = sr[3] - sr[1], x, y;
    int bpp = d->bpp / 8;
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    if (!key && dw == sw && dh == sh && s->bpp == d->bpp) {
        uint8_t row[16384];
        int n = dw * bpp;
        for (y = 0; y < dh; y++) {
            int sy = sr[1] + y, dy = dr[1] + y;
            int x0 = dr[0], sx0 = sr[0], m = n;
            if (dy < 0 || dy >= d->sh || sy < 0 || sy >= s->sh) continue;
            if (x0 < 0) { sx0 -= x0; m += x0 * bpp; x0 = 0; }
            if (sx0 < 0) { x0 -= sx0; m += sx0 * bpp; sx0 = 0; }
            if (x0 * bpp + m > d->pitch) m = d->pitch - x0 * bpp;
            if (sx0 * bpp + m > s->pitch) m = s->pitch - sx0 * bpp;
            if (m <= 0 || m > (int)sizeof(row)) continue;
            x86_read_mem(C, s->mem + (uint32_t)(sy * s->pitch + sx0 * bpp), row, (uint32_t)m);
            x86_write_mem(C, d->mem + (uint32_t)(dy * d->pitch + x0 * bpp), row, (uint32_t)m);
        }
        return;
    }
    for (y = 0; y < dh; y++) {
        int dy = dr[1] + y, sy = sr[1] + (dh == sh ? y : y * sh / dh);
        if (dy < 0 || dy >= d->sh || sy < 0 || sy >= s->sh) continue;
        for (x = 0; x < dw; x++) {
            int dx = dr[0] + x, sx = sr[0] + (dw == sw ? x : x * sw / dw);
            uint32_t v;
            if (dx < 0 || dx >= d->sw || sx < 0 || sx >= s->sw) continue;
            v = get_px(w, s, sx, sy);
            if (key && v >= klo && v <= khi) continue;
            put_px(w, d, dx, dy, v);
        }
    }
}
static void fill(qwin *w, dxobj *d, int *r, uint32_t color)
{
    int x, y, x0 = r[0] < 0 ? 0 : r[0], y0 = r[1] < 0 ? 0 : r[1], x1 = r[2] > d->sw ? d->sw : r[2], y1 = r[3] > d->sh ? d->sh : r[3];
    uint8_t row[16384];
    int bpp = d->bpp / 8, n = (x1 - x0) * bpp;
    if (x1 <= x0 || y1 <= y0 || n > (int)sizeof(row)) return;
    for (x = 0; x < x1 - x0; x++) {
        if (bpp == 1) row[x] = (uint8_t)color;
        else if (bpp == 2) { row[x * 2] = (uint8_t)color; row[x * 2 + 1] = (uint8_t)(color >> 8); }
        else { row[x * 4] = (uint8_t)color; row[x * 4 + 1] = (uint8_t)(color >> 8); row[x * 4 + 2] = (uint8_t)(color >> 16); row[x * 4 + 3] = (uint8_t)(color >> 24); }
    }
    for (y = y0; y < y1; y++) x86_write_mem(C, d->mem + (uint32_t)(y * d->pitch + x0 * bpp), row, (uint32_t)n);
}
static void after_draw(qwin *w, dxobj *d) { publish(w, d); if (d->primary) present(w, d); }
FN(s_SetClipper) { dxobj *d = sf(w, a[0]); if (d) d->clipper = a[1]; return DD_OK; }
FN(s_GetClipper) {
    dxobj *d = sf(w, a[0]), *c = d && d->clipper ? ob(w, d->clipper, OB_CLIP) : NULL;
    if (!c) { WR32(a[1], 0); return 0x887600CDu; }       /* DDERR_NOCLIPPERATTACHED */
    addref(c);
    WR32(a[1], d->clipper);
    return DD_OK;
}
static int g_d3d_active;
static int g_d3d_rt = -1;              /* the surface the Direct3D device draws on */
static void d3d_host_present(qwin *w);
static uint32_t call_host(qwin *w, const char *name, int n, const uint32_t *args);
/* A 2D copy onto the surface Direct3D draws on lands in the host's frame: fetch it, copy, put it back */
static uint32_t rt_args(dxobj *s, uint32_t *args);
static int rt_is_host(dxobj *d) { return g_d3d_active && (d->primary || d->back || idx_of(d) == g_d3d_rt) && d->bpp >= 15 && !(d->caps & 0x20000u); }
/* The frame is fetched once and put back before the next Direct3D call: a menu of many small
   copies (Blitz3D's text) costs one round trip, not one per copy. */
static int g_rt_open = -1;
void (*qw_inproc_pre)(qwin *w, const char *name);   /* hostapi_inproc.c calls it before each host call */
static void rt_close(qwin *w)
{
    if (g_rt_open >= 0) {
        uint32_t args[5];
        dxobj *d = &DXO(g_rt_open);
        g_rt_open = -1;
        call_host(w, "D3DL_UnlockRT", (int)rt_args(d, args), args);
    }
}
static void rt_open(qwin *w, dxobj *d)
{
    uint32_t args[5];
    if (g_rt_open == idx_of(d)) return;
    rt_close(w);
    call_host(w, "D3DL_LockRT", (int)rt_args(d, args), args);
    g_rt_open = idx_of(d);
}
static void rt_pre(qwin *w, const char *n)
{
    if (g_rt_open >= 0 && !strncmp(n, "D3DL_", 5) && strcmp(n, "D3DL_LockRT") && strcmp(n, "D3DL_UnlockRT")) rt_close(w);
}
static void blit_rt(qwin *w, dxobj *d, int *dr, dxobj *s, int *sr, int key, uint32_t lo, uint32_t hi)
{
    if (rt_is_host(d) && s != d && !rt_is_host(s)) rt_open(w, d);
    blit(w, d, dr, s, sr, key, lo, hi);
}
FN(s_Blt) {                              /* (this, destrect, src, srcrect, flags, fx) */
    dxobj *d = sf(w, a[0]), *s = a[2] ? sf(w, a[2]) : NULL;
    uint32_t fl = a[4], fx = a[5];
    int dr[4], sr[4];
    if (!d) return DDERR_INVALIDPARAMS;
    if (s && s->fourcc && d->fourcc && s->csize == d->csize) {        /* DXT to DXT: the blocks too */
        uint32_t i;
        for (i = 0; i < d->csize; i += 4) WR32(d->cmem + i, RD32(s->cmem + i));
    }
    /* A primary with a clipper is drawn on in screen coordinates. Ours shows only the window. */
    {
        dxobj *cl = d->primary && d->clipper && d->sw < 1024 ? ob(w, d->clipper, OB_CLIP) : NULL;
        if (cl && cl->hwnd && a[1]) {
            extern void qw_client_origin(qwin *w, uint32_t h, int *x, int *y);
            int ox = 0, oy = 0;
            qw_client_origin(w, cl->hwnd, &ox, &oy);
            dr[0] = (int32_t)RD32(a[1]) - ox; dr[1] = (int32_t)RD32(a[1] + 4) - oy;
            dr[2] = (int32_t)RD32(a[1] + 8) - ox; dr[3] = (int32_t)RD32(a[1] + 12) - oy;
            if (dr[2] <= dr[0] || dr[3] <= dr[1]) return DD_OK;
        } else if (!rect_of(w, a[1], dr, d->sw, d->sh)) return DD_OK;
    }
    /* With Direct3D on the host GPU, the frame is the host's: a fill of the render target or of a
       Z buffer is a Clear there (Shadows of the Empire clears its back buffer so) */
    if (g_d3d_active && (fl & (0x400u | 0x20000u | 0x02000000u)) && !(d->caps & 0x1000u) && (d->bpp >= 15 || (d->caps & 0x20000u))) {
        static uint32_t rect;
        uint32_t args[7], v = fx ? RD32(fx + 80) : 0, col = 0xFF000000u, k, ch[3] = { 0, 0, 0 };
        uint32_t m[3];
        if (!rect) rect = qw_alloc(w, 16);
        WR32(rect, (uint32_t)dr[0]); WR32(rect + 4, (uint32_t)dr[1]); WR32(rect + 8, (uint32_t)dr[2]); WR32(rect + 12, (uint32_t)dr[3]);
        m[0] = d->rm ? d->rm : d->bpp == 16 ? 0xF800u : 0xFF0000u;
        m[1] = d->gm ? d->gm : d->bpp == 16 ? 0x07E0u : 0x00FF00u;
        m[2] = d->bm ? d->bm : d->bpp == 16 ? 0x001Fu : 0x0000FFu;
        for (k = 0; k < 3; k++) if (m[k]) { uint32_t sh = 0, mx = m[k]; while (!(mx & 1u)) { mx >>= 1; sh++; } ch[k] = ((v & m[k]) >> sh) * 255u / mx; }
        col |= ch[0] << 16 | ch[1] << 8 | ch[2];
        args[0] = 0; args[1] = 1; args[2] = rect;
        if ((fl & (0x20000u | 0x02000000u)) || (d->caps & 0x20000u)) { args[3] = 2; args[4] = 0; args[5] = 0x3F800000u; }   /* D3DCLEAR_ZBUFFER, 1.0 */
        else { args[3] = 1; args[4] = col; args[5] = 0x3F800000u; }                                         /* D3DCLEAR_TARGET */
        args[6] = 0;
        call_host(w, "D3DL_Clear", 7, args);
    }
    if (fl & 0x400) {                                                  /* COLORFILL */
        fill(w, d, dr, fx ? RD32(fx + 80) : 0);
        after_draw(w, d);
        return DD_OK;
    }
    if (fl & 0x02000000u) {                                            /* DEPTHFILL */
        if (d->bpp >= 8) fill(w, d, dr, fx ? RD32(fx + 80) : 0xFFFFFFFFu);
        return DD_OK;
    }
    if (!s) {
        if ((fl & 0x20000) && fx && RD32(fx + 8) == 0x00000042u) { fill(w, d, dr, 0); after_draw(w, d); return DD_OK; }   /* ROP BLACKNESS */
        if (w->verbose) qw_log(w, "IDirectDrawSurface::Blt flags %08x without source: ignored", fl);
        return DD_OK;
    }
    /* A windowed program draws with Direct3D on an offscreen surface and copies it to the window's
       primary (Blitz3D's Gun Wing): that copy shows the host's frame. */
    if (g_d3d_active && d->primary && idx_of(s) == g_d3d_rt && !s->primary) { d3d_host_present(w); return DD_OK; }
    if (!rect_of(w, a[3], sr, s->sw, s->sh)) return DD_OK;
    memcpy(d->drawn, dr, sizeof(d->drawn));
    if (fl & 0x10000) blit_rt(w, d, dr, s, sr, 1, RD32(fx + 92), RD32(fx + 96));       /* KEYSRCOVERRIDE */
    else blit_rt(w, d, dr, s, sr, (fl & 0x8000) && s->ck_on, s->ck_lo, s->ck_hi);        /* KEYSRC */
    after_draw(w, d);
    return DD_OK;
}
FN(s_BltFast) {                          /* (this, x, y, src, srcrect, trans) */
    dxobj *d = sf(w, a[0]), *s = sf(w, a[3]);
    int dr[4], sr[4];
    if (!d || !s) return DDERR_INVALIDPARAMS;
    if (!rect_of(w, a[4], sr, s->sw, s->sh)) return DD_OK;
    dr[0] = (int32_t)a[1]; dr[1] = (int32_t)a[2]; dr[2] = dr[0] + sr[2] - sr[0]; dr[3] = dr[1] + sr[3] - sr[1];
    memcpy(d->drawn, dr, sizeof(d->drawn));
    blit_rt(w, d, dr, s, sr, (a[5] & 1) && s->ck_on, s->ck_lo, s->ck_hi);
    after_draw(w, d);
    return DD_OK;
}
static void d3d_host_present(qwin *w);
FN(s_Flip) {
    dxobj *p = sf(w, a[0]), *b;
    uint32_t t;
    if (!p) return DDERR_INVALIDPARAMS;
    if (w->verbose) flip_stat(w);
    /* DDFLIP_NOVSYNC asks not to wait */
    if (!(a[2] & 8u)) vsync_wait(w);
    if (g_d3d_active) { d3d_host_present(w); return DD_OK; }
    if (p->attached < 0) { present(w, p); return DD_OK; }
    b = &DXO(p->attached);
    if (p->nback > 1) {
        /* Each surface takes the memory of the next one; the last gets the old front. */
        dxobj *cur = p;
        int n;
        t = p->mem;
        for (n = 0; n < p->nback; n++) { dxobj *next = &DXO(cur->attached); cur->mem = next->mem; cur = next; }
        cur->mem = t;
        present(w, p);
        return DD_OK;
    }
    t = p->mem; p->mem = b->mem; b->mem = t;           /* swap front and back buffer memory */
    if (p->rtg) { int f = p->fb; p->fb = b->fb; b->fb = f; }   /* RTG direct: the page flip itself */
    present(w, p);
    return DD_OK;
}
FN(s_GetAttachedSurface) {
    dxobj *s = sf(w, a[0]);
    if (!s || s->attached < 0) { WR32(a[2], 0); return DDERR_NOTFOUND; }
    addref(&DXO(s->attached));
    WR32(a[2], DXO(s->attached).guest);
    return DD_OK;
}
FN(s_EnumAttachedSurfaces) {             /* (this, ctx, callback(surface, desc, ctx)) */
    dxobj *s = sf(w, a[0]);
    if (s && s->attached >= 0) {
        uint32_t d = qw_alloc(w, 108);
        fill_desc(w, d, &DXO(s->attached), 0);
        addref(&DXO(s->attached));
        qw_call(w, a[2], 3, DXO(s->attached).guest, d, a[1], 0);
        qw_free(w, d);
    }
    return DD_OK;
}
FN(s_GetCaps) { dxobj *s = sf(w, a[0]); if (!s) return DDERR_INVALIDPARAMS; WR32(a[1], s->caps); return DD_OK; }
FN(s_GetColorKey) { dxobj *s = sf(w, a[0]); if (!s || !s->ck_on) return 0x887600F0u; WR32(a[2], s->ck_lo); WR32(a[2] + 4, s->ck_hi); return DD_OK; }
FN(s_SetColorKey) {                      /* (this, flags, key) */
    dxobj *s = sf(w, a[0]);
    if (!s) return DDERR_INVALIDPARAMS;
    if (!(a[1] & 8)) return DD_OK;                    /* only SRCBLT keys are used for blits */
    if (!a[2]) { s->ck_on = 0; return DD_OK; }
    s->ck_on = 1; s->ck_lo = RD32(a[2]); s->ck_hi = RD32(a[2] + 4);
    if (s->ck_hi < s->ck_lo) s->ck_hi = s->ck_lo;
    publish(w, s);
    return DD_OK;
}
FN(s_GetPixelFormat) {
    dxobj *s = sf(w, a[0]);
    if (!s) return DDERR_INVALIDPARAMS;
    fill_pf(w, a[1], s->bpp);
    if (s->rm | s->gm | s->bm) {
        WR32(a[1] + 16, s->rm); WR32(a[1] + 20, s->gm); WR32(a[1] + 24, s->bm); WR32(a[1] + 28, s->am);
        if (s->am) WR32(a[1] + 4, RD32(a[1] + 4) | 1u);
    }
    return DD_OK;
}
FN(s_GetSurfaceDesc) { dxobj *s = sf(w, a[0]); if (!s) { if (w->verbose) qw_log(w, "GetSurfaceDesc(%08x): not a surface (vt %08x, +4 %08x)", a[0], a[0] ? RD32(a[0]) : 0, a[0] ? RD32(a[0] + 4) : 0); return DDERR_INVALIDPARAMS; } fill_desc(w, a[1], s, 0); return DD_OK; }
/* With Direct3D on the host GPU the picture of the render target lives there. A program that locks
   it to draw itself (Rogue Squadron's loading and intro screens) gets that picture in the surface
   memory, and what it changes goes back over the frame on Unlock (D3DL_LockRT / D3DL_UnlockRT). */
static int g_rt_locked = -1;
static uint32_t rt_args(dxobj *s, uint32_t *args)
{
    args[0] = s->mem; args[1] = (uint32_t)s->sw; args[2] = (uint32_t)s->sh; args[3] = (uint32_t)s->pitch;
    args[4] = s->bpp == 32 ? 2u : (s->rm == 0x7C00u ? 1u : 0u);
    return 5;
}
FN(s_Lock) {                             /* (this, rect, desc, flags, event) */
    dxobj *s = sf(w, a[0]);
    int r[4];
    if (!s || !a[2]) return DDERR_INVALIDPARAMS;
    rect_of(w, a[1], r, s->sw, s->sh);
    if (g_d3d_active && (s->primary || s->back || idx_of(s) == g_d3d_rt) && s->bpp >= 15 && !(s->caps & 0x20000u)) {
        uint32_t args[5];
        rt_close(w);
        call_host(w, "D3DL_LockRT", (int)rt_args(s, args), args);
        g_rt_locked = (a[3] & 0x10u) ? -1 : idx_of(s);               /* DDLOCK_READONLY: nothing comes back */
    }
    if (s->fourcc) { fill_desc(w, a[2], s, s->cmem); return DD_OK; }     /* the blocks, whole */
    fill_desc(w, a[2], s, s->mem + (uint32_t)(r[1] * s->pitch + r[0] * (s->bpp / 8)));
    return DD_OK;
}
FN(s_Unlock) {
    dxobj *s = sf(w, a[0]);
    if (!s) return DD_OK;
    if (g_d3d_active && g_rt_locked >= 0 && g_rt_locked == idx_of(s)) {
        uint32_t args[5];
        g_rt_locked = -1;
        call_host(w, "D3DL_UnlockRT", (int)rt_args(s, args), args);
        /* The front buffer is what the screen shows: drawing on it is seen at once, without a Flip.
           Rogue Squadron's menu draws so after its intro and never flips again. */
        if (s->primary && !s->back) { args[0] = 0; call_host(w, "D3DL_Present", 1, args); }
        return DD_OK;
    }
    if (s->fourcc) {
        static int nd;
        const char *dd = getenv("QRX_DXT_DUMP");
        dxt_decode(w, s);
        if (dd && nd < 40 && s->sw >= 64) {                 /* QRX_DXT_DUMP=dir: the first decoded textures as PPM */
            char fn[600];
            FILE *f;
            snprintf(fn, sizeof(fn), "%s/dxt%02d.ppm", dd, nd++);
            if ((f = fopen(fn, "wb")) != NULL) {
                int x, y;
                fprintf(f, "P6\n%d %d\n255\n", s->sw, s->sh);
                for (y = 0; y < s->sh; y++) for (x = 0; x < s->sw; x++) {
                    uint32_t v = x86_rd32(C, s->mem + (uint32_t)(y * s->pitch + x * 4));
                    fputc((int)(v >> 16) & 255, f); fputc((int)(v >> 8) & 255, f); fputc((int)v & 255, f);
                }
                fclose(f);
            }
        }
    }
    publish(w, s); after_draw(w, s);
    return DD_OK;
}
FN(s_GetPalette) { dxobj *s = sf(w, a[0]); if (!s || s->pal < 0) { WR32(a[1], 0); return DDERR_NOPALETTEATTACHED; } addref(&DXO(s->pal)); WR32(a[1], DXO(s->pal).guest); return DD_OK; }
FN(s_SetPalette) {
    dxobj *s = sf(w, a[0]), *p = a[1] ? ob(w, a[1], OB_PAL) : NULL;
    if (!s) return DDERR_INVALIDPARAMS;
    s->pal = p ? idx_of(p) : -1;
    if (p) p->refs++;
    if (s->attached >= 0) DXO(s->attached).pal = s->pal;
    publish(w, s);
    if (s->primary) present(w, s);
    return DD_OK;
}
FN(s_IsLost) { UNUSED; return DD_OK; }
FN(s_GetDC) {                            /* memory DC on a 32-bit copy of the surface */
    dxobj *s = sf(w, a[0]);
    const uint32_t *pal;
    const qhle *ccdc = qw_find_hle("gdi32", "CreateCompatibleDC"), *sel = qw_find_hle("gdi32", "SelectObject");
    uint32_t b[16], dc, bm;
    qobj *o;
    int x, y;
    if (!s || !ccdc || !sel) return E_FAIL_;
    if (rt_is_host(s)) rt_open(w, s);                    /* GDI text on the Direct3D frame */
    if (s->dc) { WR32(a[1], s->dc); return DD_OK; }
    pal = s->pal >= 0 ? DXO(s->pal).ent : (s->primary || s->back || s->dd < 0) ? NULL : NULL;
    if (!pal && s->bpp == 8 && s->dd >= 0) {               /* off-screen 8-bit: use the primary's palette */
        int i;
        for (i = 0; i < g_onum; i++) if (DXO(i).type == OB_SURF && DXO(i).primary && DXO(i).pal >= 0) { pal = DXO(DXO(i).pal).ent; break; }
    }
    memset(b, 0, sizeof(b));
    dc = ccdc->fn(w, b);
    bm = gdi_new(w, GO_BITMAP);
    o = O(w, bm, GO_BITMAP);
    if (!o) return E_FAIL_;
    surf_resize(&o->bmp, s->sw, s->sh);
    free(s->dcorig);
    s->dcorig = (uint32_t *)malloc((size_t)s->sw * (size_t)s->sh * 4u);
    for (y = 0; y < s->sh; y++) for (x = 0; x < s->sw; x++) {
        uint32_t v = get_px(w, s, x, y), c32;
        if (s->bpp == 8) c32 = pal ? pal[v & 0xFF] : (v & 0xFF) * 0x010101u;
        else if (s->bpp == 16) c32 = ((v >> 11 & 31) << 19) | ((v >> 5 & 63) << 10) | ((v & 31) << 3);
        else c32 = v & 0xFFFFFF;
        o->bmp.pix[(size_t)y * (size_t)s->sw + (size_t)x] = c32;
        if (s->dcorig) s->dcorig[(size_t)y * (size_t)s->sw + (size_t)x] = c32;
    }
    b[0] = dc; b[1] = bm; sel->fn(w, b);
    s->dc = dc; s->dcbm = bm;
    WR32(a[1], dc);
    return DD_OK;
}
static uint8_t nearest(const uint32_t *pal, uint32_t c)
{
    int i, best = 0;
    uint32_t bd = 0xFFFFFFFFu;
    for (i = 0; i < 256; i++) {
        int dr = (int)((pal[i] >> 16) & 255) - (int)((c >> 16) & 255), dg = (int)((pal[i] >> 8) & 255) - (int)((c >> 8) & 255), db = (int)(pal[i] & 255) - (int)(c & 255);
        uint32_t d = (uint32_t)(dr * dr * 3 + dg * dg * 4 + db * db * 2);
        if (d < bd) { bd = d; best = i; if (!d) break; }
    }
    return (uint8_t)best;
}
FN(s_ReleaseDC) {                        /* write back the pixels GDI changed */
    dxobj *s = sf(w, a[0]);
    qobj *o;
    const uint32_t *pal = NULL;
    int x, y;
    if (!s || !s->dc) return DDERR_INVALIDPARAMS;
    o = O(w, s->dcbm, GO_BITMAP);
    if (s->pal >= 0) pal = DXO(s->pal).ent;
    else { int i; for (i = 0; i < g_onum; i++) if (DXO(i).type == OB_SURF && DXO(i).primary && DXO(i).pal >= 0) { pal = DXO(DXO(i).pal).ent; break; } }
    if (o && o->bmp.pix && s->dcorig) {
        uint32_t lastc = 0xFFFFFFFFu; uint8_t lasti = 0;
        for (y = 0; y < s->sh; y++) for (x = 0; x < s->sw; x++) {
            uint32_t c32 = o->bmp.pix[(size_t)y * (size_t)s->sw + (size_t)x];
            if (c32 == s->dcorig[(size_t)y * (size_t)s->sw + (size_t)x]) continue;
            if (s->bpp == 8) { if (c32 != lastc) { lastc = c32; lasti = pal ? nearest(pal, c32) : (uint8_t)(c32 & 255); } put_px(w, s, x, y, lasti); }
            else if (s->bpp == 16) put_px(w, s, x, y, ((c32 >> 19 & 31) << 11) | ((c32 >> 10 & 63) << 5) | (c32 >> 3 & 31));
            else put_px(w, s, x, y, c32);
        }
    }
    { const qhle *ddc = qw_find_hle("gdi32", "DeleteDC"), *dob = qw_find_hle("gdi32", "DeleteObject"); uint32_t b[16]; memset(b, 0, sizeof(b));
      b[0] = s->dc; if (ddc) ddc->fn(w, b); b[0] = s->dcbm; if (dob) dob->fn(w, b); }
    s->dc = 0; s->dcbm = 0;
    free(s->dcorig); s->dcorig = NULL;
    after_draw(w, s);
    return DD_OK;
}
/* IDirectDrawSurface3::SetSurfaceDesc (this, desc, flags): the surface now uses the
 * program's memory (lpSurface) with the given size/pitch/pixel format */
FN(s_SetSurfaceDesc) {
    dxobj *s = sf(w, a[0]);
    uint32_t d = a[1], fl;
    if (!s || !d) return DDERR_INVALIDPARAMS;
    fl = RD32(d + 4);
    if (!(fl & 0x800) || !RD32(d + 36)) return DDERR_INVALIDPARAMS;
    if (s->rtg) fb_detach(w, 1);
    if (!s->ownmem) s->ownmem = s->mem;
    s->mem = RD32(d + 36);
    if (fl & 4) s->sw = (int)RD32(d + 12);
    if (fl & 2) s->sh = (int)RD32(d + 8);
    if (fl & 0x1000) { int b = (int)RD32(d + 84); if (b == 8 || b == 16 || b == 32) s->bpp = b; }
    s->pitch = (fl & 8) ? (int)RD32(d + 16) : ((s->sw * s->bpp / 8) + 3) & ~3;
    return DD_OK;
}
FN(s_GetDDInterface) { dxobj *s = sf(w, a[0]); if (!s || s->dd < 0) return DDERR_INVALIDPARAMS; addref(&DXO(s->dd)); WR32(a[1], DXO(s->dd).guest); return DD_OK; }

/* ------------------------------------------------------------------ palettes, clippers */
FN(p_QueryInterface) { UNUSED; WR32(a[2], 0); return E_NOINTERFACE; }
FN(p_AddRef) { return addref(ob(w, a[0], OB_PAL)); }
FN(p_Release) { dxobj *p = ob(w, a[0], OB_PAL); if (!p) return 0; if (--p->refs > 0) return (uint32_t)p->refs; obj_free(w, p); return 0; }
FN(p_GetCaps) { UNUSED; WR32(a[1], 0x4); return DD_OK; }
FN(p_GetEntries) {                       /* (this, flags, start, count, entries) */
    dxobj *p = ob(w, a[0], OB_PAL);
    uint32_t i;
    if (!p) return DDERR_INVALIDPARAMS;
    for (i = 0; i < a[3] && a[2] + i < 256; i++) { uint32_t c = p->ent[a[2] + i]; WR32(a[4] + i * 4, ((c >> 16) & 255) | (c & 0xFF00) | ((c & 255) << 16)); }
    return DD_OK;
}
FN(p_SetEntries) {
    dxobj *p = ob(w, a[0], OB_PAL);
    uint32_t i;
    int k;
    if (!p) return DDERR_INVALIDPARAMS;
    for (i = 0; i < a[3] && a[2] + i < 256; i++) { uint32_t e = RD32(a[4] + i * 4); p->ent[a[2] + i] = ((e & 0xFF) << 16) | (e & 0xFF00) | ((e >> 16) & 0xFF); }
    for (k = 0; k < g_onum; k++) if (DXO(k).type == OB_SURF && DXO(k).primary && DXO(k).pal == idx_of(p)) present(w, &DXO(k));   /* palette animation */
    return DD_OK;
}
FN(c_AddRef) { return addref(ob(w, a[0], OB_CLIP)); }
FN(c_Release) { dxobj *c = ob(w, a[0], OB_CLIP); if (!c) return 0; if (--c->refs > 0) return (uint32_t)c->refs; obj_free(w, c); return 0; }
FN(c_SetHWnd) { dxobj *c = ob(w, a[0], OB_CLIP); if (c) c->hwnd = a[2]; return DD_OK; }
FN(c_GetHWnd) { dxobj *c = ob(w, a[0], OB_CLIP); WR32(a[1], c ? c->hwnd : 0); return DD_OK; }

/* ------------------------------------------------------------------ entry points */
FN(x_DirectDrawCreate) {                 /* (guid, pp, outer) */
    int i = obj_new(w, OB_DD, VT_DD);
    if (i < 0) return E_FAIL_;
    WR32(a[1], DXO(i).guest);
    if (w->verbose) qw_log(w, "DirectDrawCreate -> %08x", DXO(i).guest);
    return DD_OK;
}
/* The driver strings of DirectDrawEnumerate(Ex): on Windows they lie in ddraw.dll's data, with
   room behind them, and programs write there. The Rogue Squadron launcher appends " (D3D)" to the
   description; in a block of exactly its size that overwrote the next object (an IDirectDraw2).
   So: one block per string, 260 bytes each (a path's worth), kept for the program's lifetime. */
static void dd_enum_strs(qwin *w, uint32_t *d, uint32_t *n, int wide)
{
    static uint32_t bd[2], bn[2];
    static const char desc[] = "Primary Display Driver", name[] = "display";
    uint32_t i, u = wide ? 2u : 1u;
    if (!bd[wide]) { bd[wide] = qw_alloc(w, 260 * u); bn[wide] = qw_alloc(w, 260 * u); }
    for (i = 0; i < 260 * u; i += 4) { WR32(bd[wide] + i, 0); WR32(bn[wide] + i, 0); }
    for (i = 0; i < sizeof(desc); i++) { if (wide) x86_wr16(C, bd[wide] + 2 * i, (uint8_t)desc[i]); else x86_wr8(C, bd[wide] + i, (uint8_t)desc[i]); }
    for (i = 0; i < sizeof(name); i++) { if (wide) x86_wr16(C, bn[wide] + 2 * i, (uint8_t)name[i]); else x86_wr8(C, bn[wide] + i, (uint8_t)name[i]); }
    *d = bd[wide]; *n = bn[wide];
}
FN(x_DirectDrawEnumerateA) {             /* (callback(guid, desc, name, ctx), ctx) */
    uint32_t d, n;
    dd_enum_strs(w, &d, &n, 0);
    qw_call(w, a[0], 4, 0, d, n, a[1]);
    return DD_OK;
}
FN(x_DirectDrawEnumerateW) {             /* the same with UTF-16 strings */
    uint32_t d, n;
    dd_enum_strs(w, &d, &n, 1);
    qw_call(w, a[0], 4, 0, d, n, a[1]);
    return DD_OK;
}

/* ================================================================== DirectSound */
static uint64_t now_ms(qwin *w) { return w->be->now(w); }
static int ds_host(qwin *w, dxobj *b, uint32_t op, uint32_t arg);
static uint32_t ds_host_pos(qwin *w, dxobj *b, int *playing);
#define DOOR_SVC_SOUND 1u
/* The Mac mixes behind the door; on the 68100EC64 board sound_ec64.c mixes the same voices. */
#define SND_ON(w) ((w)->cpu.door || qw_ec64_sound_ok())
static int snd_call(qwin *w, uint32_t *q) { return w->cpu.door ? x86_door_call(&w->cpu, q) : qw_ec64_sound(w, q); }
enum { DS_START = 1, DS_STOP, DS_SET, DS_POS, DS_FREE };
static uint32_t play_pos(qwin *w, dxobj *b)
{
    uint64_t el;
    uint32_t adv;
    if (SND_ON(w) && !b->primbuf) { int on = 0; uint32_t p = ds_host_pos(w, b, &on); b->playing = on; return p; }
    if (!b->playing || !b->size) return b->pos0;
    el = now_ms(w) - b->t0;
    adv = (uint32_t)(el * (uint64_t)(b->bps ? b->bps : 22050) / 1000u);
    if (b->looping) return (b->pos0 + adv) % b->size;
    if (b->pos0 + adv >= b->size) { b->playing = 0; b->pos0 = 0; return 0; }
    return b->pos0 + adv;
}
/* With the ARMithlon door the host mixes: buffers stay in x86 memory and only state
 * changes come through here. Without it, the silent clock model above remains. */
static int ds_host(qwin *w, dxobj *b, uint32_t op, uint32_t arg)
{
    static uint32_t q[16];
    if (!SND_ON(w) || b->primbuf) return 0;   /* the primary buffer is the mix itself, not a voice */
    q[0] = DOOR_SVC_SOUND; q[3] = op; q[4] = (uint32_t)idx_of(b); q[5] = b->mem; q[6] = b->size;
    q[7] = b->freq ? b->freq : b->rate; q[8] = b->chans; q[9] = b->bits;
    q[10] = (uint32_t)b->vol; q[11] = (uint32_t)b->pan; q[12] = (uint32_t)b->looping; q[13] = arg; q[14] = 0;
    if (!snd_call(w, q)) return 0;
    return 1;
}
static uint32_t ds_host_pos(qwin *w, dxobj *b, int *playing)
{
    static uint32_t q[16];
    q[0] = DOOR_SVC_SOUND; q[3] = DS_POS; q[4] = (uint32_t)idx_of(b); q[14] = 0; q[15] = 0;
    if (!snd_call(w, q)) { *playing = 0; return 0; }
    *playing = (int)q[15];
    return q[14];
}
/* A host mixer voice outside the DirectSound objects, for waveOut. False without the door. */
int qw_ds_voice(qwin *w, uint32_t op, uint32_t voice, uint32_t mem, uint32_t size, uint32_t rate, uint32_t ch, uint32_t bits, int loop, uint32_t arg, uint32_t *pos, int *playing)
{
    static uint32_t q[16];
    if (!SND_ON(w)) return 0;
    q[0] = DOOR_SVC_SOUND; q[3] = op; q[4] = voice; q[5] = mem; q[6] = size;
    q[7] = rate; q[8] = ch; q[9] = bits; q[10] = 0; q[11] = 0; q[12] = (uint32_t)loop; q[13] = arg; q[14] = 0; q[15] = 0;
    if (!snd_call(w, q)) return 0;
    if (pos) *pos = q[14];
    if (playing) *playing = (int)q[15];
    return 1;
}
FN(ds_QueryInterface) { UNUSED; WR32(a[2], 0); return E_NOINTERFACE; }
FN(ds_AddRef) { return addref(ob(w, a[0], OB_DS)); }
FN(ds_Release) { dxobj *o = ob(w, a[0], OB_DS); if (!o) return 0; if (--o->refs > 0) return (uint32_t)o->refs; obj_free(w, o); return 0; }
FN(ds_CreateSoundBuffer) {               /* (this, desc, pp, outer) */
    uint32_t d = a[1], fmt, fl;
    int i = obj_new(w, OB_DSB, VT_DSB);
    dxobj *b;
    if (i < 0 || !d) return DDERR_INVALIDPARAMS;
    b = &DXO(i);
    fl = RD32(d + 4);
    b->size = RD32(d + 8);
    fmt = RD32(d + 16);
    b->primbuf = (fl & 1) != 0;
    if (fmt) { b->chans = x86_rd16(C, fmt + 2); b->rate = RD32(fmt + 4); b->bps = RD32(fmt + 8); b->align = x86_rd16(C, fmt + 12); b->bits = x86_rd16(C, fmt + 14); }
    else { b->chans = 2; b->rate = 22050; b->bps = 88200; b->align = 4; b->bits = 16; }
    if (b->primbuf && !b->size) b->size = 8192;
    if (b->size > (8u << 20)) { obj_free(w, b); return DDERR_INVALIDPARAMS; }
    b->mem = qw_alloc(w, b->size + 16);
    b->freq = b->rate;
    WR32(a[2], b->guest);
    if (w->verbose) qw_log(w, "DirectSound: buffer %u bytes %u Hz%s", b->size, b->rate, b->primbuf ? " primary" : "");
    return DD_OK;
}
FN(ds_GetCaps) { uint32_t sz = RD32(a[1]), k; UNUSED; for (k = 4; k < sz && k < 200; k += 4) WR32(a[1] + k, 0); WR32(a[1] + 4, 0x0F1Fu);   /* mono, stereo, 8 and 16 bit on both buffer kinds, any rate */
    WR32(a[1] + 8, 100u); WR32(a[1] + 12, 100000u); WR32(a[1] + 16, 1u);   /* secondary rates, one primary buffer */
    return DD_OK; }
FN(ds_DuplicateSoundBuffer) {
    dxobj *s = ob(w, a[1], OB_DSB);
    int i;
    if (!s) return DDERR_INVALIDPARAMS;
    i = obj_new(w, OB_DSB, VT_DSB);
    if (i < 0) return E_FAIL_;
    { uint32_t g = DXO(i).guest; DXO(i) = *s; DXO(i).guest = g; DXO(i).refs = 1; DXO(i).playing = 0; DXO(i).mem = qw_alloc(w, s->size + 16); }
    { uint8_t tmp[4096]; uint32_t off; for (off = 0; off < s->size; off += sizeof(tmp)) { uint32_t n = s->size - off < sizeof(tmp) ? s->size - off : (uint32_t)sizeof(tmp); x86_read_mem(C, s->mem + off, tmp, n); x86_write_mem(C, DXO(i).mem + off, tmp, n); } }
    WR32(a[2], DXO(i).guest);
    return DD_OK;
}
FN(ds_GetSpeakerConfig) { UNUSED; WR32(a[1], 4); return DD_OK; }
/* IDirectSound3DBuffer: a second vtable on the buffer. It accepts everything and the buffer
   plays as it is, without positioning: SimCity 3000 asks for it and does not check the answer. */
FN(b_QueryInterface) {
    dxobj *o = ob(w, a[0], OB_DSB);
    if (o && (guid_is(w, a[1], 0x279AFA86u) || (o->primbuf && guid_is(w, a[1], 0x279AFA84u)))) {   /* 3D buffer; listener on the primary */
        uint32_t g = qw_alloc(w, 8);
        WR32(g, g_vt[guid_is(w, a[1], 0x279AFA84u) ? VT_L3D : VT_B3D]); WR32(g + 4, (uint32_t)idx_of(o));
        o->refs++;
        WR32(a[2], g);
        return DD_OK;
    }
    if (o && !o->primbuf && guid_is(w, a[1], 0xB0210783u)) {      /* IDirectSoundNotify (Tomb Raider IV's streams) */
        uint32_t g = qw_alloc(w, 8);
        WR32(g, g_vt[VT_DSN]); WR32(g + 4, (uint32_t)idx_of(o));
        o->refs++;
        WR32(a[2], g);
        return DD_OK;
    }
    if (o && (guid_is(w, a[1], 0x6825A449u) || guid_is(w, a[1], 0x279AFA85u))) {   /* IDirectSoundBuffer8 / itself */
        o->refs++; WR32(a[2], a[0]); return DD_OK;
    }
    WR32(a[2], 0);
    return E_NOINTERFACE;
}
/* DirectSound 8 extras: no effects, resources always there, the driver counts as certified */
FN(b_SetFX) { UNUSED; if (a[1] && a[3]) { uint32_t i; for (i = 0; i < a[1]; i++) WR32(a[3] + 4 * i, 0); } return a[1] ? 0x80004001u : DD_OK; }
FN(b_AcquireResources) { UNUSED; if (a[2] && a[3]) { uint32_t i; for (i = 0; i < a[2]; i++) WR32(a[3] + 4 * i, 0); } return DD_OK; }
FN(b_GetObjectInPath) { UNUSED; if (a[4]) WR32(a[4], 0); return 0x80004001u; }
FN(ds_VerifyCertification) { UNUSED; if (a[1]) WR32(a[1], 0); return DD_OK; }
FN(b3d_Get) { UNUSED; WR32(a[1], 0); return DD_OK; }
/* IDirectSoundNotify::SetNotificationPositions(this, n, DSBPOSITIONNOTIFY *): offsets and events */
FN(n_SetNotificationPositions) {
    dxobj *b = ob(w, a[0], OB_DSB);
    uint32_t i;
    if (!b || (a[1] && !a[2])) return DDERR_INVALIDPARAMS;
    b->nn = a[1] > 16 ? 16 : a[1];
    if (b->nn) watch_add(idx_of(b));
    for (i = 0; i < b->nn; i++) { b->noff[i] = RD32(a[2] + 8 * i); b->nev[i] = RD32(a[2] + 8 * i + 4); b->npend[i] = 0; }
    b->nlast = play_pos(w, b); b->nplay = b->playing;
    return DD_OK;
}
/* compat.c's waits: an event of a notification position is signalled once the play cursor has
   passed its offset (DSBPN_OFFSETSTOP: once the buffer stopped) */
int qw_ds_notify_pending(qwin *w, uint32_t h)
{
    uint32_t i;
    if (!h) return 0;
    for (int j = 0; j < g_nwatch; j++) {
        dxobj *b = &DXO(g_watch[j]);
        uint32_t cur;
        if (b->type != OB_DSB || !b->nn) continue;
        for (i = 0; i < b->nn && b->nev[i] != h; i++) ;
        if (i == b->nn) continue;
        cur = play_pos(w, b);
        for (i = 0; i < b->nn; i++) {
            uint32_t o = b->noff[i];
            if (o == 0xFFFFFFFFu) { if (b->nplay && !b->playing) b->npend[i] = 1; continue; }
            if (!b->playing) continue;
            if (cur >= b->nlast ? (o >= b->nlast && o < cur) : (o >= b->nlast || o < cur)) b->npend[i] = 1;
        }
        b->nlast = cur; b->nplay = b->playing;
        for (i = 0; i < b->nn; i++) if (b->nev[i] == h && b->npend[i]) { b->npend[i] = 0; return 1; }
    }
    return 0;
}
FN(b_AddRef) { return addref(ob(w, a[0], OB_DSB)); }
FN(b_Release) { dxobj *o = ob(w, a[0], OB_DSB); if (!o) return 0; if (--o->refs > 0) return (uint32_t)o->refs; ds_host(w, o, DS_FREE, 0); obj_free(w, o); return 0; }
FN(b_GetCaps) { dxobj *b = ob(w, a[0], OB_DSB); if (!b) return DDERR_INVALIDPARAMS; WR32(a[1] + 4, b->primbuf ? 1u : 0x20u); WR32(a[1] + 8, b->size); WR32(a[1] + 12, 0); WR32(a[1] + 16, 0); return DD_OK; }
FN(b_GetCurrentPosition) { dxobj *b = ob(w, a[0], OB_DSB); uint32_t p; if (!b) return DDERR_INVALIDPARAMS; p = play_pos(w, b); if (a[1]) WR32(a[1], p); if (a[2]) WR32(a[2], b->size ? (p + b->align * 64) % b->size : 0); return DD_OK; }
FN(b_GetFormat) {
    dxobj *b = ob(w, a[0], OB_DSB);
    if (!b) return DDERR_INVALIDPARAMS;
    if (a[3]) WR32(a[3], 18);
    if (a[1] && a[2] >= 16) {
        x86_wr16(C, a[1], 1); x86_wr16(C, a[1] + 2, (uint16_t)b->chans);
        WR32(a[1] + 4, b->rate); WR32(a[1] + 8, b->bps); x86_wr16(C, a[1] + 12, (uint16_t)b->align); x86_wr16(C, a[1] + 14, (uint16_t)b->bits);
    }
    return DD_OK;
}
FN(b_GetVolume) { dxobj *b = ob(w, a[0], OB_DSB); WR32(a[1], b ? (uint32_t)b->vol : 0); return DD_OK; }
FN(b_GetPan) { dxobj *b = ob(w, a[0], OB_DSB); WR32(a[1], b ? (uint32_t)b->pan : 0); return DD_OK; }
FN(b_GetFrequency) { dxobj *b = ob(w, a[0], OB_DSB); WR32(a[1], b ? b->freq : 22050); return DD_OK; }
FN(b_GetStatus) { dxobj *b = ob(w, a[0], OB_DSB); uint32_t st = 0; if (b) { play_pos(w, b); if (b->playing) st = 1 | (b->looping ? 4u : 0u); } WR32(a[1], st); return DD_OK; }
FN(b_Lock) {                             /* (this, off, bytes, p1, n1, p2, n2, flags) */
    dxobj *b = ob(w, a[0], OB_DSB);
    uint32_t off = a[1], n = a[2];
    if (!b || !b->size) return DDERR_INVALIDPARAMS;
    if (a[7] & 1) off = (play_pos(w, b) + b->align * 64) % b->size;    /* FROMWRITECURSOR */
    if (a[7] & 2) { off = 0; n = b->size; }                            /* ENTIREBUFFER */
    off %= b->size;
    if (n > b->size) n = b->size;
    if (off + n <= b->size) {
        WR32(a[3], b->mem + off); WR32(a[4], n);
        if (a[5]) WR32(a[5], 0);
        if (a[6]) WR32(a[6], 0);
    } else {
        WR32(a[3], b->mem + off); WR32(a[4], b->size - off);
        if (a[5]) WR32(a[5], b->mem);
        if (a[6]) WR32(a[6], n - (b->size - off));
    }
    return DD_OK;
}
FN(b_Play) { dxobj *b = ob(w, a[0], OB_DSB); if (!b) return DDERR_INVALIDPARAMS; if (!b->playing) { b->t0 = now_ms(w); b->playing = 1; } b->looping = (a[3] & 1) != 0; ds_host(w, b, DS_START, 0); return DD_OK; }
FN(b_SetCurrentPosition) { dxobj *b = ob(w, a[0], OB_DSB); if (!b) return DDERR_INVALIDPARAMS; b->pos0 = b->size ? a[1] % b->size : 0; b->t0 = now_ms(w); ds_host(w, b, DS_SET, b->pos0 + 1u); return DD_OK; }
FN(b_SetFormat) { dxobj *b = ob(w, a[0], OB_DSB); if (b && a[1]) { b->chans = x86_rd16(C, a[1] + 2); b->rate = RD32(a[1] + 4); b->bps = RD32(a[1] + 8); b->align = x86_rd16(C, a[1] + 12); b->bits = x86_rd16(C, a[1] + 14); } return DD_OK; }
FN(b_SetVolume) { dxobj *b = ob(w, a[0], OB_DSB); if (b) { b->vol = (int32_t)a[1]; ds_host(w, b, DS_SET, 0); } return DD_OK; }
FN(b_SetPan) { dxobj *b = ob(w, a[0], OB_DSB); if (b) { b->pan = (int32_t)a[1]; ds_host(w, b, DS_SET, 0); } return DD_OK; }
FN(b_SetFrequency) { dxobj *b = ob(w, a[0], OB_DSB); if (b && a[1]) { b->freq = a[1]; ds_host(w, b, DS_SET, 0); } return DD_OK; }
FN(b_Stop) { dxobj *b = ob(w, a[0], OB_DSB); if (b) { b->pos0 = play_pos(w, b); b->playing = 0; ds_host(w, b, DS_STOP, 0); } return DD_OK; }
FN(b_Unlock) { UNUSED; return DD_OK; }
FN(x_DirectSoundCreate) {                /* (guid, pp, outer) */
    int i = obj_new(w, OB_DS, VT_DS);
    if (i < 0) return E_FAIL_;
    WR32(a[1], DXO(i).guest);
    return DD_OK;
}
/* As on Windows: the "Primary Sound Driver" (no GUID), then the device itself with its GUID. BASS
   counts only the devices with a GUID (Jets'n'Guns 2: "Sound system failed (23)" without one). */
/* No capture device: nothing to enumerate, and creating one fails with DSERR_NODRIVER
   (FMOD 3 binds both in its DllMain). */
FN(x_DirectSoundCaptureEnumerate) { UNUSED; return DD_OK; }
FN(x_DirectSoundCaptureCreate) { UNUSED; if (a[1]) WR32(a[1], 0); return 0x88780078u; }
FN(x_DirectSoundEnumerateA) {            /* (callback(guid, desc, module, ctx), ctx) */
    static const char primary[] = "Primary Sound Driver", desc[] = "QRX DirectSound", module[] = "qrxsnd.drv";
    uint32_t d = qw_alloc(w, 128), g = d + 96, i;
    for (i = 0; i < sizeof(primary); i++) x86_wr8(C, d + i, (uint8_t)primary[i]);
    for (i = 0; i < sizeof(desc); i++) x86_wr8(C, d + 32 + i, (uint8_t)desc[i]);
    for (i = 0; i < sizeof(module); i++) x86_wr8(C, d + 64 + i, (uint8_t)module[i]);
    WR32(g, 0x51525831u); WR32(g + 4, 0x534Eu); WR32(g + 8, 0x44D5A0u); WR32(g + 12, 0x01000000u);   /* a fixed device GUID */
    if (qw_call(w, a[0], 4, 0, d, d + sizeof(primary) - 1, a[1]))
        qw_call(w, a[0], 4, g, d + 32, d + 64, a[1]);
    qw_free(w, d);
    return DD_OK;
}
/* GetDeviceID(src, dst): the DSDEVID_Default* aliases map to our device. Creative's OpenAL wrapper
   (wrap_oal.dll, used by GameMaker's Caster extension) looks up the default playback device this
   way and reports "no sound device" when it cannot. */
FN(x_DirectSoundGetDeviceID) {
    uint32_t d0, i;
    if (!a[1]) return 0x80070057u;
    d0 = a[0] ? RD32(a[0]) : 0xDEF00000u;
    if (a[0] && (d0 & 0xFFFFFFFCu) != 0xDEF00000u) {         /* a real GUID: itself */
        for (i = 0; i < 16; i++) x86_wr8(C, a[1] + i, x86_rd8(C, a[0] + i));
        return DD_OK;
    }
    if (d0 & 1u) return 0x88780078u;                           /* default capture: DSERR_NODRIVER */
    WR32(a[1], 0x51525831u); WR32(a[1] + 4, 0x534Eu); WR32(a[1] + 8, 0x44D5A0u); WR32(a[1] + 12, 0x01000000u);
    return DD_OK;
}
FN(x_DirectSoundEnumerateW) {            /* like ...A, but desc/module are wide (dxdiag uses this) */
    static const char primary[] = "Primary Sound Driver", desc[] = "QRX DirectSound", module[] = "qrxsnd.drv";
    uint32_t d = qw_alloc(w, 256), g = d + 192, i;
    for (i = 0; i < sizeof(primary); i++) x86_wr16(C, d + i * 2u, (uint16_t)(uint8_t)primary[i]);
    for (i = 0; i < sizeof(desc); i++) x86_wr16(C, d + 64 + i * 2u, (uint16_t)(uint8_t)desc[i]);
    for (i = 0; i < sizeof(module); i++) x86_wr16(C, d + 128 + i * 2u, (uint16_t)(uint8_t)module[i]);
    WR32(g, 0x51525831u); WR32(g + 4, 0x534Eu); WR32(g + 8, 0x44D5A0u); WR32(g + 12, 0x01000000u);   /* a fixed device GUID */
    if (qw_call(w, a[0], 4, 0, d, d + 128, a[1]))               /* primary: NULL guid, module "" */
        qw_call(w, a[0], 4, g, d + 64, d + 128, a[1]);
    qw_free(w, d);
    return DD_OK;
}

/* ================================================================== DirectInput */
/* Windows virtual-key -> DirectInput scan code (DIK_*) */
static uint8_t vk2dik(int vk)
{
    static const uint8_t letters[26] = { 0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26, 0x32, 0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C };
    if (vk >= 'A' && vk <= 'Z') return letters[vk - 'A'];
    if (vk >= '1' && vk <= '9') return (uint8_t)(2 + vk - '1');
    if (vk == '0') return 0x0B;
    if (vk >= 0x70 && vk <= 0x79) return (uint8_t)(0x3B + vk - 0x70);   /* F1..F10 */
    switch (vk) {
    case 0x1B: return 0x01; case 0x0D: return 0x1C; case 0x20: return 0x39; case 0x09: return 0x0F; case 0x08: return 0x0E;
    case 0x10: case 0xA0: return 0x2A; case 0xA1: return 0x36; case 0x11: case 0xA2: return 0x1D; case 0xA3: return 0x9D;
    case 0x12: case 0xA4: return 0x38; case 0xA5: return 0xB8; case 0x26: return 0xC8; case 0x28: return 0xD0; case 0x25: return 0xCB; case 0x27: return 0xCD;
    case 0x2D: return 0xD2; case 0x2E: return 0xD3; case 0x24: return 0xC7; case 0x23: return 0xCF; case 0x21: return 0xC9; case 0x22: return 0xD1;
    case 0x7A: return 0x57; case 0x7B: return 0x58; case 0x13: return 0xC5;
    case 0xBD: return 0x0C; case 0xBB: return 0x0D; case 0xDB: return 0x1A; case 0xDD: return 0x1B; case 0xBA: return 0x27; case 0xDE: return 0x28;
    case 0xC0: return 0x29; case 0xDC: return 0x2B; case 0xBC: return 0x33; case 0xBE: return 0x34; case 0xBF: return 0x35;
    case 0x6A: return 0x37; case 0x6B: return 0x4E; case 0x6D: return 0x4A; case 0x6E: return 0x53; case 0x6F: return 0xB5;
    default:
        if (vk >= 0x60 && vk <= 0x69) {                                   /* keypad 0..9 */
            static const uint8_t pad[10] = { 0x52, 0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47, 0x48, 0x49 };
            return pad[vk - 0x60];
        }
        return 0;
    }
}
/* The Amiga backend and scripts name Shift, Ctrl and Alt without a side (VK_SHIFT, VK_CONTROL,
 * VK_MENU): DirectInput sees both keys, so a game bound to the right one still gets it (Tomb
 * Raider IV's setup puts jump on right Alt, DIK_RMENU). */
static uint8_t vk2dik_other(int vk)
{
    switch (vk) { case 0x10: return 0x36; case 0x11: return 0x9D; case 0x12: return 0xB8; default: return 0; }
}
/* Every key change, in order, as DirectInput's buffer holds them: comparing states between two
 * polls loses a key pressed and let go in between (a shot, a tap on the arrows). */
#define KQ_SIZE 256u
static struct { uint8_t dik, state; uint32_t time; } g_kq[KQ_SIZE];
static uint32_t g_kq_write;
static uint64_t now_ms(qwin *w);
void qw_dinput_key(qwin *w, int vk, int down)
{
    uint8_t d = vk2dik(vk), d2 = vk2dik_other(vk);
    uint32_t i = g_kq_write % KQ_SIZE;
    if (!d) return;
    g_kq[i].dik = d; g_kq[i].state = down ? 0x80 : 0; g_kq[i].time = (uint32_t)now_ms(w);
    g_kq_write++;
    if (d2) {
        i = g_kq_write % KQ_SIZE;
        g_kq[i].dik = d2; g_kq[i].state = down ? 0x80 : 0; g_kq[i].time = (uint32_t)now_ms(w);
        g_kq_write++;
    }
}
/* Mouse buttons the same way: a click (down and up) between two reads is still two events,
 * and GetDeviceState shows a button pressed since the last read as held (Gish's menu). */
static struct { uint8_t b, state; uint32_t time; } g_mq[KQ_SIZE];
static uint32_t g_mq_write;
static void mq_latch(int b);
void qw_dinput_mbutton(qwin *w, int b, int down)
{
    uint32_t i = g_mq_write % KQ_SIZE;
    if (b < 0 || b > 2) return;
    g_mq[i].b = (uint8_t)b; g_mq[i].state = down ? 0x80 : 0; g_mq[i].time = (uint32_t)now_ms(w);
    g_mq_write++;
    if (down) mq_latch(b);
}
static void kbd_state(qwin *w, uint8_t *k)
{
    int vk;
    memset(k, 0, 256);
    for (vk = 1; vk < 256; vk++) if (w->keystate[vk] & 0x80) { uint8_t d = vk2dik(vk), d2 = vk2dik_other(vk); if (d) k[d] = 0x80; if (d2) k[d2] = 0x80; }
}
/* IDirectInputA's vtable already has FindDevice and CreateDeviceEx: it answers for IDirectInput2
 * and 7 as well (Tomb Raider IV asks for IDirectInput2A) */
FN(di_QueryInterface) {
    uint32_t d1 = a[1] ? RD32(a[1]) : 0;
    dxobj *d = ob(w, a[0], OB_DI);
    if (a[2] && d && RD32(a[0]) == g_vt[VT_DI] &&
        (d1 == 0x89521360u || d1 == 0x5944E662u || d1 == 0x9A4CB684u ||
         (d1 == 0 && RD32(a[1] + 4) == 0 && RD32(a[1] + 8) == 0xC0u))) { addref(d); WR32(a[2], a[0]); return DD_OK; }
    if (a[2]) WR32(a[2], 0);
    return E_NOINTERFACE;
}
/* IDirectInputDevice2A extends IDirectInputDeviceA: the same object with the longer vtable */
FN(dv_QueryInterface) {
    dxobj *d = ob(w, a[0], OB_DID);
    uint32_t d1 = a[1] ? RD32(a[1]) : 0;
    if (d && (d1 == 0x5944E680u || d1 == 0x5944E682u || d1 == 0x57D7C6BCu || d1 == 0x54D41080u)) { addref(d); WR32(a[2], a[0]); return DD_OK; }   /* also Device7A, Device8A */
    WR32(a[2], 0);
    return E_NOINTERFACE;
}
/* (this, guid-or-MAKEDIPROPERTY, DIPROPHEADER *): the gamepad keeps DIPROP_RANGE (4) to centre its axes */
FN(dv_SetProperty) {
    dxobj *d = ob(w, a[0], OB_DID);
    if (d && d->kind == 3 && a[1] == 4u && a[2] && RD32(a[2] + 8) == 0 && RD32(a[2] + 12) == 0) {   /* DIPH_DEVICE: every axis */
        d->jmin = (int32_t)RD32(a[2] + 16); d->jmax = (int32_t)RD32(a[2] + 20);
    } else if (d && d->kind == 3 && a[1] == 4u && a[2]) {
        d->jmin = (int32_t)RD32(a[2] + 16); d->jmax = (int32_t)RD32(a[2] + 20);
    }
    return DD_OK;
}
FN(dv_SetEventNotification) { dxobj *d = ob(w, a[0], OB_DID); if (d) { d->event = a[1]; if (a[1]) watch_add(idx_of(d)); } return DD_OK; }
static int dev_pending(qwin *w, dxobj *d);
static void mq_latch(int b) { int k; for (k = 0; k < g_onum; k++) if (DXO(k).type == OB_DID && DXO(k).kind == 2) DXO(k).mlatch[b] = 0x80; }
/* compat.c's waits: an event handed to SetEventNotification is signalled while its device has
   input the program has not read (Descent 3 waits on it in a thread, never polls) */
int qw_di_event_pending(qwin *w, uint32_t h)
{
    int k;
    if (!h) return 0;
    for (int j = 0; j < g_nwatch; j++) { k = g_watch[j]; if (DXO(k).type == OB_DID && DXO(k).event == h && dev_pending(w, &DXO(k))) return 1; }
    return 0;
}
static int dev_pending(qwin *w, dxobj *d)
{
    if (d->kind == 1) return d->kq_read != g_kq_write;
    if (d->kind == 3) return 0;
    if (d->mq_read != g_mq_write) return 1;
    return w->mouse_x != d->lastx || w->mouse_y != d->lasty ||
           (w->keystate[1] & 0x80) != d->prevbtn[0] || (w->keystate[2] & 0x80) != d->prevbtn[1] || (w->keystate[4] & 0x80) != d->prevbtn[2];
}
/* MsgWaitForMultipleObjects: index of the first handle that belongs to a DirectInput
 * device with new data, -1 if none */
int qw_dinput_ready(qwin *w, uint32_t handles, uint32_t n)
{
    uint32_t i;
    int k;
    for (i = 0; i < n && i < 64; i++) {
        uint32_t h = RD32(handles + i * 4);
        if (!h) continue;
        for (int j = 0; j < g_nwatch; j++) { k = g_watch[j]; if (DXO(k).type == OB_DID && DXO(k).event == h && dev_pending(w, &DXO(k))) return (int)i; }
    }
    return -1;
}
FN(di_AddRef) { return addref(ob(w, a[0], OB_DI)); }
FN(di_Release) { dxobj *o = ob(w, a[0], OB_DI); if (!o) return 0; if (--o->refs > 0) return (uint32_t)o->refs; obj_free(w, o); return 0; }
FN(di_CreateDevice);
/* IDirectInput7::CreateDeviceEx (this, guid, iid, pp, outer): the device has every method */
FN(di_CreateDeviceEx) { uint32_t b[4]; b[0] = a[0]; b[1] = a[1]; b[2] = a[3]; b[3] = a[4]; return di_CreateDevice(w, b); }
FN(di_CreateDevice) {                    /* (this, guid, pp, outer) */
    uint32_t d1 = a[1] ? RD32(a[1]) : 0;
    int i, kind = d1 == 0x6F1D2B61u ? 1 : d1 == 0x6F1D2B60u ? 2 : d1 == QRX_PAD_GUID1 ? 3 : 0;    /* GUID_SysKeyboard / GUID_SysMouse / the QRX gamepad */
    if (!kind) { if (w->verbose) qw_log(w, "DirectInput: device %08x-... not available", d1); WR32(a[2], 0); return 0x80040154u; }   /* DIERR_DEVICENOTREG */
    i = obj_new(w, OB_DID, VT_DID);
    if (i < 0) return E_FAIL_;
    DXO(i).kind = kind;
    DXO(i).di8 = a[0] && RD32(a[0]) == g_vt[27];   /* VT_DI8 */
    DXO(i).jmin = 0; DXO(i).jmax = 65535;
    DXO(i).lastx = w->mouse_x; DXO(i).lasty = w->mouse_y;
    DXO(i).kq_read = g_kq_write;
    DXO(i).mq_read = g_mq_write;
    if (w->verbose) qw_log(w, "DirectInput: %s device", kind == 1 ? "keyboard" : kind == 2 ? "mouse" : "gamepad");
    WR32(a[2], DXO(i).guest);
    return DD_OK;
}
/* (this, type, callback(DIDEVICEINSTANCEA *, ref), ref, flags): keyboard, mouse and one gamepad.
   Games of the time take joystick 0 for granted once they offer joystick control (the Turok 2 demo
   reads it at "Start Turok"); the QRX gamepad stands still and has no buttons pressed. */
/* Some programs take any gamepad over the keyboard: THPS3 makes the first game controller player 1
   and then reads no keys. They see keyboard and mouse only (QRX_NO_GAMEPAD does so for any program). */
static int di_no_pad(qwin *w)
{
    static const char *const list[] = { "skate3.exe", NULL };
    const char *b = strrchr(w->exe_path, '/'), *b2 = strrchr(w->exe_path, '\\');
    int i;
    if (getenv("QRX_NO_GAMEPAD")) return 1;
    if (b2 > b) b = b2;
    b = b ? b + 1 : w->exe_path;
    for (i = 0; list[i]; i++) if (!strcasecmp(b, list[i])) return 1;
    return 0;
}
static uint32_t di_enum(qwin *w, uint32_t *a, int v8)
{
    static const struct { uint32_t d1; uint32_t type, type8, class8; const char *name; } dev[] = {
        { 0x6F1D2B61u, 0x0403u, 0x0413u, 3, "Keyboard" }, { 0x6F1D2B60u, 0x0202u, 0x0212u, 2, "Mouse" },
        { QRX_PAD_GUID1, 0x0504u, 0x0215u, 4, "QRX Gamepad" } };
    uint32_t want = a[1] & 0xFF, buf = qw_alloc(w, 580), i, k;
    if (!a[2]) return DDERR_INVALIDPARAMS;
    for (i = 0; i < 3; i++) {
        if (i == 2 && di_no_pad(w)) break;             /* keyboard and mouse only */
        if (want && want != (v8 ? dev[i].class8 : dev[i].type & 0xFF)) continue;
        for (k = 0; k < 580; k += 4) WR32(buf + k, 0);
        WR32(buf, 580);
        WR32(buf + 4, dev[i].d1); WR32(buf + 8, 0x11CFD5A0u);                  /* {d1-D5A0-11CF-BFC7-444553540000} */
        WR32(buf + 12, 0x4544C7BFu); WR32(buf + 16, 0x00005453u);
        for (k = 0; k < 16; k += 4) WR32(buf + 20 + k, RD32(buf + 4 + k));   /* guidProduct = guidInstance */
        WR32(buf + 36, v8 ? dev[i].type8 : dev[i].type);
        for (k = 0; dev[i].name[k]; k++) { WR8(buf + 40 + k, (uint8_t)dev[i].name[k]); WR8(buf + 300 + k, (uint8_t)dev[i].name[k]); }
        if (!qw_call(w, a[2], 2, buf, a[3], 0, 0)) break;                     /* DIENUM_STOP */
    }
    qw_free(w, buf);
    return DD_OK;
}
/* (this, DIDEVICEINSTANCEA *): as EnumDevices describes the device; the DirectX 3 form (560 bytes)
   has no force-feedback driver GUID and no usage fields. Rogue Squadron asks every device and sets up
   its keyboard and mouse only when this succeeds. */
FN(dv_GetDeviceInfo) {
    static const uint32_t d1[4] = { 0, 0x6F1D2B61u, 0x6F1D2B60u, QRX_PAD_GUID1 }, ty[4] = { 0, 0x0403u, 0x0202u, 0x0504u }, ty8[4] = { 0, 0x0413u, 0x0212u, 0x0215u };
    static const char *nm[4] = { "", "Keyboard", "Mouse", "QRX Gamepad" };
    dxobj *d = ob(w, a[0], OB_DID);
    uint32_t sz, k;
    if (!d || !a[1] || d->kind < 1 || d->kind > 3) return DDERR_INVALIDPARAMS;
    sz = RD32(a[1]);
    if (sz != 580 && sz != 560) return DDERR_INVALIDPARAMS;
    for (k = 4; k < sz; k += 4) WR32(a[1] + k, 0);
    WR32(a[1] + 4, d1[d->kind]); WR32(a[1] + 8, 0x11CFD5A0u); WR32(a[1] + 12, 0x4544C7BFu); WR32(a[1] + 16, 0x00005453u);
    for (k = 0; k < 16; k += 4) WR32(a[1] + 20 + k, RD32(a[1] + 4 + k));
    WR32(a[1] + 36, d->di8 ? ty8[d->kind] : ty[d->kind]);
    for (k = 0; nm[d->kind][k]; k++) { WR8(a[1] + 40 + k, (uint8_t)nm[d->kind][k]); WR8(a[1] + 300 + k, (uint8_t)nm[d->kind][k]); }
    return DD_OK;
}
FN(di_EnumDevices) { return di_enum(w, a, 0); }
FN(di8_EnumDevices) { return di_enum(w, a, 1); }      /* DI8DEVCLASS_POINTER 2, KEYBOARD 3, GAMECTRL 4 */
FN(di_GetDeviceStatus) { UNUSED; return DD_OK; }
FN(dv_AddRef) { return addref(ob(w, a[0], OB_DID)); }
FN(dv_Release) { dxobj *o = ob(w, a[0], OB_DID); if (!o) return 0; if (--o->refs > 0) return (uint32_t)o->refs; obj_free(w, o); return 0; }
FN(dv_GetCapabilities) { dxobj *d = ob(w, a[0], OB_DID); if (!d) return DDERR_INVALIDPARAMS; WR32(a[1] + 4, 1);
    if (d->kind == 3) { WR32(a[1] + 8, d->di8 ? 0x0215u : 0x0504u); WR32(a[1] + 12, 2); WR32(a[1] + 16, 4); WR32(a[1] + 20, 0); return DD_OK; }
    WR32(a[1] + 8, d->di8 ? (d->kind == 1 ? 0x0413u : 0x0212u) : (d->kind == 1 ? 0x0403u : 0x0202u)); WR32(a[1] + 12, d->kind == 1 ? 0 : 2); WR32(a[1] + 16, d->kind == 1 ? 128u : 2u); WR32(a[1] + 20, 0); return DD_OK; }
FN(dv_ok) { UNUSED; return DD_OK; }
/* (this, cb, ref, flags): the objects GetCapabilities counts, as DIDEVICEOBJECTINSTANCEA (DirectX 5
   form): the mouse's X and Y axes and two buttons, the pad's X and Y and four buttons. Allegro (Adventure
   Game Studio) counts the buttons here and wants a mouse that has some. */
FN(dv_EnumObjects) {
    dxobj *d = ob(w, a[0], OB_DID);
    static const char *an[2] = { "X-axis", "Y-axis" };
    uint32_t buf, i, k, nb, fl = a[3];
    if (!d || !a[1]) return DDERR_INVALIDPARAMS;
    if (d->kind != 2 && d->kind != 3) return DD_OK;
    nb = d->kind == 2 ? 2 : 4;
    buf = qw_alloc(w, 316);
    for (i = 0; i < 2 + nb; i++) {
        int axis = i < 2;
        char name[16];
        if (fl && !(fl & (axis ? 3u : 0xCu))) continue;
        for (k = 0; k < 316; k += 4) WR32(buf + k, 0);
        WR32(buf, 316);
        WR32(buf + 4, axis ? 0xA36D02E0u + i : 0xA36D02F0u);            /* GUID_XAxis, GUID_YAxis, GUID_Button */
        WR32(buf + 8, 0x11CFC9F3u); WR32(buf + 12, 0x4544C7BFu); WR32(buf + 16, 0x00005453u);
        WR32(buf + 20, axis ? 4 * i : (d->kind == 2 ? 12 : 48) + (i - 2));          /* dwOfs in DIMOUSESTATE / DIJOYSTATE */
        WR32(buf + 24, (axis ? (d->kind == 2 ? 1u : 2u) : 4u) | (axis ? i : i - 2) << 8);   /* RELAXIS/ABSAXIS/PSHBUTTON, instance */
        if (axis) snprintf(name, sizeof(name), "%s", an[i]); else snprintf(name, sizeof(name), "Button %u", i - 1);
        for (k = 0; name[k]; k++) WR8(buf + 32 + k, (uint8_t)name[k]);
        if (!qw_call(w, a[1], 2, buf, a[2], 0, 0)) break;                     /* DIENUM_STOP */
    }
    qw_free(w, buf);
    return DD_OK;
}
FN(dv_GetDeviceState) {                  /* (this, size, data) */
    dxobj *d = ob(w, a[0], OB_DID);
    static int dbg = -1;
    if (dbg < 0) dbg = getenv("QRX_DI_LOG") != NULL;
    if (dbg && d) { static unsigned n; if (n++ % 200 == 0) qw_log(w, "DI GetDeviceState kind %d size %u (call %u)", d->kind, a[1], n); }
    qw_input_poll(w);
    if (!d) return DDERR_INVALIDPARAMS;
    if (d->kind == 3) {                       /* DIJOYSTATE / DIJOYSTATE2: axes centred, POVs centred, no buttons */
        uint32_t i, c = (uint32_t)(int32_t)(((int64_t)d->jmin + d->jmax) / 2);
        for (i = 0; i < a[1]; i++) x86_wr8(C, a[2] + i, 0);
        for (i = 0; i < 32 && i + 4 <= a[1]; i += 4) WR32(a[2] + i, c);          /* lX lY lZ lRx lRy lRz rglSlider[2] */
        for (i = 32; i < 48 && i + 4 <= a[1]; i += 4) WR32(a[2] + i, 0xFFFFFFFFu); /* rgdwPOV[4] */
        return DD_OK;
    }
    if (d->kind == 1) {
        uint8_t k[256];
        uint32_t i;
        kbd_state(w, k);
        for (i = 0; i < a[1] && i < 256; i++) x86_wr8(C, a[2] + i, k[i]);
    } else {
        uint32_t i;
        for (i = 0; i < a[1]; i++) x86_wr8(C, a[2] + i, 0);
        if (a[1] >= 16) {
            WR32(a[2], (uint32_t)(w->mouse_x - d->lastx)); WR32(a[2] + 4, (uint32_t)(w->mouse_y - d->lasty)); WR32(a[2] + 8, 0);
            x86_wr8(C, a[2] + 12, (w->keystate[1] | d->mlatch[0]) & 0x80); x86_wr8(C, a[2] + 13, (w->keystate[2] | d->mlatch[1]) & 0x80);
            x86_wr8(C, a[2] + 14, (w->keystate[4] | d->mlatch[2]) & 0x80);
            if (dbg && ((w->keystate[1] | d->mlatch[0]) & 0x80)) qw_log(w, "DI mouse state: button 0 down (dx %d dy %d)", w->mouse_x - d->lastx, w->mouse_y - d->lasty);
        }
        memset(d->mlatch, 0, sizeof(d->mlatch));
        d->lastx = w->mouse_x; d->lasty = w->mouse_y;
    }
    return DD_OK;
}
FN(dv_GetDeviceData) {                   /* (this, objsize, data, inout, flags): keyboard changes since the last call */
    dxobj *d = ob(w, a[0], OB_DID);
    uint32_t max = a[3] ? RD32(a[3]) : 0, n = 0, sz = a[1] ? a[1] : 16, t;
    uint8_t k[256];
    int i;
    if (!d) return DDERR_INVALIDPARAMS;
    if (getenv("QRX_DI_LOG")) { static unsigned n; if (n++ % 200 == 0) qw_log(w, "DI GetDeviceData kind %d (call %u)", d->kind, n); }
    qw_input_poll(w);
    if (d->kind == 3) { if (a[3]) WR32(a[3], 0); return DD_OK; }     /* the gamepad never changes */
    if (d->kind != 1) {                              /* mouse: DIMOFS_X 0, _Y 4, _BUTTON0.. 12.. */
        int dx = w->mouse_x - d->lastx, dy = w->mouse_y - d->lasty, b;
        t = (uint32_t)now_ms(w);
        if (dx && n < max) { if (a[2]) { uint32_t e = a[2] + n * sz; WR32(e, 0); WR32(e + 4, (uint32_t)dx); WR32(e + 8, t); WR32(e + 12, n); } n++; }
        if (dy && n < max) { if (a[2]) { uint32_t e = a[2] + n * sz; WR32(e, 4); WR32(e + 4, (uint32_t)dy); WR32(e + 8, t); WR32(e + 12, n); } n++; }
        {   uint32_t r = d->mq_read;
            if (g_mq_write - r > KQ_SIZE) r = g_mq_write - KQ_SIZE;
            for (; r != g_mq_write && n < max; r++) {
                uint32_t q = r % KQ_SIZE;
                b = g_mq[q].b;
                if (a[2]) { uint32_t e = a[2] + n * sz; WR32(e, 12u + (uint32_t)b); WR32(e + 4, g_mq[q].state); WR32(e + 8, g_mq[q].time); WR32(e + 12, n); }
                if (!(a[4] & 1)) d->prevbtn[b] = g_mq[q].state;
                n++;
            }
            if (!(a[4] & 1)) d->mq_read = r;
        }
        if (!(a[4] & 1)) { d->lastx = w->mouse_x; d->lasty = w->mouse_y; }
        if (n && getenv("QRX_DI_LOG")) qw_log(w, "DI GetDeviceData mouse: %u events (dx %d dy %d, max %u)", n, dx, dy, max);
        if (a[3]) WR32(a[3], n);
        return DD_OK;
    }
    (void)k; (void)i; (void)t;
    {
        uint32_t r = d->kq_read, over = 0;
        if (g_kq_write - r > KQ_SIZE) { r = g_kq_write - KQ_SIZE; over = 1; }   /* the oldest are gone */
        for (; r != g_kq_write && n < max; r++) {
            uint32_t q = r % KQ_SIZE;
            if (a[2]) {
                uint32_t e = a[2] + n * sz;
                WR32(e, g_kq[q].dik); WR32(e + 4, g_kq[q].state); WR32(e + 8, g_kq[q].time); WR32(e + 12, r);
            }
            n++;
        }
        if (!(a[4] & 1)) d->kq_read = r;                  /* DIGDD_PEEK keeps the events */
        if (n && getenv("QRX_DI_LOG")) qw_log(w, "DI GetDeviceData keyboard: %u events (max %u, first dik %02x)", n, max, g_kq[(r - n) % KQ_SIZE].dik);
        if (a[3]) WR32(a[3], n);
        return over ? 1u : DD_OK;                         /* DI_BUFFEROVERFLOW */
    }
}
FN(x_DirectInputCreateA) {               /* (hinst, version, pp, outer) */
    int i = obj_new(w, OB_DI, VT_DI);
    if (i < 0) return E_FAIL_;
    WR32(a[2], DXO(i).guest);
    return DD_OK;
}
/* DirectInputCreateEx (hinst, version, riid, pp, outer): IDirectInput2/7 share one vtable */
FN(x_DirectInputCreateEx) { uint32_t b[4]; b[0] = a[0]; b[1] = a[1]; b[2] = a[3]; b[3] = a[4]; return x_DirectInputCreateA(w, b); }
#define VT_DI8 27
FN(x_DirectInput8Create) {               /* (hinst, version, riid, pp, outer) */
    int i = obj_new(w, OB_DI, VT_DI8);
    if (i < 0) { if (a[3]) WR32(a[3], 0); return E_FAIL_; }
    if (a[3]) WR32(a[3], DXO(i).guest);
    return DD_OK;
}

/* ================================================================== vtables */
typedef struct { const char *name; uint32_t (*fn)(qwin *, uint32_t *); int nargs; const char *host; } vslot;
#define V(n, f, c) { n, f, c, NULL }

/* ================================================================== Direct3D 5, 6 and 7 */
/* The objects live here, because enumerating calls back into the program. Everything a frame
 * needs is a host function: a thunk with that name binds to the host on its first call. The
 * pipeline is the host's fixed-function one, without lighting or execute buffers. */
#define LG(n) "D3DL_" n
static uint32_t call_host(qwin *w, const char *name, int n, const uint32_t *args)
{
    int ok;
    return x86_call(C, qw_thunk(w, "d3dhost", name), n, args, &ok);
}
static void d3d_host_present(qwin *w) { uint32_t self = 0; rt_close(w); call_host(w, LG("Present"), 1, &self); }
static uint32_t com_new(qwin *w, int vt, uint32_t data)
{
    uint32_t g = qw_alloc(w, 80);                     /* a viewport keeps its rectangle at +32, a clip volume at +64 */
    WR32(g, g_vt[vt]); WR32(g + 4, 1); WR32(g + 8, data); WR32(g + 12, 0);
    return g;
}
FN(lg_AddRef) { uint32_t r = RD32(a[0] + 4) + 1; WR32(a[0] + 4, r); return r; }
enum { VT_D3D2 = 9, VT_D3D3, VT_D3D7, VT_DEV2, VT_DEV3, VT_DEV7, VT_VP3, VT_MAT3, VT_TEX2, VT_VB7, VT_LIGHT };
enum { VT_D3D1 = 21, VT_DEV1, VT_EXEC, VT_MAT1, VT_TEX1 };    /* DirectX 3: execute buffers */
static uint32_t d3d_new_root(qwin *w, int ver);
/* A Direct3D root asked for another version of itself (Final Fantasy VII gets IDirect3D from
   IDirectDraw, then IDirect3D2 from that) gets a root of that version; they share no state. */
FN(lg_QI) {
    uint32_t vt = a[0] ? RD32(a[0]) : 0;
    int ver;
    if (a[2]) WR32(a[2], 0);
    if (!a[1] || !a[2]) return E_NOINTERFACE;
    if (vt != g_vt[VT_D3D1] && vt != g_vt[VT_D3D2] && vt != g_vt[VT_D3D3] && vt != g_vt[VT_D3D7]) return E_NOINTERFACE;
    /* the DirectDraw the root came from, as on Windows where both are one object (D3DX 7 asks
       IDirect3D7 for IDirectDraw7: Kudos) */
    if (RD32(a[0] + 16) && (guid_is(w, a[1], 0x6C14DB80u) || guid_is(w, a[1], 0xB3A6F3E0u) || guid_is(w, a[1], 0x9C59509Au) || guid_is(w, a[1], 0x15E65EC0u))) {
        uint32_t b[3]; b[0] = RD32(a[0] + 16); b[1] = a[1]; b[2] = a[2];
        return dd_QueryInterface(w, b);
    }
    ver = guid_is(w, a[1], 0xF5049E77u) ? 7 : guid_is(w, a[1], 0xBB223240u) ? 3 : guid_is(w, a[1], 0x6AAE1EC1u) ? 2 : guid_is(w, a[1], 0x3BBA0080u) ? 1 : 0;
    if (!ver) return E_NOINTERFACE;
    { uint32_t r = d3d_new_root(w, ver); WR32(r + 16, RD32(a[0] + 16)); WR32(a[2], r); }
    return DD_OK;
}
FN(lg_Release) {
    uint32_t r = RD32(a[0] + 4), vt;
    if (r) r--;
    WR32(a[0] + 4, r);
    if (r) return r;
    /* The last reference: a vertex buffer gives back its vertices and itself, a
       texture face itself (3DMark2000 makes thousands; the guest heap ran full). Devices,
       viewports, materials and the roots stay: other objects may still point at them. */
    vt = RD32(a[0]);
    if (vt == g_vt[VT_VB7]) { qw_free(w, RD32(a[0] + 8)); WR32(a[0], 0); qw_free(w, a[0]); }
    else if (vt == g_vt[VT_TEX2] || vt == g_vt[VT_TEX1]) { WR32(a[0], 0); qw_free(w, a[0]); }
    return 0;
}
FN(lg_ok) { UNUSED; return DD_OK; }
static const uint8_t HAL_GUID[16] = { 0xE0,0x3D,0xE6,0x84,0xAA,0x46,0xCF,0x11,0x81,0x6F,0x00,0x00,0xC0,0x20,0x15,0x6E };
static void wr_mem(qwin *w, uint32_t p, const void *d, uint32_t n) { x86_write_mem(C, p, d, n); }
static void prim_caps(qwin *w, uint32_t p)
{
    uint32_t i;
    WR32(p, 56);
    for (i = 4; i < 48; i += 4) WR32(p + i, 0xFFFFFFFFu);
    WR32(p + 48, 32); WR32(p + 52, 32);
}
static void hal_desc(qwin *w, uint32_t p)
{
    uint32_t i;
    for (i = 0; i < 252; i += 4) WR32(p + i, 0);
    WR32(p, 252);
    WR32(p + 4, 0x7FFu);                 /* every field valid */
    WR32(p + 8, 2);                      /* RGB colour model */
    WR32(p + 12, 0xFFFFFu);              /* hardware rasterisation and friends */
    WR32(p + 16, 8); WR32(p + 20, 1);
    WR32(p + 24, 1);
    WR32(p + 28, 16);
    prim_caps(w, p + 44);
    prim_caps(w, p + 100);
    WR32(p + 156, 0x500);                /* render to 16 or 32 bits */
    WR32(p + 160, 0x700);                /* Z in 16, 24 or 32 bits */
    WR32(p + 164, 0);
    WR32(p + 168, 65535);
    WR32(p + 172, 1); WR32(p + 176, 1); WR32(p + 180, 2048); WR32(p + 184, 2048);
    WR32(p + 188, 1); WR32(p + 192, 1); WR32(p + 196, 2048); WR32(p + 200, 2048);
}
static uint32_t guest_str(qwin *w, const char *t)
{
    uint32_t n = (uint32_t)strlen(t) + 1, p = qw_alloc(w, n);
    wr_mem(w, p, t, n);
    return p;
}
FN(lg_EnumDevices23) {                     /* (this, callback, ctx) */
    uint32_t guid = qw_alloc(w, 16), hal = qw_alloc(w, 252), hel = qw_alloc(w, 252), args[6], i;
    int ok;
    wr_mem(w, guid, HAL_GUID, 16);
    hal_desc(w, hal);
    for (i = 0; i < 252; i += 4) WR32(hel + i, 0);
    WR32(hel, 252);
    /* IDirect3D2 is DirectX 5: its D3DDEVICEDESC has 204 bytes, and programs copy dwSize of it */
    if (a[0] && RD32(a[0]) == g_vt[9]) { WR32(hal, 204); WR32(hel, 204); }   /* VT_D3D2 */
    if (a[0] && RD32(a[0]) == g_vt[21]) { WR32(hal, 172); WR32(hel, 172); }  /* VT_D3D1: DirectX 3's D3DDEVICEDESC */
    /* DirectX 6 lists the software "RGB Emulation" device before the HAL: Tomb Raider IV's setup
       selects entry 1 of its device list as the hardware one (it crashed with only the HAL).
       Its HAL description is empty, the HEL one has the caps; creating it gives the same device. */
    {
        static const uint8_t RGB_GUID[16] = { 0x60,0x5C,0x66,0xA4,0x73,0x26,0xCF,0x11,0xA3,0x1A,0x00,0xAA,0x00,0xB9,0x33,0x56 };
        uint32_t rguid = qw_alloc(w, 16), rhal = qw_alloc(w, 252), rhel = qw_alloc(w, 252);
        wr_mem(w, rguid, RGB_GUID, 16);
        for (i = 0; i < 252; i += 4) { WR32(rhal + i, 0); WR32(rhel + i, RD32(hal + i)); }
        WR32(rhal, RD32(hal));
        WR32(rhel + 12, RD32(rhel + 12) & ~0x80u);          /* no D3DDEVCAPS_HWRASTERIZATION */
        args[0] = rguid; args[1] = guest_str(w, "Microsoft Direct3D RGB Software Emulation"); args[2] = guest_str(w, "RGB Emulation");
        args[3] = rhal; args[4] = rhel; args[5] = a[2];
        if (!x86_call(C, a[1], 6, args, &ok) && ok) return DD_OK;   /* D3DENUMRET_CANCEL */
    }
    args[0] = guid; args[1] = guest_str(w, "QRX host GPU"); args[2] = guest_str(w, "Direct3D HAL");
    args[3] = hal; args[4] = hel; args[5] = a[2];
    x86_call(C, a[1], 6, args, &ok);
    return DD_OK;
}
FN(lg_EnumDevices7) {                      /* callback(desc, name, D3DDEVICEDESC7, ctx) */
    uint32_t d = qw_alloc(w, 240), args[4], i;
    int ok;
    for (i = 0; i < 240; i += 4) WR32(d + i, 0);
    WR32(d, 0xFFFFFu);
    prim_caps(w, d + 4);
    prim_caps(w, d + 60);
    WR32(d + 116, 0x500); WR32(d + 120, 0x700);
    WR32(d + 124, 1); WR32(d + 128, 1); WR32(d + 132, 2048); WR32(d + 136, 2048);
    WR32(d + 140, 8192); WR32(d + 144, 2048); WR32(d + 148, 1);
    WR32(d + 176, 0x00100008u);            /* FVF: one texture stage */
    WR32(d + 180, 0xFFFFFFFFu);
    WR16(d + 184, 8); WR16(d + 186, 1);
    wr_mem(w, d + 196, HAL_GUID, 16);
    args[0] = guest_str(w, "QRX host GPU"); args[1] = guest_str(w, "Direct3D HAL"); args[2] = d; args[3] = a[2];
    x86_call(C, a[1], 4, args, &ok);
    return DD_OK;
}
static void pf_rgb(qwin *w, uint32_t p, uint32_t bits, uint32_t r, uint32_t g, uint32_t b, uint32_t al)
{
    uint32_t i;
    for (i = 0; i < 32; i += 4) WR32(p + i, 0);
    WR32(p, 32); WR32(p + 4, al ? 0x41u : 0x40u); WR32(p + 12, bits);
    WR32(p + 16, r); WR32(p + 20, g); WR32(p + 24, b); WR32(p + 28, al);
}
/* Calls cb for the formats; as_desc: Device2's callback takes a whole surface description. */
static void enum_tex(qwin *w, uint32_t cb, uint32_t ctx, int as_desc)
{
    static const uint32_t f[][5] = { {16,0xF800,0x07E0,0x001F,0}, {16,0x7C00,0x03E0,0x001F,0x8000}, {16,0x0F00,0x00F0,0x000F,0xF000}, {32,0xFF0000,0xFF00,0xFF,0xFF000000u} };
    uint32_t mem = qw_alloc(w, 124), i, k, args[2];
    static const uint32_t dxt[3] = { 0x31545844u, 0x33545844u, 0x35545844u };
    for (k = 0; k < 7; k++) {
        int ok;
        uint32_t r;
        if (k >= 4) {                                                   /* DXT1, DXT3, DXT5 */
            uint32_t pf = as_desc ? mem + 72 : mem;
            if (as_desc) { for (i = 0; i < 108; i += 4) WR32(mem + i, 0); WR32(mem, 108); WR32(mem + 4, 0x1000); }
            for (i = 0; i < 32; i += 4) WR32(pf + i, 0);
            WR32(pf, 32); WR32(pf + 4, 4); WR32(pf + 8, dxt[k - 4]);
            args[0] = mem; args[1] = ctx;
            r = x86_call(C, cb, 2, args, &ok);
            if (!r) return;
            continue;
        }
        if (as_desc) {
            for (i = 0; i < 108; i += 4) WR32(mem + i, 0);
            WR32(mem, 108); WR32(mem + 4, 0x1000);
            pf_rgb(w, mem + 72, f[k][0], f[k][1], f[k][2], f[k][3], f[k][4]);
            args[0] = mem;
        } else {
            pf_rgb(w, mem, f[k][0], f[k][1], f[k][2], f[k][3], f[k][4]);
            args[0] = mem;
        }
        args[1] = ctx;
        r = x86_call(C, cb, 2, args, &ok);
        if (!r) return;
    }
}
FN(lg_EnumTextureFormatsDesc) { enum_tex(w, a[1], a[2], 1); return DD_OK; }
FN(lg_EnumTextureFormatsPF) { enum_tex(w, a[1], a[2], 0); return DD_OK; }
FN(lg_EnumZBufferFormats) {               /* (this, clsid, cb, ctx) */
    /* 16, 24 and 32 bits, as the device's Z depths say: a program can look up each one */
    static const uint32_t z[3][2] = { {16, 0xFFFF}, {24, 0xFFFFFF}, {32, 0xFFFFFFFFu} };
    uint32_t p = qw_alloc(w, 32 * 3), i, k, args[2];
    int ok;
    for (k = 0; k < 3; k++) {
        uint32_t q = p + k * 32;
        for (i = 0; i < 32; i += 4) WR32(q + i, 0);
        WR32(q, 32); WR32(q + 4, 0x400); WR32(q + 12, z[k][0]); WR32(q + 20, z[k][1]);
        args[0] = q; args[1] = a[3];
        if (!x86_call(C, a[2], 2, args, &ok) || !ok) break;
    }
    return DD_OK;
}
FN(lg_FindDevice) {                       /* (this, search, result) */
    uint32_t i;
    (void)a;
    WR32(a[2], 8 + 16 + 252 * 2 + 4);
    for (i = 4; i < 4 + 16; i += 4) WR32(a[2] + i, 0);
    wr_mem(w, a[2] + 4, HAL_GUID, 16);
    hal_desc(w, a[2] + 20);
    WR32(a[2] + 272, 252);
    return DD_OK;
}
static void d3d_tell_zbuf(qwin *w)
{
    uint32_t args[1];
    if (!g_d3d_active) return;
    args[0] = (uint32_t)g_zsurf_made;
    call_host(w, LG("ZBuf"), 1, args);
}
static uint32_t lg_open_device(qwin *w, uint32_t surface, int vt)
{
    dxobj *s = sf(w, surface);
    uint32_t args[2], dev;
    if (!s) return 0;
    args[0] = (uint32_t)s->sw; args[1] = (uint32_t)s->sh;
    call_host(w, LG("Open"), 2, args);
    g_d3d_active = 1;
    g_d3d_rt = idx_of(s);
    qw_inproc_pre = rt_pre;
    d3d_tell_zbuf(w);
    dev = com_new(w, vt, surface);
    return dev;
}
FN(lg_CreateDevice2) { uint32_t d = lg_open_device(w, a[2], VT_DEV2); if (!d) return E_FAIL_; WR32(d + 60, a[0]); WR32(a[3], d); return DD_OK; }
FN(lg_CreateDevice3) { uint32_t d = lg_open_device(w, a[2], VT_DEV3); if (!d) return E_FAIL_; WR32(d + 60, a[0]); WR32(a[3], d); return DD_OK; }
FN(lg_CreateDevice7) { uint32_t d = lg_open_device(w, a[2], VT_DEV7); if (!d) return E_FAIL_; WR32(d + 60, a[0]); WR32(a[3], d); return DD_OK; }
FN(lg_CreateMaterial) { WR32(a[1], com_new(w, VT_MAT3, 0)); return DD_OK; }
FN(lg_CreateLight) { WR32(a[1], com_new(w, VT_LIGHT, 0)); return DD_OK; }
FN(lg_CreateViewport) { WR32(a[1], com_new(w, VT_VP3, 0)); return DD_OK; }
/* (this, D3DVERTEXBUFFERDESC {size, caps, fvf, count}, pp, ...) */
FN(lg_CreateVertexBuffer) {
    uint32_t fvf = RD32(a[1] + 8), n = RD32(a[1] + 12), stride = 0, g, f = fvf;
    switch (f & 0xEu) { case 2: stride = 12; break; case 4: stride = 16; break; default: stride = 12 + 4u * (((f & 0xEu) - 6u) / 2u + 1u); break; }
    if (f & 0x10u) stride += 12;
    if (f & 0x20u) stride += 4;
    if (f & 0x40u) stride += 4;
    if (f & 0x80u) stride += 4;
    stride += 8u * ((f >> 8) & 15u);
    g = com_new(w, VT_VB7, qw_alloc(w, n * stride + 16));
    WR32(g + 12, fvf); WR32(g + 16, n); WR32(g + 20, stride);
    WR32(a[2], g);
    return DD_OK;
}
FN(lg_VB_Lock) {                          /* (this, flags, pp, size) */
    if (a[2]) WR32(a[2], RD32(a[0] + 8));
    if (a[3]) WR32(a[3], RD32(a[0] + 16) * RD32(a[0] + 20));
    return DD_OK;
}
FN(lg_VB_GetDesc) { WR32(a[1], 16); WR32(a[1] + 4, 0); WR32(a[1] + 8, RD32(a[0] + 12)); WR32(a[1] + 12, RD32(a[0] + 16)); return DD_OK; }
static uint32_t d3d_new_texture(qwin *w, uint32_t surface, int v2) { return com_new(w, v2 ? VT_TEX2 : VT_TEX1, surface); }
static uint32_t d3d_new_root(qwin *w, int ver) { return com_new(w, ver == 7 ? VT_D3D7 : ver == 3 ? VT_D3D3 : ver == 1 ? VT_D3D1 : VT_D3D2, 0); }
/* (this, source): the system memory copy goes to the texture the card would hold. */
static int tex_load_surfaces(qwin *w, uint32_t dsurf, uint32_t ssurf)
{
    dxobj *d, *src;
    int y, h, n;
    uint8_t row[4096];
    d = sf(w, dsurf);
    src = sf(w, ssurf);
    if (!d || !src || !d->mem || !src->mem) return E_FAIL_;
    if (d->sw != src->sw || d->sh != src->sh || d->bpp != src->bpp) {
        qw_log(w, "Direct3D: Load between %dx%dx%d and %dx%dx%d", src->sw, src->sh, src->bpp, d->sw, d->sh, d->bpp);
        return E_FAIL_;
    }
    h = d->sh;
    n = d->sw * d->bpp / 8;
    for (y = 0; y < h; y++) {
        int x;
        for (x = 0; x < n; x += (int)sizeof(row)) {
            uint32_t k = (uint32_t)(n - x) < sizeof(row) ? (uint32_t)(n - x) : (uint32_t)sizeof(row);
            x86_read_mem(C, src->mem + (uint32_t)y * (uint32_t)src->pitch + (uint32_t)x, row, k);
            x86_write_mem(C, d->mem + (uint32_t)y * (uint32_t)d->pitch + (uint32_t)x, row, k);
        }
    }
    d->ck_on = src->ck_on;
    d->ck_lo = src->ck_lo;
    if (src->pal >= 0) d->pal = src->pal;
    d->rm = src->rm; d->gm = src->gm; d->bm = src->bm; d->am = src->am;
    if (src->fourcc && d->fourcc && src->csize == d->csize) {
        uint32_t i;
        for (i = 0; i < d->csize; i += 4) WR32(d->cmem + i, RD32(src->cmem + i));
    }
    publish(w, d);
    return DD_OK;
}
FN(lg_Tex_Load) { if (!a[1]) return E_FAIL_; return (uint32_t)tex_load_surfaces(w, RD32(a[0] + 8), RD32(a[1] + 8)); }
FN(lg_Tex_GetHandle) { if (a[2]) WR32(a[2], RD32(a[0] + 8)); (void)w; return DD_OK; }  /* the surface is the handle */
/* Materials: D3DMATERIAL {size, diffuse r,g,b,a ...}; the handle is the object. */
FN(lg_Mat_SetMaterial) {
    uint32_t i;
    for (i = 0; i < 4; i++) WR32(a[0] + 16 + i * 4, RD32(a[1] + 4 + i * 4));     /* diffuse */
    for (i = 0; i < 4; i++) WR32(a[0] + 32 + i * 4, RD32(a[1] + 20 + i * 4));    /* ambient */
    for (i = 0; i < 4; i++) WR32(a[0] + 48 + i * 4, RD32(a[1] + 52 + i * 4));    /* emissive */
    return DD_OK;
}
FN(lg_Mat_GetHandle) { if (a[2]) WR32(a[2], a[0]); (void)w; return DD_OK; }
static uint32_t col_byte(uint32_t f)
{
    float v;
    memcpy(&v, &f, 4);
    if (!(v > 0)) return 0;
    return v >= 1 ? 255u : (uint32_t)(v * 255.f);
}
FN(lg_VP_SetBackground) { WR32(a[0] + 12, a[1]); (void)w; return DD_OK; }
static uint32_t vp_color(qwin *w, uint32_t vp)
{
    uint32_t m = RD32(vp + 12);
    if (!m) return 0xFF000000u;
    return col_byte(RD32(m + 28)) << 24 | col_byte(RD32(m + 16)) << 16 | col_byte(RD32(m + 20)) << 8 | col_byte(RD32(m + 24));
}
static uint32_t lg_clear(qwin *w, uint32_t count, uint32_t rects, uint32_t flags, uint32_t color, uint32_t z, uint32_t st)
{
    uint32_t args[7];
    args[0] = 0; args[1] = count; args[2] = rects; args[3] = flags; args[4] = color; args[5] = z; args[6] = st;
    return call_host(w, LG("Clear"), 7, args);
}
FN(lg_VP_Clear) { return lg_clear(w, a[1], a[2], a[3], vp_color(w, a[0]), 0x3F800000u, 0); }
FN(lg_VP_Clear2) { return lg_clear(w, a[1], a[2], a[3], a[4], a[5], a[6]); }
static uint32_t g_vp_current;
/* D3DVIEWPORT and D3DVIEWPORT2 both begin size, x, y, w, h. */
static void lg_apply_viewport(qwin *w, uint32_t vp)
{
    uint32_t args[4], i;
    for (i = 0; i < 4; i++) args[i] = RD32(vp + 16 + 16 + i * 4);
    call_host(w, LG("Viewport"), 4, args);
    for (i = 0; i < 4; i++) args[i] = RD32(vp + 64 + i * 4);
    call_host(w, LG("ViewClip"), 4, args);
}
/* D3DVIEWPORT and D3DVIEWPORT2 are both 44 bytes: the method tells them apart. D3DVIEWPORT has
   dvScaleX/Y (kept at +48); D3DVIEWPORT2 has the clip volume dvClipX, dvClipY, dvClipWidth,
   dvClipHeight (kept at +64), onto which the projected x/w, y/w map the rectangle (Tomb Raider IV:
   a clip volume of the screen size gives camera space back from ProcessVertices). */
static uint32_t lg_vp_set(qwin *w, const uint32_t *a, int v2)
{
    uint32_t i;
    for (i = 0; i < 4; i++) WR32(a[0] + 32 + i * 4, RD32(a[1] + 4 + i * 4));
    WR32(a[0] + 48, v2 ? 0 : RD32(a[1] + 20)); WR32(a[0] + 52, v2 ? 0 : RD32(a[1] + 24));
    for (i = 0; i < 4; i++) WR32(a[0] + 64 + i * 4, v2 ? RD32(a[1] + 20 + i * 4) : 0);
    if (a[0] == g_vp_current) lg_apply_viewport(w, a[0]);
    return DD_OK;
}
FN(lg_VP_SetViewport) { return lg_vp_set(w, a, 0); }
FN(lg_VP_SetViewport2) { return lg_vp_set(w, a, 1); }
FN(lg_VP_GetViewport) {
    uint32_t i;
    for (i = 0; i < 4; i++) WR32(a[1] + 4 + i * 4, RD32(a[0] + 32 + i * 4));
    return DD_OK;
}
FN(lg_Dev_SetCurrentViewport) { g_vp_current = a[1]; if (a[1]) lg_apply_viewport(w, a[1]); return DD_OK; }
FN(lg_Dev_GetCurrentViewport) { WR32(a[1], g_vp_current); return g_vp_current ? DD_OK : E_FAIL_; }
/* D3DDEVICEDESC grew with each version (DirectX 3: 172 bytes, 5: 204, 6: 252): only as much as the
   program's dwSize says, the rest of its memory is not ours (Final Reality, DirectX 5). */
FN(lg_Dev_GetCaps23) {
    uint32_t i, n;
    if (a[1]) {
        uint32_t t = qw_alloc(w, 252);
        n = RD32(a[1]);
        if (n < 4 || n > 252) n = 252;
        hal_desc(w, t);
        for (i = 4; i + 4 <= n; i += 4) WR32(a[1] + i, RD32(t + i));
        qw_free(w, t);
    }
    if (a[2]) { n = RD32(a[2]); if (n < 4 || n > 252) n = 252; for (i = 4; i + 4 <= n; i += 4) WR32(a[2] + i, 0); }
    return DD_OK;
}
FN(lg_Dev7_SetViewport) {
    uint32_t args[4], i;
    for (i = 0; i < 4; i++) args[i] = RD32(a[1] + i * 4);
    call_host(w, LG("Viewport"), 4, args);
    for (i = 0; i < 4; i++) args[i] = 0;
    call_host(w, LG("ViewClip"), 4, args);
    return DD_OK;
}
/* GetDirect3D: the root that made the device (kept at +60), with a reference (MS International Football 2000) */
FN(lg_Dev_GetDirect3D) { uint32_t r = RD32(a[0] + 60); if (!a[1]) return DDERR_INVALIDPARAMS; WR32(a[1], r); if (!r) return E_FAIL_; WR32(r + 4, RD32(r + 4) + 1); return DD_OK; }
FN(lg_Dev_GetRenderTarget) { uint32_t rt = RD32(a[0] + 8); dxobj *s = sf(w, rt); if (s) addref(s); WR32(a[1], rt); return DD_OK; }   /* with a reference, as COM wants: the caller releases it */
#define VH(n, host, c) { n, NULL, c, host }
#define VG(n, f, c) { n, f, c, NULL }
static const vslot vt_dd[] = {
    V("QueryInterface", dd_QueryInterface, 3), V("AddRef", dd_AddRef, 1), V("Release", dd_Release, 1), V("Compact", dd_ok, 1),
    V("CreateClipper", dd_CreateClipper, 4), V("CreatePalette", dd_CreatePalette, 5), V("CreateSurface", dd_CreateSurface, 4),
    V("DuplicateSurface", NULL, 3), V("EnumDisplayModes", dd_EnumDisplayModes, 5), V("EnumSurfaces", dd_ok, 5),
    V("FlipToGDISurface", dd_ok, 1), V("GetCaps", dd_GetCaps, 3), V("GetDisplayMode", dd_GetDisplayMode, 2),
    V("GetFourCCCodes", dd_GetFourCCCodes, 3), V("GetGDISurface", NULL, 2), V("GetMonitorFrequency", dd_GetMonitorFrequency, 2),
    V("GetScanLine", dd_GetScanLine, 2), V("GetVerticalBlankStatus", dd_GetVerticalBlankStatus, 2), V("Initialize", dd_ok, 2),
    V("RestoreDisplayMode", dd_RestoreDisplayMode, 1), V("SetCooperativeLevel", dd_SetCooperativeLevel, 3), V("SetDisplayMode", dd_SetDisplayMode, 4),
    V("WaitForVerticalBlank", dd_WaitForVerticalBlank, 3), { NULL, NULL, 0, NULL }
};
/* DDDEVICEIDENTIFIER (IDirectDraw4) has 1064 bytes, DDDEVICEIDENTIFIER2 (IDirectDraw7) 1068 with
   dwWHQLLevel. Writing more ran over Turok 2's stack buffer into its return address. */
FN(dd_GetDeviceIdentifier) {
    uint32_t i, tag = RD32(a[0] + 8), size = tag == (DD_VER_TAG | 7u) ? 1068u : 1064u;
    static const char n[] = "QRX ARMithlon host GPU";
    for (i = 0; i < size; i += 4) WR32(a[1] + i, 0);
    for (i = 0; i < sizeof(n); i++) { WR8(a[1] + i, (uint8_t)n[i]); WR8(a[1] + 512 + i, (uint8_t)n[i]); }
    return DD_OK;
}
static const vslot vt_dd2[] = {
    V("QueryInterface", dd_QueryInterface, 3), V("AddRef", dd_AddRef, 1), V("Release", dd_Release, 1), V("Compact", dd_ok, 1),
    V("CreateClipper", dd_CreateClipper, 4), V("CreatePalette", dd_CreatePalette, 5), V("CreateSurface", dd_CreateSurface, 4),
    V("DuplicateSurface", NULL, 3), V("EnumDisplayModes", dd_EnumDisplayModes, 5), V("EnumSurfaces", dd_ok, 5),
    V("FlipToGDISurface", dd_ok, 1), V("GetCaps", dd_GetCaps, 3), V("GetDisplayMode", dd_GetDisplayMode, 2),
    V("GetFourCCCodes", dd_GetFourCCCodes, 3), V("GetGDISurface", NULL, 2), V("GetMonitorFrequency", dd_GetMonitorFrequency, 2),
    V("GetScanLine", dd_GetScanLine, 2), V("GetVerticalBlankStatus", dd_GetVerticalBlankStatus, 2), V("Initialize", dd_ok, 2),
    V("RestoreDisplayMode", dd_RestoreDisplayMode, 1), V("SetCooperativeLevel", dd_SetCooperativeLevel, 3), V("SetDisplayMode", dd2_SetDisplayMode, 6),
    V("WaitForVerticalBlank", dd_WaitForVerticalBlank, 3), V("GetAvailableVidMem", dd2_GetAvailableVidMem, 4),
    V("GetSurfaceFromDC", dd_ok, 3), V("RestoreAllSurfaces", dd_ok, 1), V("TestCooperativeLevel", dd_ok, 1),
    V("GetDeviceIdentifier", dd_GetDeviceIdentifier, 3), V("StartModeTest", dd_ok, 4), V("EvaluateMode", dd_ok, 3), { NULL, NULL, 0, NULL }
};
static const vslot vt_surf[] = {           /* IDirectDrawSurface + Surface2 + Surface3 tail */
    V("QueryInterface", s_QueryInterface, 3), V("AddRef", s_AddRef, 1), V("Release", s_Release, 1), V("AddAttachedSurface", dd_ok, 2),
    V("AddOverlayDirtyRect", dd_ok, 2), V("Blt", s_Blt, 6), V("BltBatch", NULL, 4), V("BltFast", s_BltFast, 6),
    V("DeleteAttachedSurface", dd_ok, 3), V("EnumAttachedSurfaces", s_EnumAttachedSurfaces, 3), V("EnumOverlayZOrders", dd_ok, 4),
    V("Flip", s_Flip, 3), V("GetAttachedSurface", s_GetAttachedSurface, 3), V("GetBltStatus", dd_ok, 2), V("GetCaps", s_GetCaps, 2),
    V("GetClipper", s_GetClipper, 2), V("GetColorKey", s_GetColorKey, 3), V("GetDC", s_GetDC, 2), V("GetFlipStatus", dd_ok, 2),
    V("GetOverlayPosition", NULL, 3), V("GetPalette", s_GetPalette, 2), V("GetPixelFormat", s_GetPixelFormat, 2),
    V("GetSurfaceDesc", s_GetSurfaceDesc, 2), V("Initialize", dd_ok, 3), V("IsLost", s_IsLost, 1), V("Lock", s_Lock, 5),
    V("ReleaseDC", s_ReleaseDC, 2), V("Restore", dd_ok, 1), V("SetClipper", s_SetClipper, 2), V("SetColorKey", s_SetColorKey, 3),
    V("SetOverlayPosition", dd_ok, 3), V("SetPalette", s_SetPalette, 2), V("Unlock", s_Unlock, 2), V("UpdateOverlay", dd_ok, 6),
    V("UpdateOverlayDisplay", dd_ok, 2), V("UpdateOverlayZOrder", dd_ok, 3),
    V("GetDDInterface", s_GetDDInterface, 2), V("PageLock", dd_ok, 2), V("PageUnlock", dd_ok, 2), V("SetSurfaceDesc", s_SetSurfaceDesc, 3),
    /* IDirectDrawSurface4 and 7 only add methods */
    V("SetPrivateData", dd_ok, 5), V("GetPrivateData", dd_ok, 4), V("FreePrivateData", dd_ok, 2), V("GetUniquenessValue", dd_ok, 2),
    V("ChangeUniquenessValue", dd_ok, 1), V("SetPriority", dd_ok, 2), V("GetPriority", dd_ok, 2), V("SetLOD", dd_ok, 2), V("GetLOD", dd_ok, 2),
    { NULL, NULL, 0, NULL }
};
static const vslot vt_pal[] = {
    V("QueryInterface", p_QueryInterface, 3), V("AddRef", p_AddRef, 1), V("Release", p_Release, 1), V("GetCaps", p_GetCaps, 2),
    V("GetEntries", p_GetEntries, 5), V("Initialize", dd_ok, 4), V("SetEntries", p_SetEntries, 5), { NULL, NULL, 0, NULL }
};
static const vslot vt_clip[] = {
    V("QueryInterface", p_QueryInterface, 3), V("AddRef", c_AddRef, 1), V("Release", c_Release, 1), V("GetClipList", NULL, 4),
    V("GetHWnd", c_GetHWnd, 2), V("Initialize", dd_ok, 3), V("IsClipListChanged", dd_ok, 2), V("SetClipList", dd_ok, 3),
    V("SetHWnd", c_SetHWnd, 3), { NULL, NULL, 0, NULL }
};
static const vslot vt_ds[] = {
    V("QueryInterface", ds_QueryInterface, 3), V("AddRef", ds_AddRef, 1), V("Release", ds_Release, 1),
    V("CreateSoundBuffer", ds_CreateSoundBuffer, 4), V("GetCaps", ds_GetCaps, 2), V("DuplicateSoundBuffer", ds_DuplicateSoundBuffer, 3),
    V("SetCooperativeLevel", dd_ok, 3), V("Compact", dd_ok, 1), V("GetSpeakerConfig", ds_GetSpeakerConfig, 2),
    V("SetSpeakerConfig", dd_ok, 2), V("Initialize", dd_ok, 2),
    V("VerifyCertification", ds_VerifyCertification, 2), { NULL, NULL, 0, NULL }
};
static const vslot vt_dsn[] = {        /* IDirectSoundNotify */
    V("QueryInterface", ds_QueryInterface, 3), V("AddRef", b_AddRef, 1), V("Release", b_Release, 1),
    V("SetNotificationPositions", n_SetNotificationPositions, 3), { NULL, NULL, 0, NULL }
};
static const vslot vt_b3d[] = {
    V("QueryInterface", ds_QueryInterface, 3), V("AddRef", b_AddRef, 1), V("Release", b_Release, 1), V("GetAllParameters", dd_ok, 2),
    V("GetConeAngles", dd_ok, 3), V("GetConeOrientation", dd_ok, 2), V("GetConeOutsideVolume", b3d_Get, 2), V("GetMaxDistance", b3d_Get, 2),
    V("GetMinDistance", b3d_Get, 2), V("GetMode", b3d_Get, 2), V("GetPosition", dd_ok, 2), V("GetVelocity", dd_ok, 2),
    V("SetAllParameters", dd_ok, 3), V("SetConeAngles", dd_ok, 4), V("SetConeOrientation", dd_ok, 5), V("SetConeOutsideVolume", dd_ok, 3),
    V("SetMaxDistance", dd_ok, 3), V("SetMinDistance", dd_ok, 3), V("SetMode", dd_ok, 3), V("SetPosition", dd_ok, 5), V("SetVelocity", dd_ok, 5),
    { NULL, NULL, 0, NULL }
};
/* IDirectDrawGammaControl: an identity ramp, SetGammaRamp is accepted and ignored */
FN(gc_GetGammaRamp) { int i; UNUSED; if (!a[2]) return DDERR_INVALIDPARAMS; for (i = 0; i < 256; i++) { uint16_t v = (uint16_t)(i * 257); x86_wr16(C, a[2] + (uint32_t)i * 2, v); x86_wr16(C, a[2] + 512 + (uint32_t)i * 2, v); x86_wr16(C, a[2] + 1024 + (uint32_t)i * 2, v); } return DD_OK; }
static const vslot vt_gamma[] = {
    V("QueryInterface", s_QueryInterface, 3), V("AddRef", s_AddRef, 1), V("Release", s_Release, 1),
    V("GetGammaRamp", gc_GetGammaRamp, 3), V("SetGammaRamp", dd_ok, 3), { NULL, NULL, 0, NULL }
};
static const vslot vt_l3d[] = {        /* IDirectSound3DListener: accepted, no positional audio (MS International Football 2000) */
    V("QueryInterface", ds_QueryInterface, 3), V("AddRef", b_AddRef, 1), V("Release", b_Release, 1), V("GetAllParameters", dd_ok, 2),
    V("GetDistanceFactor", b3d_Get, 2), V("GetDopplerFactor", b3d_Get, 2), V("GetOrientation", dd_ok, 3), V("GetPosition", dd_ok, 2),
    V("GetRolloffFactor", b3d_Get, 2), V("GetVelocity", dd_ok, 2), V("SetAllParameters", dd_ok, 3), V("SetDistanceFactor", dd_ok, 3),
    V("SetDopplerFactor", dd_ok, 3), V("SetOrientation", dd_ok, 8), V("SetPosition", dd_ok, 5), V("SetRolloffFactor", dd_ok, 3),
    V("SetVelocity", dd_ok, 5), V("CommitDeferredSettings", dd_ok, 1), { NULL, NULL, 0, NULL }
};
static const vslot vt_dsb[] = {
    V("QueryInterface", b_QueryInterface, 3), V("AddRef", b_AddRef, 1), V("Release", b_Release, 1), V("GetCaps", b_GetCaps, 2),
    V("GetCurrentPosition", b_GetCurrentPosition, 3), V("GetFormat", b_GetFormat, 4), V("GetVolume", b_GetVolume, 2),
    V("GetPan", b_GetPan, 2), V("GetFrequency", b_GetFrequency, 2), V("GetStatus", b_GetStatus, 2), V("Initialize", dd_ok, 3),
    V("Lock", b_Lock, 8), V("Play", b_Play, 4), V("SetCurrentPosition", b_SetCurrentPosition, 2), V("SetFormat", b_SetFormat, 2),
    V("SetVolume", b_SetVolume, 2), V("SetPan", b_SetPan, 2), V("SetFrequency", b_SetFrequency, 2), V("Stop", b_Stop, 1),
    V("Unlock", b_Unlock, 5), V("Restore", dd_ok, 1),
    V("SetFX", b_SetFX, 4), V("AcquireResources", b_AcquireResources, 4), V("GetObjectInPath", b_GetObjectInPath, 5), { NULL, NULL, 0, NULL }
};
static const vslot vt_di[] = {
    V("QueryInterface", di_QueryInterface, 3), V("AddRef", di_AddRef, 1), V("Release", di_Release, 1),
    V("CreateDevice", di_CreateDevice, 4), V("EnumDevices", di_EnumDevices, 5), V("GetDeviceStatus", di_GetDeviceStatus, 2),
    V("RunControlPanel", dd_ok, 3), V("Initialize", dd_ok, 3),
    V("FindDevice", NULL, 4), V("CreateDeviceEx", di_CreateDeviceEx, 5),           /* IDirectInput2/7 (Project Eden) */
    { NULL, NULL, 0, NULL }
};
static const vslot vt_did[] = {             /* IDirectInputDevice2A (prefix: IDirectInputDeviceA) */
    V("QueryInterface", dv_QueryInterface, 3), V("AddRef", dv_AddRef, 1), V("Release", dv_Release, 1),
    V("GetCapabilities", dv_GetCapabilities, 2), V("EnumObjects", dv_EnumObjects, 4), V("GetProperty", dv_ok, 3), V("SetProperty", dv_SetProperty, 3),
    V("Acquire", dv_ok, 1), V("Unacquire", dv_ok, 1), V("GetDeviceState", dv_GetDeviceState, 3), V("GetDeviceData", dv_GetDeviceData, 5),
    V("SetDataFormat", dv_ok, 2), V("SetEventNotification", dv_SetEventNotification, 2), V("SetCooperativeLevel", dv_ok, 3),
    V("GetObjectInfo", NULL, 4), V("GetDeviceInfo", dv_GetDeviceInfo, 2), V("RunControlPanel", dv_ok, 3), V("Initialize", dv_ok, 4),
    V("CreateEffect", NULL, 5), V("EnumEffects", dv_ok, 4), V("GetEffectInfo", NULL, 3), V("GetForceFeedbackState", NULL, 2),
    V("SendForceFeedbackCommand", dv_ok, 2), V("EnumCreatedEffectObjects", dv_ok, 4), V("Escape", NULL, 2), V("Poll", dv_ok, 1),
    V("SendDeviceData", dv_ok, 5),
    /* IDirectInputDevice7 and 8 go on from here (DirectInput 8 programs get this table too) */
    V("EnumEffectsInFile", dv_ok, 5), V("WriteEffectToFile", NULL, 5),
    V("BuildActionMap", NULL, 4), V("SetActionMap", NULL, 4), V("GetImageInfo", NULL, 2), { NULL, NULL, 0, NULL }
};
/* IDirectInput8A: the same objects; devices are enumerated with DirectInput 8's classes and types. */
static const vslot vt_di8[] = {
    V("QueryInterface", di_QueryInterface, 3), V("AddRef", di_AddRef, 1), V("Release", di_Release, 1),
    V("CreateDevice", di_CreateDevice, 4), V("EnumDevices", di8_EnumDevices, 5), V("GetDeviceStatus", di_GetDeviceStatus, 2),
    V("RunControlPanel", dd_ok, 3), V("Initialize", dd_ok, 3), V("FindDevice", NULL, 4), V("EnumDevicesBySemantics", dd_ok, 6),
    V("ConfigureDevices", NULL, 5), { NULL, NULL, 0, NULL }
};


/* ================================================================== Direct3D 3: execute buffers */
/* The program fills a buffer with vertices and instructions; Execute runs it. Vertices are
 * transformed (and lit) here, at their PROCESSVERTICES, with the matrices of that moment: one
 * buffer often moves the world matrix between objects and draws all their triangles at the end.
 * What comes out are D3DTLVERTEXes, which the host draws as it draws DirectX 5's.
 * Not done: clipping flags and extents (branches are never taken), lines, points, spans. */
typedef struct { float m[16]; } m44;
static m44 g_mw = {{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}}, g_mv = {{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}}, g_mp = {{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}};
static uint32_t g_x_material, g_x_ambient;
static uint32_t g_tl, g_tl_cap, g_ix, g_ix_cap;              /* guest memory: transformed vertices, indices */
#define XLIGHTS 8
static struct { uint32_t vp; uint32_t light[XLIGHTS]; int n; } g_vp_lights[16];
static float rdf(qwin *w, uint32_t p) { uint32_t u = RD32(p); float f; memcpy(&f, &u, 4); return f; }
static void wrf(qwin *w, uint32_t p, float f) { uint32_t u; memcpy(&u, &f, 4); WR32(p, u); }
static m44 m_read(qwin *w, uint32_t p) { m44 m; int i; for (i = 0; i < 16; i++) m.m[i] = rdf(w, p + (uint32_t)i * 4u); return m; }
static void m_write(qwin *w, uint32_t p, const m44 *m) { int i; for (i = 0; i < 16; i++) wrf(w, p + (uint32_t)i * 4u, m->m[i]); }
static m44 m_mul(const m44 *a, const m44 *b)       /* row vectors: v * a * b */
{
    m44 r; int i, j, k;
    for (i = 0; i < 4; i++) for (j = 0; j < 4; j++) { float t = 0; for (k = 0; k < 4; k++) t += a->m[i * 4 + k] * b->m[k * 4 + j]; r.m[i * 4 + j] = t; }
    return r;
}
static uint32_t grow(qwin *w, uint32_t *buf, uint32_t *cap, uint32_t need)
{
    if (need <= *cap) return *buf;
    if (*buf) qw_free(w, *buf);
    *cap = need + 4096u; *buf = qw_alloc(w, *cap);
    return *buf;
}
/* DirectX 3 objects: the device is a com object whose +8 is its render target */
uint32_t qw_d3d1_device(qwin *w, uint32_t surface) { return lg_open_device(w, surface, VT_DEV1); }
FN(lg_CreateMaterial1) { WR32(a[1], com_new(w, VT_MAT1, 0)); return DD_OK; }
/* (this, D3DLIGHT): the light keeps a copy, its +8 */
FN(lg_Light_SetLight) {
    uint32_t n = a[1] ? RD32(a[1]) : 0, c = RD32(a[0] + 8), i;
    if (n < 64 || n > 128) n = 104;
    if (!c) { c = qw_alloc(w, 128); WR32(a[0] + 8, c); }
    for (i = 0; i < 128; i += 4) WR32(c + i, i < n ? RD32(a[1] + i) : 0);
    return DD_OK;
}
FN(lg_Light_GetLight) { uint32_t c = RD32(a[0] + 8), n = a[1] ? RD32(a[1]) : 0, i; if (!c || !a[1]) return E_FAIL_; if (n < 64 || n > 128) n = 104; for (i = 4; i < n; i += 4) WR32(a[1] + i, RD32(c + i)); return DD_OK; }
static int vp_lights(uint32_t vp, int make)
{
    int i;
    for (i = 0; i < 16; i++) if (g_vp_lights[i].vp == vp) return i;
    if (!make) return -1;
    for (i = 0; i < 16; i++) if (!g_vp_lights[i].vp) { g_vp_lights[i].vp = vp; g_vp_lights[i].n = 0; return i; }
    return -1;
}
FN(lg_VP_AddLight) { int k = vp_lights(a[0], 1); (void)w; if (k >= 0 && g_vp_lights[k].n < XLIGHTS) g_vp_lights[k].light[g_vp_lights[k].n++] = a[1]; return DD_OK; }
FN(lg_VP_DeleteLight) {
    int k = vp_lights(a[0], 0), i;
    (void)w;
    if (k < 0) return DD_OK;
    for (i = 0; i < g_vp_lights[k].n; i++) if (g_vp_lights[k].light[i] == a[1]) { g_vp_lights[k].light[i] = g_vp_lights[k].light[--g_vp_lights[k].n]; break; }
    return DD_OK;
}
/* matrices: the handle is guest memory holding the 16 floats */
FN(lg_CreateMatrix) { uint32_t h = qw_alloc(w, 64); m44 id = {{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}}; m_write(w, h, &id); WR32(a[1], h); return DD_OK; }
FN(lg_SetMatrix) { if (!a[1] || !a[2]) return E_FAIL_; { m44 m = m_read(w, a[2]); m_write(w, a[1], &m); } return DD_OK; }
FN(lg_GetMatrix) { if (!a[1] || !a[2]) return E_FAIL_; { m44 m = m_read(w, a[1]); m_write(w, a[2], &m); } return DD_OK; }
FN(lg_DeleteMatrix) { if (a[1]) qw_free(w, a[1]); return DD_OK; }
/* execute buffers: +8 the data, +12 its size, +16 vertex offset, +20 count, +24 instruction offset, +28 length */
FN(lg_CreateExecuteBuffer) {                /* (this, D3DEXECUTEBUFFERDESC, pp, outer) */
    uint32_t size = RD32(a[1] + 12), data = 0, g;
    if (!size) size = 65536;
    if ((RD32(a[1] + 4) & 8u) && RD32(a[1] + 16)) data = RD32(a[1] + 16);   /* D3DDEB_LPDATA: the program's memory */
    else data = qw_alloc(w, size);
    g = com_new(w, VT_EXEC, data);
    WR32(g + 12, size);
    WR32(a[2], g);
    return DD_OK;
}
FN(lg_EB_Lock) {
    WR32(a[1] + 4, RD32(a[1] + 4) | 1u | 8u);  /* BUFSIZE, LPDATA */
    WR32(a[1] + 12, RD32(a[0] + 12)); WR32(a[1] + 16, RD32(a[0] + 8));
    return DD_OK;
}
FN(lg_EB_SetExecuteData) { uint32_t i; for (i = 0; i < 4; i++) WR32(a[0] + 16 + i * 4, RD32(a[1] + 4 + i * 4)); return DD_OK; }
FN(lg_EB_GetExecuteData) { uint32_t i; WR32(a[1], 48); for (i = 0; i < 4; i++) WR32(a[1] + 4 + i * 4, RD32(a[0] + 16 + i * 4)); return DD_OK; }
static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
/* D3DMATERIAL diffuse/ambient/emissive (kept at +16/+32/+48 of the material) with the viewport's lights */
static uint32_t light_vertex(qwin *w, uint32_t vp, const float n[3])
{
    float dr = 0, dg = 0, db = 0, amb[3], r, g, b, al = 1;
    int k = vp_lights(vp, 0), i;
    uint32_t m = g_x_material;
    amb[0] = ((g_x_ambient >> 16) & 255) / 255.f; amb[1] = ((g_x_ambient >> 8) & 255) / 255.f; amb[2] = (g_x_ambient & 255) / 255.f;
    for (i = 0; k >= 0 && i < g_vp_lights[k].n; i++) {
        uint32_t L = RD32(g_vp_lights[k].light[i] + 8), type;
        float d[3], dot;
        if (!L) continue;
        type = RD32(L + 4);
        if (type == 3) { d[0] = -rdf(w, L + 36); d[1] = -rdf(w, L + 40); d[2] = -rdf(w, L + 44); }   /* D3DLIGHT_DIRECTIONAL: dvDirection */
        else { d[0] = -rdf(w, L + 36); d[1] = -rdf(w, L + 40); d[2] = -rdf(w, L + 44); if (type != 2) { d[0] = 0; d[1] = 1; d[2] = 0; } }
        {
            float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (l > 0) { d[0] /= l; d[1] /= l; d[2] /= l; }
        }
        dot = n[0] * d[0] + n[1] * d[1] + n[2] * d[2];
        if (dot <= 0) continue;
        dr += rdf(w, L + 8) * dot; dg += rdf(w, L + 12) * dot; db += rdf(w, L + 16) * dot;
    }
    if (m) {
        r = rdf(w, m + 48) + rdf(w, m + 32) * amb[0] + rdf(w, m + 16) * dr;
        g = rdf(w, m + 52) + rdf(w, m + 36) * amb[1] + rdf(w, m + 20) * dg;
        b = rdf(w, m + 56) + rdf(w, m + 40) * amb[2] + rdf(w, m + 24) * db;
        al = rdf(w, m + 28);
        if (!(al > 0)) al = 1;
    } else { r = amb[0] + dr; g = amb[1] + dg; b = amb[2] + db; }
    return ((uint32_t)(clamp01(al) * 255.f) << 24) | ((uint32_t)(clamp01(r) * 255.f) << 16) | ((uint32_t)(clamp01(g) * 255.f) << 8) | (uint32_t)(clamp01(b) * 255.f);
}
static void process_vertices(qwin *w, uint32_t vp, uint32_t src, uint32_t ops, uint32_t start, uint32_t dest, uint32_t count, uint32_t nverts)
{
    m44 wv = m_mul(&g_mw, &g_mv), mvp = m_mul(&wv, &g_mp);
    float vx = (float)(int32_t)RD32(vp + 32), vy = (float)(int32_t)RD32(vp + 36), vw = (float)(int32_t)RD32(vp + 40), vh = (float)(int32_t)RD32(vp + 44);
    float sxs = rdf(w, vp + 48), sys = rdf(w, vp + 52);
    uint32_t i, op = ops & 7u;
    if (!(sxs != 0)) sxs = vw / 2;
    if (!(sys != 0)) sys = vh / 2;
    for (i = 0; i < count; i++) {
        uint32_t s = src + (start + i) * 32u, d = g_tl + (dest + i) * 32u, k;
        if (start + i >= nverts) break;
        if (op == 2) { for (k = 0; k < 32; k += 4) WR32(d + k, RD32(s + k)); continue; }   /* COPY: already D3DTLVERTEX */
        {
            float x = rdf(w, s), y = rdf(w, s + 4), z = rdf(w, s + 8), o[4];
            for (k = 0; k < 4; k++) o[k] = x * mvp.m[k] + y * mvp.m[4 + k] + z * mvp.m[8 + k] + mvp.m[12 + k];
            if (o[3] > -1e-6f && o[3] < 1e-6f) o[3] = o[3] < 0 ? -1e-6f : 1e-6f;
            wrf(w, d, vx + vw / 2 + o[0] / o[3] * sxs);
            wrf(w, d + 4, vy + vh / 2 - o[1] / o[3] * sys);
            wrf(w, d + 8, o[2] / o[3]);
            wrf(w, d + 12, 1.f / o[3]);
        }
        if (op == 0) {                        /* TRANSFORMLIGHT: D3DVERTEX x y z nx ny nz tu tv */
            float n[3], t[3], l;
            n[0] = rdf(w, s + 12); n[1] = rdf(w, s + 16); n[2] = rdf(w, s + 20);
            for (k = 0; k < 3; k++) t[k] = n[0] * g_mw.m[k] + n[1] * g_mw.m[4 + k] + n[2] * g_mw.m[8 + k];
            l = sqrtf(t[0] * t[0] + t[1] * t[1] + t[2] * t[2]);
            if (l > 0) { t[0] /= l; t[1] /= l; t[2] /= l; }
            WR32(d + 16, (ops & 16u) ? 0xFFFFFFFFu : light_vertex(w, vp, t));   /* D3DPROCESSVERTICES_NOCOLOR */
            WR32(d + 20, 0xFF000000u);
        } else {                              /* TRANSFORM: D3DLVERTEX x y z reserved color specular tu tv */
            WR32(d + 16, RD32(s + 16)); WR32(d + 20, RD32(s + 20));
        }
        WR32(d + 24, RD32(s + 24)); WR32(d + 28, RD32(s + 28));
    }
}
static int tex_load_surfaces(qwin *w, uint32_t dst, uint32_t src);
FN(lg_Execute) {                            /* (this, execute buffer, viewport, flags) */
    uint32_t eb = a[1], vp = a[2], dev = a[0], data, verts, nverts, p, end, args[8];
    if (!eb || !vp) return E_FAIL_;
    data = RD32(eb + 8);
    verts = data + RD32(eb + 16); nverts = RD32(eb + 20);
    p = data + RD32(eb + 24); end = p + RD32(eb + 28);
    if (!grow(w, &g_tl, &g_tl_cap, (nverts + 16u) * 32u)) return E_FAIL_;
    g_vp_current = vp; lg_apply_viewport(w, vp);
    while (p + 4 <= end) {
        uint32_t op = x86_rd8(C, p), sz = x86_rd8(C, p + 1), n = x86_rd16(C, p + 2), body = p + 4, i;
        uint32_t here = p;
        p = body + sz * n;
        switch (op) {
        case 3: {                             /* D3DOP_TRIANGLE: D3DTRIANGLE {v1 v2 v3 flags} */
            if (!n || !grow(w, &g_ix, &g_ix_cap, n * 6u + 16u)) break;
            for (i = 0; i < n; i++) {
                x86_wr16(C, g_ix + i * 6u, x86_rd16(C, body + i * sz));
                x86_wr16(C, g_ix + i * 6u + 2, x86_rd16(C, body + i * sz + 2));
                x86_wr16(C, g_ix + i * 6u + 4, x86_rd16(C, body + i * sz + 4));
            }
            args[0] = dev; args[1] = 4; args[2] = 3; args[3] = g_tl; args[4] = nverts; args[5] = g_ix; args[6] = n * 3u; args[7] = 0;
            call_host(w, LG("DrawIndexed2"), 8, args);
            break; }
        case 4:                               /* D3DOP_MATRIXLOAD {dest, src} */
            for (i = 0; i < n; i++) { uint32_t q = body + i * sz, d = RD32(q), sr = RD32(q + 4); if (d && sr) { m44 m = m_read(w, sr); m_write(w, d, &m); } }
            break;
        case 5:                               /* D3DOP_MATRIXMULTIPLY {dest, src1, src2} */
            for (i = 0; i < n; i++) {
                uint32_t q = body + i * sz, d = RD32(q), s1 = RD32(q + 4), s2 = RD32(q + 8);
                if (d && s1 && s2) { m44 x = m_read(w, s1), y = m_read(w, s2), r = m_mul(&x, &y); m_write(w, d, &r); }
            }
            break;
        case 6:                               /* D3DOP_STATETRANSFORM {WORLD 1 VIEW 2 PROJECTION 3, matrix handle} */
            for (i = 0; i < n; i++) {
                uint32_t q = body + i * sz, t = RD32(q), h = RD32(q + 4);
                if (!h) continue;
                if (t == 1) g_mw = m_read(w, h); else if (t == 2) g_mv = m_read(w, h); else if (t == 3) g_mp = m_read(w, h);
            }
            break;
        case 7:                               /* D3DOP_STATELIGHT {MATERIAL 1, AMBIENT 2 ...} */
            for (i = 0; i < n; i++) { uint32_t q = body + i * sz, t = RD32(q), v = RD32(q + 4); if (t == 1) g_x_material = v; else if (t == 2) g_x_ambient = v; }
            break;
        case 8:                               /* D3DOP_STATERENDER: render states, as SetRenderState */
            for (i = 0; i < n; i++) { args[0] = dev; args[1] = RD32(body + i * sz); args[2] = RD32(body + i * sz + 4); call_host(w, LG("SetRenderState"), 3, args); }
            break;
        case 9:                               /* D3DOP_PROCESSVERTICES {flags, WORD start, WORD dest, count, reserved} */
            for (i = 0; i < n; i++) {
                uint32_t q = body + i * sz;
                uint32_t dest = x86_rd16(C, q + 6), cnt = RD32(q + 8);
                if (!grow(w, &g_tl, &g_tl_cap, (dest + cnt + 16u) * 32u)) break;
                if (dest + cnt > nverts) nverts = dest + cnt;
                process_vertices(w, vp, verts, RD32(q), x86_rd16(C, q + 4), dest, cnt, RD32(eb + 20));
            }
            break;
        case 10:                              /* D3DOP_TEXTURELOAD {dest handle, src handle}: handles are surfaces */
            for (i = 0; i < n; i++) tex_load_surfaces(w, RD32(body + i * sz), RD32(body + i * sz + 4));
            break;
        case 11: return DD_OK;                /* D3DOP_EXIT */
        case 12: {                            /* D3DOP_BRANCHFORWARD {mask, value, negate, offset}: the status is 0 */
            uint32_t q = body, take = ((0u & RD32(q)) == RD32(q + 4)) != (RD32(q + 8) != 0);
            if (take) { if (!RD32(q + 12)) return DD_OK; p = here + RD32(q + 12); }
            break; }
        default: break;                       /* POINT, LINE, SPAN, SETSTATUS */
        }
        if (!sz && !n && op != 12) p = here + 4;
    }
    return DD_OK;
}
/* HLE table entries for the vtable slots ("ddraw", "IDirectDraw::CreateSurface" ...) */

#define VD(n, c) VG(n, lg_ok, c)
#define LG_COM VG("QueryInterface", lg_QI, 3), VG("AddRef", lg_AddRef, 1), VG("Release", lg_Release, 1)
static const vslot vt_d3d2[] = { LG_COM, VG("EnumDevices", lg_EnumDevices23, 3), VG("CreateLight", lg_CreateLight, 3), VG("CreateMaterial", lg_CreateMaterial, 3),
    VG("CreateViewport", lg_CreateViewport, 3), VG("FindDevice", lg_FindDevice, 3), VG("CreateDevice", lg_CreateDevice2, 4), { NULL, NULL, 0, NULL } };
static const vslot vt_d3d3[] = { LG_COM, VG("EnumDevices", lg_EnumDevices23, 3), VG("CreateLight", lg_CreateLight, 3), VG("CreateMaterial", lg_CreateMaterial, 3),
    VG("CreateViewport", lg_CreateViewport, 3), VG("FindDevice", lg_FindDevice, 3), VG("CreateDevice", lg_CreateDevice3, 5), VG("CreateVertexBuffer", lg_CreateVertexBuffer, 5),
    VG("EnumZBufferFormats", lg_EnumZBufferFormats, 4), VD("EvictManagedTextures", 1), { NULL, NULL, 0, NULL } };
static const vslot vt_d3d7[] = { LG_COM, VG("EnumDevices", lg_EnumDevices7, 3), VG("CreateDevice", lg_CreateDevice7, 4), VG("CreateVertexBuffer", lg_CreateVertexBuffer, 4),
    VG("EnumZBufferFormats", lg_EnumZBufferFormats, 4), VD("EvictManagedTextures", 1), { NULL, NULL, 0, NULL } };
static const vslot vt_dev2[] = { LG_COM, VG("GetCaps", lg_Dev_GetCaps23, 3), VD("SwapTextureHandles", 3), VD("GetStats", 2), VD("AddViewport", 2), VD("DeleteViewport", 2),
    VD("NextViewport", 4), VG("EnumTextureFormats", lg_EnumTextureFormatsDesc, 3), VH("BeginScene", LG("Scene"), 1), VH("EndScene", LG("Scene"), 1), VG("GetDirect3D", lg_Dev_GetDirect3D, 2),
    VG("SetCurrentViewport", lg_Dev_SetCurrentViewport, 2), VG("GetCurrentViewport", lg_Dev_GetCurrentViewport, 2), VD("SetRenderTarget", 3), VG("GetRenderTarget", lg_Dev_GetRenderTarget, 2),
    VD("Begin", 4), VD("BeginIndexed", 6), VD("Vertex", 2), VD("Index", 2), VD("End", 2), VH("GetRenderState", LG("GetRenderState"), 3), VH("SetRenderState", LG("SetRenderState"), 3),
    VD("GetLightState", 3), VD("SetLightState", 3), VH("SetTransform", LG("SetTransform"), 3), VH("GetTransform", LG("GetTransform"), 3), VD("MultiplyTransform", 3),
    VH("DrawPrimitive", LG("Draw2"), 6), VH("DrawIndexedPrimitive", LG("DrawIndexed2"), 8), VD("SetClipStatus", 2), VD("GetClipStatus", 2), { NULL, NULL, 0, NULL } };
static const vslot vt_dev3[] = { LG_COM, VG("GetCaps", lg_Dev_GetCaps23, 3), VD("GetStats", 2), VD("AddViewport", 2), VD("DeleteViewport", 2), VD("NextViewport", 4),
    VG("EnumTextureFormats", lg_EnumTextureFormatsPF, 3), VH("BeginScene", LG("Scene"), 1), VH("EndScene", LG("Scene"), 1), VG("GetDirect3D", lg_Dev_GetDirect3D, 2),
    VG("SetCurrentViewport", lg_Dev_SetCurrentViewport, 2), VG("GetCurrentViewport", lg_Dev_GetCurrentViewport, 2), VD("SetRenderTarget", 3), VG("GetRenderTarget", lg_Dev_GetRenderTarget, 2),
    VD("Begin", 4), VD("BeginIndexed", 6), VD("Vertex", 2), VD("Index", 2), VD("End", 2), VH("GetRenderState", LG("GetRenderState"), 3), VH("SetRenderState", LG("SetRenderState"), 3),
    VD("GetLightState", 3), VD("SetLightState", 3), VH("SetTransform", LG("SetTransform"), 3), VH("GetTransform", LG("GetTransform"), 3), VD("MultiplyTransform", 3),
    VH("DrawPrimitive", LG("DrawFVF"), 6), VH("DrawIndexedPrimitive", LG("DrawIndexedFVF"), 8), VD("SetClipStatus", 2), VD("GetClipStatus", 2),
    VD("DrawPrimitiveStrided", 6), VD("DrawIndexedPrimitiveStrided", 8), VH("DrawPrimitiveVB", LG("DrawVB"), 6), VH("DrawIndexedPrimitiveVB", LG("DrawIndexedVB3"), 6),
    VD("ComputeSphereVisibility", 6), VD("GetTexture", 3), VH("SetTexture", LG("SetTexture3"), 3), VD("GetTextureStageState", 4), VH("SetTextureStageState", LG("TextureStage"), 4),
    VD("ValidateDevice", 2), { NULL, NULL, 0, NULL } };
static const vslot vt_dev7[] = { LG_COM, VD("GetCaps", 2), VG("EnumTextureFormats", lg_EnumTextureFormatsPF, 3), VH("BeginScene", LG("Scene"), 1), VH("EndScene", LG("Scene"), 1),
    VG("GetDirect3D", lg_Dev_GetDirect3D, 2), VD("SetRenderTarget", 3), VG("GetRenderTarget", lg_Dev_GetRenderTarget, 2), VH("Clear", LG("Clear"), 7), VH("SetTransform", LG("SetTransform"), 3), VH("GetTransform", LG("GetTransform"), 3),
    VG("SetViewport", lg_Dev7_SetViewport, 2), VD("MultiplyTransform", 3), VD("GetViewport", 2), VH("SetMaterial", LG("Material"), 2), VD("GetMaterial", 2), VH("SetLight", LG("Light"), 3), VD("GetLight", 3),
    VH("SetRenderState", LG("SetRenderState"), 3), VH("GetRenderState", LG("GetRenderState"), 3), VD("BeginStateBlock", 1), VD("EndStateBlock", 2), VD("PreLoad", 2),
    VH("DrawPrimitive", LG("DrawFVF"), 6), VH("DrawIndexedPrimitive", LG("DrawIndexedFVF"), 8), VD("SetClipStatus", 2), VD("GetClipStatus", 2),
    VD("DrawPrimitiveStrided", 6), VD("DrawIndexedPrimitiveStrided", 8), VH("DrawPrimitiveVB", LG("DrawVB"), 6), VH("DrawIndexedPrimitiveVB", LG("DrawIndexedVB7"), 8),
    VD("ComputeSphereVisibility", 6), VD("GetTexture", 3), VH("SetTexture", LG("SetTexture7"), 3), VD("GetTextureStageState", 4), VH("SetTextureStageState", LG("TextureStage"), 4),
    VD("ValidateDevice", 2), VD("ApplyStateBlock", 2), VD("CaptureStateBlock", 2), VD("DeleteStateBlock", 2), VD("CreateStateBlock", 3), VD("Load", 6), VH("LightEnable", LG("LightEnable"), 3),
    VD("GetLightEnable", 3), VD("SetClipPlane", 3), VD("GetClipPlane", 3), VD("GetInfo", 4), { NULL, NULL, 0, NULL } };
static const vslot vt_vp3[] = { LG_COM, VD("Initialize", 2), VG("GetViewport", lg_VP_GetViewport, 2), VG("SetViewport", lg_VP_SetViewport, 2), VD("TransformVertices", 5), VD("LightElements", 3),
    VG("SetBackground", lg_VP_SetBackground, 2), VD("GetBackground", 3), VD("SetBackgroundDepth", 2), VD("GetBackgroundDepth", 3), VG("Clear", lg_VP_Clear, 4), VG("AddLight", lg_VP_AddLight, 2), VG("DeleteLight", lg_VP_DeleteLight, 2),
    VD("NextLight", 4), VG("GetViewport2", lg_VP_GetViewport, 2), VG("SetViewport2", lg_VP_SetViewport2, 2), VD("SetBackgroundDepth2", 2), VD("GetBackgroundDepth2", 3), VG("Clear2", lg_VP_Clear2, 7), { NULL, NULL, 0, NULL } };
static const vslot vt_mat3[] = { LG_COM, VG("SetMaterial", lg_Mat_SetMaterial, 2), VD("GetMaterial", 2), VG("GetHandle", lg_Mat_GetHandle, 3), { NULL, NULL, 0, NULL } };
static const vslot vt_tex2[] = { LG_COM, VG("GetHandle", lg_Tex_GetHandle, 3), VD("PaletteChanged", 3), VG("Load", lg_Tex_Load, 2), { NULL, NULL, 0, NULL } };
static const vslot vt_vb7[] = { LG_COM, VG("Lock", lg_VB_Lock, 4), VD("Unlock", 1), VH("ProcessVertices", LG("ProcessVertices"), 8), VG("GetVertexBufferDesc", lg_VB_GetDesc, 2), VD("Optimize", 3), VD("ProcessVerticesStrided", 8), { NULL, NULL, 0, NULL } };
static const vslot vt_light[] = { LG_COM, VD("Initialize", 2), VG("SetLight", lg_Light_SetLight, 2), VG("GetLight", lg_Light_GetLight, 2), { NULL, NULL, 0, NULL } };
/* DirectX 3 */
static const vslot vt_d3d1[] = { LG_COM, VD("Initialize", 2), VG("EnumDevices", lg_EnumDevices23, 3), VG("CreateLight", lg_CreateLight, 3), VG("CreateMaterial", lg_CreateMaterial1, 3),
    VG("CreateViewport", lg_CreateViewport, 3), VG("FindDevice", lg_FindDevice, 3), { NULL, NULL, 0, NULL } };
static const vslot vt_dev1[] = { LG_COM, VD("Initialize", 3), VG("GetCaps", lg_Dev_GetCaps23, 3), VD("SwapTextureHandles", 3), VG("CreateExecuteBuffer", lg_CreateExecuteBuffer, 4),
    VD("GetStats", 2), VG("Execute", lg_Execute, 4), VD("AddViewport", 2), VD("DeleteViewport", 2), VD("NextViewport", 4), VD("Pick", 5), VD("GetPickRecords", 3),
    VG("EnumTextureFormats", lg_EnumTextureFormatsDesc, 3), VG("CreateMatrix", lg_CreateMatrix, 2), VG("SetMatrix", lg_SetMatrix, 3), VG("GetMatrix", lg_GetMatrix, 3),
    VG("DeleteMatrix", lg_DeleteMatrix, 2), VH("BeginScene", LG("Scene"), 1), VH("EndScene", LG("Scene"), 1), VG("GetDirect3D", lg_Dev_GetDirect3D, 2), { NULL, NULL, 0, NULL } };
static const vslot vt_exec[] = { LG_COM, VD("Initialize", 3), VG("Lock", lg_EB_Lock, 2), VD("Unlock", 1), VG("SetExecuteData", lg_EB_SetExecuteData, 2),
    VG("GetExecuteData", lg_EB_GetExecuteData, 2), VD("Validate", 4), VD("Optimize", 2), { NULL, NULL, 0, NULL } };
static const vslot vt_mat1[] = { LG_COM, VD("Initialize", 2), VG("SetMaterial", lg_Mat_SetMaterial, 2), VD("GetMaterial", 2), VG("GetHandle", lg_Mat_GetHandle, 3),
    VD("Reserve", 1), VD("Unreserve", 1), { NULL, NULL, 0, NULL } };
static const vslot vt_tex1[] = { LG_COM, VD("Initialize", 3), VG("GetHandle", lg_Tex_GetHandle, 3), VD("PaletteChanged", 3), VG("Load", lg_Tex_Load, 2), VD("Unload", 1), { NULL, NULL, 0, NULL } };
/* DirectMusic, for programs that only look for it: 3DMark2001 (like the DirectX SDK's
   GetDXVersion) takes a CoCreateInstance of CLSID_DirectMusic as the sign of DirectX 6.1 and stops
   counting without it. The object answers QueryInterface with itself and every method with E_NOTIMPL. */
#define VT_DMUSIC 26
FN(dm_QI) { uint32_t r = RD32(a[0] + 4) + 1; (void)w; WR32(a[0] + 4, r); if (a[2]) WR32(a[2], a[0]); return 0; }
FN(dm_notimpl) { UNUSED; return 0x80004001u; }
#define DM(n, c) VG(n, dm_notimpl, c)
static const vslot vt_dmusic[] = { VG("QueryInterface", dm_QI, 3), VG("AddRef", lg_AddRef, 1), VG("Release", lg_Release, 1),
    DM("EnumPort", 3), DM("CreateMusicBuffer", 4), DM("CreatePort", 4), DM("EnumMasterClock", 3), DM("GetMasterClock", 3),
    DM("SetMasterClock", 2), DM("Activate", 2), DM("GetDefaultPort", 2), DM("SetDirectSound", 3), DM("SetExternalMasterClock", 2),
    { NULL, NULL, 0, NULL } };
/* IDirectMusicPerformance8, for programs that open DirectMusic at start and give up on sound when
   that fails: GameMaker 8.1 calls InitAudio and reports "No sound device detected" otherwise
   (Undertale). The performance plays nothing; methods that would hand out objects fail. */
#define VT_DMPERF 31
FN(dm_ok) { UNUSED; return 0; }
FN(dm_false) { UNUSED; return 1; }
FN(dm_fail) { UNUSED; return 0x80004005u; }
FN(dmp_InitAudio) {        /* (this, IDirectMusic **, IDirectSound **, hwnd, pathtype, pchannels, flags, params) */
    if (a[1] && !RD32(a[1])) WR32(a[1], com_new(w, VT_DMUSIC, 0));
    if (a[2] && !RD32(a[2])) WR32(a[2], 0);
    if (w->verbose) qw_log(w, "IDirectMusicPerformance8::InitAudio: a stand-in, plays nothing");
    return 0;
}
FN(dmp_GetTime) { UNUSED; if (a[1]) { WR32(a[1], 0); WR32(a[1] + 4, 0); } if (a[2]) WR32(a[2], 0); return 0; }
FN(dmp_GetGlobalParam) { uint32_t i; UNUSED; if (a[2]) for (i = 0; i < a[3]; i++) x86_wr8(C, a[2] + i, 0); return 0; }
FN(dmp_GetU32) { UNUSED; if (a[1]) WR32(a[1], 0); return 0; }
FN(dmp_Init) { UNUSED; if (a[1] && !RD32(a[1])) WR32(a[1], com_new(w, VT_DMUSIC, 0)); return 0; }
static const vslot vt_dmperf[] = { VG("QueryInterface", dm_QI, 3), VG("AddRef", lg_AddRef, 1), VG("Release", lg_Release, 1),
    VG("Init", dmp_Init, 4), VG("PlaySegment", dm_fail, 5), VG("Stop", dm_ok, 5), VG("GetSegmentState", dm_fail, 3),
    VG("SetPrepareTime", dm_ok, 2), VG("GetPrepareTime", dmp_GetU32, 2), VG("SetBumperLength", dm_ok, 2), VG("GetBumperLength", dmp_GetU32, 2),
    VG("SendPMsg", dm_fail, 2), VG("MusicToReferenceTime", dm_fail, 3), VG("ReferenceToMusicTime", dm_fail, 4), VG("IsPlaying", dm_false, 3),
    VG("GetTime", dmp_GetTime, 3), VG("AllocPMsg", dm_fail, 3), VG("FreePMsg", dm_ok, 2), VG("GetGraph", dm_fail, 2), VG("SetGraph", dm_ok, 2),
    VG("SetNotificationHandle", dm_ok, 4), VG("GetNotificationPMsg", dm_false, 2), VG("AddNotificationType", dm_ok, 2), VG("RemoveNotificationType", dm_ok, 2),
    VG("AddPort", dm_ok, 2), VG("RemovePort", dm_ok, 2), VG("AssignPChannelBlock", dm_ok, 4), VG("AssignPChannel", dm_ok, 5),
    VG("PChannelInfo", dm_fail, 5), VG("DownloadInstrument", dm_fail, 6), VG("Invalidate", dm_ok, 3), VG("GetParam", dm_fail, 7),
    VG("SetParam", dm_ok, 6), VG("GetGlobalParam", dmp_GetGlobalParam, 4), VG("SetGlobalParam", dm_ok, 4), VG("GetLatencyTime", dmp_GetTime, 2),
    VG("GetQueueTime", dmp_GetTime, 2), VG("AdjustTime", dm_ok, 3), VG("CloseDown", dm_ok, 1), VG("GetResolvedTime", dm_fail, 5),
    VG("MIDIToMusic", dm_fail, 5), VG("MusicToMIDI", dm_fail, 6), VG("TimeToRhythm", dm_fail, 6), VG("RhythmToTime", dm_fail, 6),
    VG("InitAudio", dmp_InitAudio, 8), VG("PlaySegmentEx", dm_fail, 10), VG("StopEx", dm_ok, 5), VG("ClonePMsg", dm_fail, 3),
    VG("CreateAudioPath", dm_fail, 5), VG("CreateStandardAudioPath", dm_fail, 5), VG("SetDefaultAudioPath", dm_ok, 2), VG("GetDefaultAudioPath", dm_fail, 2),
    VG("GetParamEx", dm_fail, 8), VG("SetParamEx", dm_ok, 7),
    { NULL, NULL, 0, NULL } };
/* IDirectMusicLoader8 beside it: no music is found, so loading fails and nothing plays */
#define VT_DMLOAD 32
static const vslot vt_dmload[] = { VG("QueryInterface", dm_QI, 3), VG("AddRef", lg_AddRef, 1), VG("Release", lg_Release, 1),
    VG("GetObject", dm_fail, 4), VG("SetObject", dm_ok, 2), VG("SetSearchDirectory", dm_ok, 4), VG("ScanDirectory", dm_false, 4),
    VG("CacheObject", dm_ok, 2), VG("ReleaseObject", dm_ok, 2), VG("ClearCache", dm_ok, 2), VG("EnableCache", dm_ok, 3),
    VG("EnumObject", dm_false, 4), VG("CollectGarbage", dm_ok, 1), VG("ReleaseObjectByUnknown", dm_ok, 2),
    VG("LoadObjectFromFile", dm_fail, 5),
    { NULL, NULL, 0, NULL } };
#define VMAX 60
#define NIFACES 33
_Static_assert(NIFACES <= (int)(sizeof g_vt / sizeof g_vt[0]), "g_vt is too small");
static qhle g_slots[NIFACES][VMAX];
static const struct { const vslot *t; const char *dll, *iface; } g_ifaces[NIFACES] = {
    { vt_dd, "ddraw", "IDirectDraw" }, { vt_dd2, "ddraw", "IDirectDraw2" }, { vt_surf, "ddraw", "IDirectDrawSurface" },
    { vt_pal, "ddraw", "IDirectDrawPalette" }, { vt_clip, "ddraw", "IDirectDrawClipper" }, { vt_ds, "dsound", "IDirectSound" },
    { vt_dsb, "dsound", "IDirectSoundBuffer" }, { vt_di, "dinput", "IDirectInputA" }, { vt_did, "dinput", "IDirectInputDeviceA" },
    { vt_d3d2, "ddraw", "IDirect3D2" }, { vt_d3d3, "ddraw", "IDirect3D3" }, { vt_d3d7, "ddraw", "IDirect3D7" },
    { vt_dev2, "ddraw", "IDirect3DDevice2" }, { vt_dev3, "ddraw", "IDirect3DDevice3" }, { vt_dev7, "ddraw", "IDirect3DDevice7" },
    { vt_vp3, "ddraw", "IDirect3DViewport3" }, { vt_mat3, "ddraw", "IDirect3DMaterial3" }, { vt_tex2, "ddraw", "IDirect3DTexture2" },
    { vt_vb7, "ddraw", "IDirect3DVertexBuffer7" }, { vt_light, "ddraw", "IDirect3DLight" },
    { vt_b3d, "dsound", "IDirectSound3DBuffer" },                    /* index VT_B3D */
    { vt_d3d1, "ddraw", "IDirect3D" }, { vt_dev1, "ddraw", "IDirect3DDevice" }, { vt_exec, "ddraw", "IDirect3DExecuteBuffer" },
    { vt_mat1, "ddraw", "IDirect3DMaterial" }, { vt_tex1, "ddraw", "IDirect3DTexture" },
    { vt_dmusic, "dmusic", "IDirectMusic" },                        /* index VT_DMUSIC */
    { vt_di8, "dinput8", "IDirectInput8A" },                        /* index VT_DI8 */
    { vt_l3d, "dsound", "IDirectSound3DListener" },                 /* index VT_L3D */
    { vt_gamma, "ddraw", "IDirectDrawGammaControl" },               /* index VT_GAMMA */
    { vt_dsn, "dsound", "IDirectSoundNotify" },                     /* index VT_DSN */
    { vt_dmperf, "dmusic", "IDirectMusicPerformance8" },            /* index VT_DMPERF */
    { vt_dmload, "dmusic", "IDirectMusicLoader8" }                  /* index VT_DMLOAD */
};
static char g_names[NIFACES][VMAX][64];
extern const char *qw_cur_api;
static uint32_t dx_unimpl(qwin *w, uint32_t *a) { (void)a; qw_log(w, "DirectX method not implemented: %s", qw_cur_api ? qw_cur_api : "?"); return E_FAIL_; }

/* build the guest vtables on first use */
static void dx_init(qwin *w)
{
    static int done;
    int i, k;
    if (done) return;
    done = 1;
    for (i = 0; i < NIFACES; i++) {
        int n = 0;
        while (g_ifaces[i].t[n].name) n++;
        g_vt[i] = qw_alloc(w, (uint32_t)n * 4u);
        for (k = 0; k < n && k < VMAX; k++) {
            const vslot *v = &g_ifaces[i].t[k];
            snprintf(g_names[i][k], sizeof(g_names[i][k]), "%s::%s", g_ifaces[i].iface, v->name);
            /* methods without an implementation report their name when called */
            g_slots[i][k].dll = g_ifaces[i].dll; g_slots[i][k].name = g_names[i][k]; g_slots[i][k].nargs = v->nargs;
            g_slots[i][k].fn = v->fn ? v->fn : dx_unimpl;
            WR32(g_vt[i] + (uint32_t)k * 4u, v->host ? qw_thunk(w, "d3dhost", v->host) : qw_thunk(w, g_ifaces[i].dll, g_names[i][k]));
        }
    }
}
const qhle *qw_find_dx(const char *name)
{
    int i, k;
    for (i = 0; i < NIFACES; i++) for (k = 0; k < VMAX && g_slots[i][k].name; k++) if (!strcmp(g_slots[i][k].name, name)) return &g_slots[i][k];
    return NULL;
}
FN(x_DirectDrawCreate_init) { dx_init(w); return x_DirectDrawCreate(w, a); }
/* CoCreateInstance (clsid, outer, context, iid, ppv) for the DirectX classes: Final Reality and
 * other DirectX 3-5 programs create DirectDraw that way (then call Initialize, which is DD_OK).
 * Returns REGDB_E_CLASSNOTREG for any other class. */
uint32_t qw_dx_cocreate(qwin *w, uint32_t *a)
{
    uint32_t tmp, c[3], q[3], r;
    int dd = guid_is(w, a[0], 0xD7B70EE0u) || guid_is(w, a[0], 0x3C305196u), ds = guid_is(w, a[0], 0x47D4D946u) || guid_is(w, a[0], 0x3901CC3Fu);   /* CLSID_DirectDraw(7), CLSID_DirectSound(8) */
    if (a[4]) WR32(a[4], 0);
    if (guid_is(w, a[0], 0x636B9F10u)) {                       /* CLSID_DirectMusic */
        dx_init(w);
        if (a[4]) WR32(a[4], com_new(w, VT_DMUSIC, 0));
        if (w->verbose) qw_log(w, "CoCreateInstance(CLSID_DirectMusic): a stand-in");
        return DD_OK;
    }
    if (guid_is(w, a[0], 0xD2AC2881u) || guid_is(w, a[0], 0xD2AC2892u)) {   /* CLSID_DirectMusicPerformance, -Loader */
        dx_init(w);
        if (a[4]) WR32(a[4], com_new(w, RD32(a[0]) == 0xD2AC2881u ? VT_DMPERF : VT_DMLOAD, 0));
        if (w->verbose) qw_log(w, "CoCreateInstance(CLSID_DirectMusic%s): a stand-in", RD32(a[0]) == 0xD2AC2881u ? "Performance" : "Loader");
        return DD_OK;
    }
    if (guid_is(w, a[0], 0x25E609E0u) || guid_is(w, a[0], 0x25E609E4u)) {   /* CLSID_DirectInput(8) */
        uint32_t d[5];
        dx_init(w);
        d[0] = 0; d[1] = 0x0700; d[4] = 0;
        if (guid_is(w, a[0], 0x25E609E4u)) { d[2] = a[3]; d[3] = a[4]; r = x_DirectInput8Create(w, d); }   /* (hinst, ver, iid, pp, outer) */
        else { d[2] = a[4]; d[3] = 0; r = x_DirectInputCreateA(w, d); }                                   /* (hinst, ver, pp, outer) */
        if (w->verbose) qw_log(w, "CoCreateInstance(CLSID_DirectInput) -> %08x (Initialize follows)", r);
        return r;
    }
    if (guid_is(w, a[0], 0x00021401u)) {                       /* CLSID_ShellLink */
        extern uint32_t qw_shelllink_new(qwin *w, uint32_t iid, uint32_t ppv);
        return qw_shelllink_new(w, a[3], a[4]);
    }
    if (!dd && !ds) {
        if (w->verbose && a[0]) qw_log(w, "CoCreateInstance: class %08x-%04x-%04x not registered", RD32(a[0]), x86_rd16(C, a[0] + 4), x86_rd16(C, a[0] + 6));
        return 0x80040154u;
    }
    dx_init(w);
    tmp = qw_alloc(w, 4);
    c[0] = 0; c[1] = tmp; c[2] = 0;
    r = dd ? x_DirectDrawCreate(w, c) : x_DirectSoundCreate(w, c);
    if (r != DD_OK) return r;
    if (ds) { WR32(a[4], RD32(tmp)); return DD_OK; }   /* IDirectSound: the one interface */
    q[0] = RD32(tmp); q[1] = a[3]; q[2] = a[4];
    r = dd_QueryInterface(w, q);
    if (w->verbose) qw_log(w, "CoCreateInstance(CLSID_DirectDraw) -> %08x", r);
    return r;
}
FN(x_DirectSoundCreate_init) { dx_init(w); return x_DirectSoundCreate(w, a); }
FN(x_DirectInputCreateA_init) { dx_init(w); return x_DirectInputCreateA(w, a); }
FN(x_DirectInputCreateEx_init) { dx_init(w); return x_DirectInputCreateEx(w, a); }
FN(x_DirectInput8Create_init) { dx_init(w); return x_DirectInput8Create(w, a); }

static uint32_t x_DirectDrawCreateClipper_init(qwin *w, uint32_t *a)
{
    int i;
    dx_init(w);
    i = obj_new(w, OB_CLIP, VT_CLIP);
    if (i < 0) return E_FAIL_;
    WR32(a[1], DXO(i).guest);
    return DD_OK;
}
/* (guid, pp, iid, outer): the object has every method of IDirectDraw7 */
static uint32_t x_DirectDrawCreateEx_init(qwin *w, uint32_t *a)
{
    uint32_t r, g;
    int i;
    dx_init(w);
    r = x_DirectDrawCreate(w, a);
    if (r != DD_OK) return r;
    g = RD32(a[1]);
    i = (int)RD32(g + 4);
    WR32(g, g_vt[VT_DD2]);
    WR32(g + 8, DD_VER_TAG | 7u);                 /* DirectDrawCreateEx: IDirectDraw7 */
    (void)i;
    return DD_OK;
}
/* callback(guid, desc, name, ctx, hmonitor) */
static uint32_t x_DirectDrawEnumerateExA(qwin *w, uint32_t *a)
{
    uint32_t args[5];
    int ok;
    dx_init(w);
    args[0] = 0; dd_enum_strs(w, &args[1], &args[2], 0); args[3] = a[1]; args[4] = 0;
    x86_call(C, a[0], 5, args, &ok);
    return DD_OK;
}
const qhle qw_dx[] = {
    { "ddraw", "DirectDrawCreateEx", 4, x_DirectDrawCreateEx_init }, { "ddraw", "DirectDrawEnumerateExA", 3, x_DirectDrawEnumerateExA },
    { "ddraw", "DirectDrawCreateClipper", 3, x_DirectDrawCreateClipper_init },
    { "ddraw", "DirectDrawCreate", 3, x_DirectDrawCreate_init }, { "ddraw", "DirectDrawEnumerateA", 2, x_DirectDrawEnumerateA },
    { "ddraw", "DirectDrawEnumerateW", 2, x_DirectDrawEnumerateW },
    { "dsound", "DirectSoundCreate", 3, x_DirectSoundCreate_init }, { "dsound", "DirectSoundEnumerateA", 2, x_DirectSoundEnumerateA }, { "dsound", "DirectSoundEnumerateW", 2, x_DirectSoundEnumerateW },
    { "dsound", "#1", 3, x_DirectSoundCreate_init }, { "dsound", "DirectSoundCreate8", 3, x_DirectSoundCreate_init }, { "dsound", "#11", 3, x_DirectSoundCreate_init }, { "dsound", "#2", 2, x_DirectSoundEnumerateA },
    { "dsound", "DirectSoundCaptureCreate", 3, x_DirectSoundCaptureCreate }, { "dsound", "DirectSoundCaptureCreate8", 3, x_DirectSoundCaptureCreate },
    { "dsound", "GetDeviceID", 2, x_DirectSoundGetDeviceID }, { "dsound", "#9", 2, x_DirectSoundGetDeviceID },
    { "dsound", "DirectSoundCaptureEnumerateA", 2, x_DirectSoundCaptureEnumerate }, { "dsound", "DirectSoundCaptureEnumerateW", 2, x_DirectSoundCaptureEnumerate },
    { "dinput", "DirectInputCreateA", 4, x_DirectInputCreateA_init }, { "dinput", "DirectInputCreateEx", 5, x_DirectInputCreateEx_init }, { "dinput", "DirectInputCreateW", 4, x_DirectInputCreateA_init }, { "dinput8", "DirectInput8Create", 5, x_DirectInput8Create_init },
    { NULL, NULL, 0, NULL }
};
