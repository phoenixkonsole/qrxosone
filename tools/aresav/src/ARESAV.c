/* ARES AV: the antivirus of QRX OS One 64 (64-bit AROS on the 68100EC64, SMP), with the ClamAV 1.5.4
 * engine (libclamav). One borderless window in the look of the ARES AV logo, drawn into an ARGB
 * buffer and written with one WritePixelArray, as Aura and the App Store are (the drawing helpers
 * are those of tools/llama/aura/Aura.c). No toolkit: Intuition, graphics, diskfont, asl.
 *
 *   ARESAV              the window (a second start brings the running one to the front)
 *   ARESAV DAEMON       the engine without a window (Startup-Sequence, when SYS:ARES/Autostart exists)
 *   ARESAV SCAN ... | UPDATE | INFO | FILE    the shell (ares_cli.c)
 *
 * The program that has the window or runs as DAEMON owns the public port "ARES": every other
 * scan (shell, QRX Web's download check) uses its loaded engine instead of loading the signatures
 * again. With "keep ready from boot" closing the window leaves the engine loaded in the background. */
#include <exec/types.h>
#include <exec/memory.h>
#include <intuition/intuition.h>
#include <graphics/text.h>
#include <cybergraphx/cybergraphics.h>
#include <libraries/asl.h>
#include <dos/dosextens.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/diskfont.h>
#include <proto/cybergraphics.h>
#include <proto/asl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "ares_engine.h"
#include "ares_port.h"
#include "ares_logo.h"

struct Library *DiskfontBase, *CyberGfxBase, *AslBase;

#define W_DEF 700
#define H_DEF 470
static int WIN_W = W_DEF, WIN_H = H_DEF;
#define HEAD_H 58
#define NAV_W 176

static ares_prefs prefs;
static int lang_ui = 1;
#define TR(de, en) (lang_ui == 2 ? (en) : (de))

/* ------------------------------------------------------------------ UTF-8 for the Latin-1 fonts */
static void to_latin1(char *d, int cap, const char *s)
{
    int n = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p && n < cap - 4) {
        unsigned c = *p, cp;
        int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        if (len == 1) cp = c;
        else {
            int ok = 1;
            for (int i = 1; i < len; i++) if ((p[i] & 0xC0) != 0x80) ok = 0;
            if (!ok) { p++; continue; }
            cp = len == 2 ? (c & 0x1F) << 6 | (p[1] & 0x3F)
               : len == 3 ? (c & 0x0F) << 12 | (p[1] & 0x3F) << 6 | (p[2] & 0x3F)
                          : (c & 0x07) << 18 | (p[1] & 0x3F) << 12 | (p[2] & 0x3F) << 6 | (p[3] & 0x3F);
        }
        p += len;
        if (cp < 0x100) { d[n++] = (char)cp; continue; }
        const char *r = cp == 0x2013 || cp == 0x2014 ? "-" : cp == 0x2026 ? "..." : cp == 0x2022 || cp == 0x00B7 ? "\xB7" : "?";
        while (*r && n < cap - 1) d[n++] = *r++;
    }
    d[n] = 0;
}

/* ------------------------------------------------------------------ drawing into an ARGB buffer
 * (from Aura.c: alpha blending, anti-aliased rounded rectangles and discs at 1/16 pixel) */
static ULONG *cv;
static int clip_x0, clip_y0, clip_x1, clip_y1;
#define RGB(r, g, b) (((ULONG)(r) << 16) | ((ULONG)(g) << 8) | (ULONG)(b))
static inline void blend(int x, int y, ULONG c, int a)
{
    if (x < clip_x0 || y < clip_y0 || x >= clip_x1 || y >= clip_y1 || a <= 0) return;
    ULONG *d = &cv[y * WIN_W + x];
    if (a >= 255) { *d = c; return; }
    ULONG o = *d;
    int r = ((o >> 16) & 255) + ((((c >> 16) & 255) - (int)((o >> 16) & 255)) * a) / 255;
    int g = ((o >> 8) & 255) + ((((c >> 8) & 255) - (int)((o >> 8) & 255)) * a) / 255;
    int b = (o & 255) + (((c & 255) - (int)(o & 255)) * a) / 255;
    *d = RGB(r, g, b);
}
#define Q 16
static ULONG lerp(ULONG c0, ULONG c1, int t)
{
    if (t < 0) t = 0;
    if (t > 256) t = 256;
    int r = ((c0 >> 16) & 255) + (((int)((c1 >> 16) & 255) - (int)((c0 >> 16) & 255)) * t >> 8);
    int g = ((c0 >> 8) & 255) + (((int)((c1 >> 8) & 255) - (int)((c0 >> 8) & 255)) * t >> 8);
    int b = (c0 & 255) + (((int)(c1 & 255) - (int)(c0 & 255)) * t >> 8);
    return RGB(r, g, b);
}
static ULONG isqrt(ULONG v)
{
    ULONG r = 0, b = 1UL << 30;
    while (b > v) b >>= 2;
    while (b) { if (v >= r + b) { v -= r + b; r = (r >> 1) + b; } else r >>= 1; b >>= 2; }
    return r;
}
static int cov_of(int in16) { return in16 <= 0 ? 0 : in16 >= Q ? 255 : in16 * 255 / Q; }
static int rr_cov(int px, int py, int x, int y, int w, int h, int r)
{
    int X = px * Q + Q / 2, Y = py * Q + Q / 2, x0 = x * Q, y0 = y * Q, x1 = (x + w) * Q, y1 = (y + h) * Q, R = r * Q;
    int cx = X < x0 + R ? x0 + R : X > x1 - R ? x1 - R : X;
    int cy = Y < y0 + R ? y0 + R : Y > y1 - R ? y1 - R : Y;
    int in = Q;
    if (cx != X || cy != Y) {
        int dx = X - cx, dy = Y - cy;
        in = R + Q / 2 - (int)isqrt((ULONG)(dx * dx + dy * dy));
    }
    int e = X + Q / 2 - x0;
    if (x1 - (X - Q / 2) < e) e = x1 - (X - Q / 2);
    if (Y + Q / 2 - y0 < e) e = Y + Q / 2 - y0;
    if (y1 - (Y - Q / 2) < e) e = y1 - (Y - Q / 2);
    if (e < in) in = e;
    return cov_of(in);
}
#define CLAMP_Y(a, b) int ya = (a) < clip_y0 ? clip_y0 : (a), yb = (b) >= clip_y1 ? clip_y1 - 1 : (b)
#define CLAMP_X(a, b) int xa = (a) < clip_x0 ? clip_x0 : (a), xb = (b) >= clip_x1 ? clip_x1 - 1 : (b)
/* c0 -> c1: a gradient from left to right */
static void rrect(int x, int y, int w, int h, int r, ULONG c0, ULONG c1, int alpha)
{
    if (w <= 0 || h <= 0) return;
    if (r * 2 > h) r = h / 2;
    if (r * 2 > w) r = w / 2;
    CLAMP_Y(y - 1, y + h);
    CLAMP_X(x - 1, x + w);
    for (int py = ya; py <= yb; py++) {
        int inner = py > y + r && py < y + h - r - 1;
        for (int px = xa; px <= xb; px++) {
            int a = inner && px > x && px < x + w - 1 ? 255 : rr_cov(px, py, x, y, w, h, r);
            if (!a) continue;
            if (!inner && px > x + r && px < x + w - r - 1 && py > y && py < y + h - 1) a = 255;
            ULONG c = c0 == c1 ? c0 : lerp(c0, c1, (px - x) * 256 / w);
            blend(px, py, c, a * alpha / 255);
        }
    }
}
static void rect(int x, int y, int w, int h, ULONG c)
{
    CLAMP_Y(y, y + h - 1);
    CLAMP_X(x, x + w - 1);
    for (int py = ya; py <= yb; py++) { ULONG *d = &cv[py * WIN_W]; for (int px = xa; px <= xb; px++) d[px] = c; }
}
static void disc(int cx, int cy, int r, ULONG c, int alpha)     /* centre and radius in pixels */
{
    cx *= Q; cy *= Q; r *= Q;
    CLAMP_Y((cy - r) / Q - 1, (cy + r) / Q + 1);
    CLAMP_X((cx - r) / Q - 1, (cx + r) / Q + 1);
    for (int py = ya; py <= yb; py++)
        for (int px = xa; px <= xb; px++) {
            int dx = px * Q + Q / 2 - cx, dy = py * Q + Q / 2 - cy;
            int in = r + Q / 2 - (int)isqrt((ULONG)(dx * dx + dy * dy));
            if (in > 0) blend(px, py, c, cov_of(in) * alpha / 255);
        }
}
static void picture(const unsigned int *pic, int w, int h, int x, int y)
{
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            unsigned int p = pic[j * w + i];
            blend(x + i, y + j, p & 0xFFFFFF, (int)(p >> 24));
        }
}

/* ------------------------------------------------------------------ text (queued, drawn after the buffer) */
static struct Window *win;
static struct RastPort *rp;
enum { F_TITLE, F_HEAD, F_BODY, F_SMALL, F_BTN, F_BIG, F_N };
static struct TextFont *fonts[F_N];
static const struct { const char *name; UWORD size; } font_spec[F_N] = {
    { "Open Sans Bold.font", 20 }, { "Open Sans Semibold.font", 15 }, { "Open Sans Regular.font", 14 },
    { "Open Sans Regular.font", 11 }, { "Open Sans Semibold.font", 13 }, { "Open Sans Bold.font", 26 },
};
static int font_bold[F_N];         /* the fallback (topaz 8, QRX OS One 64 has no Open Sans): titles in bold */
static void open_fonts(void)
{
    for (int i = 0; i < F_N; i++) {
        if (fonts[i]) continue;
        struct TextAttr ta = { (STRPTR)font_spec[i].name, font_spec[i].size, 0, 0 };
        fonts[i] = DiskfontBase ? OpenDiskFont(&ta) : NULL;
        if (!fonts[i]) {
            struct TextAttr t8 = { (STRPTR)"topaz.font", 8, 0, 0 };
            fonts[i] = OpenFont(&t8);
            font_bold[i] = i == F_TITLE || i == F_HEAD || i == F_BIG || i == F_BTN;
        }
    }
}
static struct { ULONG rgb; LONG pen; } pens[48];
static int npens;
static LONG pen_of(ULONG rgb)
{
    for (int i = 0; i < npens; i++) if (pens[i].rgb == rgb) return pens[i].pen;
    struct ColorMap *cm = win->WScreen->ViewPort.ColorMap;
    LONG p = ObtainBestPen(cm, ((rgb >> 16) & 255) * 0x01010101UL, ((rgb >> 8) & 255) * 0x01010101UL, (rgb & 255) * 0x01010101UL,
                           OBP_Precision, PRECISION_EXACT, TAG_DONE);
    if (p < 0) p = 1;
    if (npens < 48) { pens[npens].rgb = rgb; pens[npens].pen = p; npens++; }
    return p;
}
static void free_pens(void)
{
    for (int i = 0; i < npens; i++) ReleasePen(win->WScreen->ViewPort.ColorMap, pens[i].pen);
    npens = 0;
}
static int font_h(int f) { return fonts[f]->tf_YSize; }
static int lh(int f) { return font_h(f) + 4; }
static int tw(int f, const char *utf8)
{
    char b[300]; to_latin1(b, sizeof b, utf8);
    SetFont(rp, fonts[f]);
    return TextLength(rp, (STRPTR)b, (int)strlen(b));
}
#define MAX_TEXT 220
static struct { int f, x, y, max; ULONG c; char s[160]; } texts[MAX_TEXT];
static int ntexts;
static void text(int f, int x, int y, ULONG c, const char *utf8, int max)
{
    if (ntexts >= MAX_TEXT || y + font_h(f) <= clip_y0 || y >= clip_y1) return;
    to_latin1(texts[ntexts].s, sizeof texts[ntexts].s, utf8);
    texts[ntexts].f = f; texts[ntexts].x = x; texts[ntexts].y = y; texts[ntexts].c = c; texts[ntexts].max = max;
    ntexts++;
}
/* a path that does not fit: "SYS:Apps/.../file" */
static void text_path(int f, int x, int y, ULONG c, const char *path, int max)
{
    char b[600];
    snprintf(b, sizeof b, "%s", path);
    if (tw(f, b) > max) {
        const char *tail = strrchr(path, '/');
        if (!tail) tail = strrchr(path, ':');
        const char *head_end = strchr(path, ':');
        int hl = head_end ? (int)(head_end - path + 1) : 0;
        if (tail && tail - path > hl) {
            snprintf(b, sizeof b, "%.*s...%s", hl, path, tail);
            while (tw(f, b) > max && strlen(b) > 8) memmove(b + hl + 3, b + hl + 4, strlen(b + hl + 4) + 1);
        }
    }
    text(f, x, y, c, b, max);
}
/* word wrap into width w, at most maxl lines; returns the height used */
static int text_wrap(int f, int x, int y, int w, ULONG c, const char *utf8, int maxl)
{
    char b[600];
    to_latin1(b, sizeof b, utf8);
    SetFont(rp, fonts[f]);
    const char *p = b;
    int l = 0;
    while (*p && l < maxl) {
        int n = 0, last = -1;
        while (p[n] && p[n] != '\n') {
            if (p[n] == ' ') last = n;
            if (TextLength(rp, (STRPTR)p, n + 1) > w) { if (last > 0) n = last; break; }
            n++;
        }
        if (!n) n = 1;
        if (ntexts < MAX_TEXT) {
            int k = n < (int)sizeof texts[0].s - 1 ? n : (int)sizeof texts[0].s - 1;
            memcpy(texts[ntexts].s, p, k); texts[ntexts].s[k] = 0;
            texts[ntexts].f = f; texts[ntexts].x = x; texts[ntexts].y = y + l * lh(f); texts[ntexts].c = c; texts[ntexts].max = w;
            ntexts++;
        }
        l++;
        p += n;
        while (*p == ' ' || *p == '\n') p++;
    }
    return l * lh(f);
}
static void flush_text(void)
{
    SetDrMd(rp, JAM1);
    for (int i = 0; i < ntexts; i++) {
        const char *s = texts[i].s;
        int n = (int)strlen(s);
        SetFont(rp, fonts[texts[i].f]);
        if (texts[i].max > 0) while (n > 0 && TextLength(rp, (STRPTR)s, n) > texts[i].max) n--;
        SetAPen(rp, pen_of(texts[i].c));
        Move(rp, win->BorderLeft + texts[i].x, win->BorderTop + texts[i].y + rp->TxBaseline);
        Text(rp, (STRPTR)s, n);
        if (font_bold[texts[i].f]) {        /* bold by drawing once more, a pixel to the right */
            Move(rp, win->BorderLeft + texts[i].x + 1, win->BorderTop + texts[i].y + rp->TxBaseline);
            Text(rp, (STRPTR)s, n);
        }
    }
    ntexts = 0;
}

/* ------------------------------------------------------------------ colours (the logo: navy, steel, electric blue) */
#define C_BG     RGB(7, 13, 30)
#define C_HEAD   RGB(0, 5, 28)               /* the logo's navy */
#define C_PANEL  RGB(15, 25, 50)
#define C_PANEL2 RGB(22, 36, 68)
#define C_LINE   RGB(34, 50, 86)
#define C_TEXT   RGB(226, 232, 240)
#define C_DIM    RGB(140, 156, 182)
#define C_WHITE  RGB(255, 255, 255)
#define C_ACC    RGB(29, 78, 216)
#define C_ACC2   RGB(56, 189, 248)
#define C_OK     RGB(34, 197, 94)
#define C_WARN   RGB(245, 158, 11)
#define C_BAD    RGB(239, 68, 68)

enum { A_NONE, A_VIEW, A_CLOSE, A_HIDE, A_DRAG, A_QUICK, A_FULL, A_CHOOSE, A_STOP, A_DONE, A_QUAR_FIND, A_QUAR_ALL,
       A_RESTORE, A_QDELETE, A_UPDATE, A_RELOAD, A_TOGGLE, A_DEC, A_INC, A_LANG, A_SCROLL };
static struct { int x, y, w, h, act, arg; } hits[96];
static int nhits;
static void hit(int x, int y, int w, int h, int act, int arg)
{
    if (nhits < 96) { hits[nhits].x = x; hits[nhits].y = y; hits[nhits].w = w; hits[nhits].h = h; hits[nhits].act = act; hits[nhits].arg = arg; nhits++; }
}
static int hover_act = -1, hover_arg = -1;
static int is_hover(int act, int arg) { return hover_act == act && hover_arg == arg; }
static int button(int x, int y, const char *label, int primary, int act, int arg)
{
    int w = tw(F_BTN, label) + 28, h = lh(F_BTN) + 12;
    int hv = is_hover(act, arg);
    if (primary) rrect(x, y, w, h, h / 2, hv ? RGB(37, 99, 235) : C_ACC, hv ? RGB(96, 205, 255) : C_ACC2, 255);
    else { rrect(x, y, w, h, h / 2, hv ? C_ACC2 : C_LINE, hv ? C_ACC2 : C_LINE, 255); rrect(x + 1, y + 1, w - 2, h - 2, h / 2 - 1, C_PANEL2, C_PANEL2, 255); }
    text(F_BTN, x + 14, y + 6 + 2, C_WHITE, label, 0);
    hit(x, y, w, h, act, arg);
    return w;
}
static int button_w(const char *label) { return tw(F_BTN, label) + 28; }

/* ------------------------------------------------------------------ state of the window */
enum { V_HOME, V_SCAN, V_QUAR, V_UPDATE, V_SETTINGS, V_N };
static int view = V_HOME;
static struct Task *me;
static BYTE sig_wake = -1;
static volatile int busy_tick;                /* a background job wants the window refreshed */
static int anim;                              /* stripes of the progress bar */
static char upd_status[200];
static int upd_running;
static ares_qentry quar[64];
static int nquar;
static ares_dbfile dbs[16];
static int ndbs;
static int need_reload;
static int scroll_finds, scroll_quar;
static char last_summary[160];
static long long last_time;
static char choose_root[512];
static int scan_kind;                          /* 0 quick, 1 full, 2 chosen */

static void wake(void *ud) { (void)ud; busy_tick = 1; if (me && sig_wake >= 0) Signal(me, 1UL << sig_wake); }
static void refresh_data(void)
{
    nquar = ares_quarantine_list(quar, 64);
    ndbs = ares_db_list(dbs, 16);
    last_time = ares_last_scan(last_summary, sizeof last_summary);
}
static void fmt_bytes(char *b, int n, unsigned long long v)
{
    if (v >= 1024ull * 1024 * 1024) snprintf(b, n, "%llu.%llu GB", v >> 30, ((v & ((1ull << 30) - 1)) * 10) >> 30);
    else if (v >= 1024ull * 1024) snprintf(b, n, "%llu.%llu MB", v >> 20, ((v & ((1ull << 20) - 1)) * 10) >> 20);
    else snprintf(b, n, "%llu KB", (v + 1023) >> 10);
}
static void fmt_time(char *b, int n, long long t)
{
    if (!t) { snprintf(b, n, "%s", TR("noch nie", "never")); return; }
    time_t tt = (time_t)t;
    struct tm tm; localtime_r(&tt, &tm);
    strftime(b, n, lang_ui == 2 ? "%Y-%m-%d %H:%M" : "%d.%m.%Y %H:%M", &tm);
}

/* ------------------------------------------------------------------ the frame: header and navigation */
static const char *view_name(int v)
{
    switch (v) {
    case V_HOME: return TR("Übersicht", "Overview");
    case V_SCAN: return TR("Prüfen", "Scan");
    case V_QUAR: return TR("Quarantäne", "Quarantine");
    case V_UPDATE: return TR("Updates", "Updates");
    default: return TR("Einstellungen", "Settings");
    }
}
static void nav_icon(int v, int cx, int cy, ULONG c)
{
    /* small drawn glyphs: no icon files to load */
    switch (v) {
    case V_HOME:   rrect(cx - 7, cy - 8, 14, 16, 5, c, c, 255); rrect(cx - 4, cy - 5, 8, 9, 3, C_PANEL, C_PANEL, 255); break;  /* shield */
    case V_SCAN:   disc(cx - 2, cy - 2, 6, c, 255); disc(cx - 2, cy - 2, 4, C_PANEL, 255); rrect(cx + 2, cy + 2, 6, 3, 1, c, c, 255); break;
    case V_QUAR:   rrect(cx - 7, cy - 4, 14, 11, 3, c, c, 255); rrect(cx - 4, cy - 9, 8, 8, 4, c, c, 255); rrect(cx - 2, cy - 7, 4, 5, 2, C_PANEL, C_PANEL, 255); break;
    case V_UPDATE: disc(cx, cy, 7, c, 255); disc(cx, cy, 5, C_PANEL, 255); rrect(cx - 1, cy - 9, 3, 7, 1, c, c, 255); break;
    default:       disc(cx, cy, 7, c, 255); disc(cx, cy, 3, C_PANEL, 255); break;
    }
}
static void draw_frame(void)
{
    rect(0, 0, WIN_W, WIN_H, C_BG);
    /* header: the emblem, the name, a glowing line as under the logo's lettering */
    rect(0, 0, WIN_W, HEAD_H, C_HEAD);
    picture(ares_emblem_36, ares_emblem_36_W, ares_emblem_36_H, 14, 11);
    text(F_TITLE, 60, 9, C_WHITE, "ARES AV", 0);
    char sub[80];
    snprintf(sub, sizeof sub, "%s  \xC2\xB7  ClamAV %s", TR("Antivirus für QRX OS One 64", "Antivirus for QRX OS One 64"), ares_engine_version());
    text(F_SMALL, 61, 35, C_DIM, sub, 0);
    for (int x = 0; x < WIN_W; x++) {
        int d = x - WIN_W / 2; if (d < 0) d = -d;
        int a = 255 - d * 255 / (WIN_W / 2 + 1);
        blend(x, HEAD_H - 2, C_ACC2, a); blend(x, HEAD_H - 1, C_ACC, a / 2);
    }
    /* minimise to the background and close */
    int bx = WIN_W - 76;
    disc(bx + 14, 29, 13, is_hover(A_HIDE, 0) ? C_PANEL2 : C_PANEL, 255); rect(bx + 9, 29, 11, 2, C_TEXT); hit(bx, 15, 28, 28, A_HIDE, 0);
    bx += 34;
    disc(bx + 14, 29, 13, is_hover(A_CLOSE, 0) ? C_BAD : C_PANEL, 255);
    for (int i = -4; i <= 4; i++) { rect(bx + 14 + i, 29 + i, 2, 2, C_TEXT); rect(bx + 14 + i, 29 - i, 2, 2, C_TEXT); }
    hit(bx, 15, 28, 28, A_CLOSE, 0);
    hit(0, 0, WIN_W - 84, HEAD_H, A_DRAG, 0);
    /* navigation */
    rect(0, HEAD_H, NAV_W, WIN_H - HEAD_H, C_PANEL);
    for (int v = 0; v < V_N; v++) {
        int y = HEAD_H + 16 + v * 46;
        int on = v == view, hv = is_hover(A_VIEW, v);
        if (on) rrect(10, y, NAV_W - 20, 38, 12, C_ACC, C_ACC2, 255);
        else if (hv) rrect(10, y, NAV_W - 20, 38, 12, C_PANEL2, C_PANEL2, 255);
        nav_icon(v, 34, y + 19, on ? C_WHITE : C_ACC2);
        text(F_BTN, 54, y + 11, on ? C_WHITE : C_TEXT, view_name(v), NAV_W - 64);
        if (v == V_QUAR && nquar) {
            char n[8]; snprintf(n, sizeof n, "%d", nquar);
            int w = tw(F_SMALL, n) + 12;
            rrect(NAV_W - 22 - w, y + 10, w, 18, 9, C_BAD, C_BAD, 255);
            text(F_SMALL, NAV_W - 16 - w, y + 12, C_WHITE, n, 0);
        }
        hit(10, y, NAV_W - 20, 38, A_VIEW, v);
    }
    /* the engine at the bottom of the navigation */
    int y = WIN_H - 46;
    ULONG dot = ares_eng.state == ARES_ENG_READY ? C_OK : ares_eng.state == ARES_ENG_LOADING ? C_WARN : C_BAD;
    disc(22, y + 8, 4, dot, 255);
    const char *st = ares_eng.state == ARES_ENG_READY ? TR("Engine bereit", "Engine ready")
                   : ares_eng.state == ARES_ENG_LOADING ? TR("Signaturen laden ...", "Loading signatures ...")
                   : TR("Engine nicht geladen", "Engine not loaded");
    text(F_SMALL, 32, y + 1, C_DIM, st, NAV_W - 40);
    char cores[48]; snprintf(cores, sizeof cores, TR("%d Kern(e)", "%d core(s)"), prefs.threads > 0 ? prefs.threads : ares_cores());
    text(F_SMALL, 32, y + 17, C_DIM, cores, 0);
}

/* ------------------------------------------------------------------ pieces of the views */
static void card(int x, int y, int w, int h) { rrect(x, y, w, h, 14, C_LINE, C_LINE, 255); rrect(x + 1, y + 1, w - 2, h - 2, 13, C_PANEL, C_PANEL, 255); }
static void progress_bar(int x, int y, int w, int h, unsigned long done, unsigned long total)
{
    rrect(x, y, w, h, h / 2, C_PANEL2, C_PANEL2, 255);
    if (total) {
        int f = (int)((unsigned long long)w * (done > total ? total : done) / total);
        if (f > h) rrect(x, y, f, h, h / 2, C_ACC, C_ACC2, 255);
    } else {                    /* not known yet: a moving glow */
        int seg = w / 4, pos = (anim * 9) % (w + seg) - seg;
        int a = pos < 0 ? 0 : pos, b = pos + seg > w ? w : pos + seg;
        if (b > a) rrect(x + a, y, b - a, h, h / 2, C_ACC, C_ACC2, 255);
    }
}
static int toggle(int x, int y, int on, int arg)
{
    rrect(x, y, 40, 22, 11, on ? C_ACC : C_LINE, on ? C_ACC2 : C_LINE, 255);
    disc(on ? x + 29 : x + 11, y + 11, 8, C_WHITE, 255);
    hit(x, y, 40, 22, A_TOGGLE, arg);
    return 40;
}

/* status: 0 protected, 1 warning, 2 danger */
static int status_level(const char **title, const char **sub)
{
    time_t now = time(NULL);
    if (ares_job_state.nfinds && ares_job_state.nfinds > 0) {
        int open = 0;
        for (int i = 0; i < ares_job_state.nfinds; i++) if (!ares_job_state.finds[i].quarantined) open++;
        if (open) { *title = TR("Bedrohung gefunden", "Threat found"); *sub = TR("Funde der letzten Prüfung sind noch nicht in Quarantäne.", "Finds of the last scan are not in quarantine yet."); return 2; }
    }
    if (!ndbs) { *title = TR("Keine Signaturen", "No signatures"); *sub = TR("Bitte die Signaturen aktualisieren.", "Please update the signatures."); return 1; }
    if (ares_eng.state == ARES_ENG_FAILED) { *title = TR("Engine-Fehler", "Engine error"); *sub = ares_eng.error; return 2; }
    if (ares_eng.state == ARES_ENG_LOADING) { *title = TR("Wird vorbereitet", "Getting ready"); *sub = TR("Die Signaturen werden geladen.", "The signatures are loading."); return 1; }
    if (ares_eng.db_time && now - (time_t)ares_eng.db_time > 7 * 24 * 3600) { *title = TR("Signaturen veraltet", "Signatures out of date"); *sub = TR("Die Signaturen sind älter als 7 Tage.", "The signatures are older than 7 days."); return 1; }
    *title = TR("Geschützt", "Protected");
    *sub = TR("Signaturen aktuell, keine offenen Funde.", "Signatures up to date, no open finds.");
    return 0;
}

static void draw_home(int x, int y, int w)
{
    const char *title, *sub;
    int lvl = status_level(&title, &sub);
    ULONG col = lvl == 0 ? C_OK : lvl == 1 ? C_WARN : C_BAD;
    int h = 170;
    card(x, y, w, h);
    /* the emblem in a ring of the status colour */
    int cx = x + 20 + 64, cy = y + h / 2;
    disc(cx, cy, 74, col, 70);
    disc(cx, cy, 70, ARES_LOGO_BG, 255);
    picture(ares_emblem_128, 128, 128, cx - 64, cy - 64);
    int tx = x + 180;
    text(F_BIG, tx, y + 26, col, title, w - 200);
    text_wrap(F_BODY, tx, y + 52, w - 196, C_DIM, sub, 3);
    int bx = tx;
    if (ares_eng.state == ARES_ENG_READY) bx += button(bx, y + 112, TR("Schnellprüfung", "Quick scan"), 1, A_QUICK, 0) + 10;
    button(bx, y + 112, TR("Aktualisieren", "Update"), 0, A_UPDATE, 0);
    /* three tiles */
    y += h + 14;
    int tw3 = (w - 20) / 3;
    char a[64], b[64], c[64];
    unsigned sigs = ares_eng.sigs;
    unsigned ver = 0; char date[40] = "-";
    for (int i = 0; i < ndbs; i++) if (strstr(dbs[i].name, "daily")) { ver = dbs[i].version; snprintf(date, sizeof date, "%s", dbs[i].date); }
    if (sigs) snprintf(a, sizeof a, "%u", sigs); else snprintf(a, sizeof a, "%s", ndbs ? "-" : TR("keine", "none"));
    snprintf(b, sizeof b, ver ? "daily %u" : "-", ver);
    fmt_time(c, sizeof c, last_time);
    const char *labels[3] = { TR("Signaturen", "Signatures"), TR("Datenbank", "Database"), TR("Letzte Prüfung", "Last scan") };
    const char *vals[3] = { a, b, c };
    const char *subs[3] = { ares_eng.state == ARES_ENG_READY ? TR("geladen", "loaded") : "", date, last_summary };
    for (int i = 0; i < 3; i++) {
        int tx2 = x + i * (tw3 + 10);
        card(tx2, y, tw3, 92);
        text(F_SMALL, tx2 + 16, y + 14, C_DIM, labels[i], tw3 - 32);
        text(F_HEAD, tx2 + 16, y + 34, C_TEXT, vals[i], tw3 - 32);
        text(F_SMALL, tx2 + 16, y + 60, C_DIM, subs[i], tw3 - 32);
    }
}

static void draw_scan_choice(int x, int y, int w)
{
    text(F_HEAD, x, y, C_TEXT, TR("Was soll geprüft werden?", "What should be scanned?"), 0);
    y += 34;
    struct { const char *t, *d; int act; } c[3] = {
        { TR("Schnellprüfung", "Quick scan"), TR("System, Programme, Home", "System, programs, home"), A_QUICK },
        { TR("Vollständig", "Full scan"), TR("Alle Laufwerke", "All volumes"), A_FULL },
        { TR("Auswählen ...", "Choose ..."), TR("Datei oder Ordner", "A file or a folder"), A_CHOOSE },
    };
    int cw = (w - 20) / 3, ch = 150;
    for (int i = 0; i < 3; i++) {
        int cx = x + i * (cw + 10);
        int hv = is_hover(c[i].act, 0);
        rrect(cx, y, cw, ch, 14, hv ? C_ACC2 : C_LINE, hv ? C_ACC : C_LINE, 255);
        rrect(cx + 1, y + 1, cw - 2, ch - 2, 13, hv ? C_PANEL2 : C_PANEL, hv ? C_PANEL2 : C_PANEL, 255);
        disc(cx + cw / 2, y + 42, 24, C_ACC, 255);
        disc(cx + cw / 2, y + 42, 22, C_PANEL2, 255);
        nav_icon(i == 2 ? V_QUAR : i == 1 ? V_HOME : V_SCAN, cx + cw / 2, y + 42, C_ACC2);
        int t = tw(F_HEAD, c[i].t);
        text(F_HEAD, cx + (cw - t) / 2, y + 78, C_TEXT, c[i].t, cw - 16);
        t = tw(F_SMALL, c[i].d);
        text(F_SMALL, cx + (cw - t) / 2, y + 104, C_DIM, c[i].d, cw - 16);
        hit(cx, y, cw, ch, c[i].act, 0);
    }
    y += ch + 18;
    if (ares_eng.state != ARES_ENG_READY) {
        text(F_BODY, x, y, C_WARN, ares_eng.state == ARES_ENG_LOADING ? TR("Die Signaturen werden noch geladen ...", "The signatures are still loading ...")
                                                                         : TR("Keine Engine: zuerst Signaturen aktualisieren.", "No engine: update the signatures first."), w);
        if (ares_eng.state == ARES_ENG_LOADING)
            progress_bar(x, y + 26, w, 10, ares_eng.load_done, ares_eng.load_total);
    } else {
        char s[120];
        snprintf(s, sizeof s, TR("%u Signaturen  \xC2\xB7  %d Kern(e) prüfen parallel", "%u signatures  \xC2\xB7  %d core(s) scan in parallel"),
                 ares_eng.sigs, prefs.threads > 0 ? prefs.threads : ares_cores());
        text(F_SMALL, x, y, C_DIM, s, w);
    }
}

static void draw_scan_job(int x, int y, int w)
{
    ares_job *s = &ares_job_state;
    const char *kind = scan_kind == 0 ? TR("Schnellprüfung", "Quick scan") : scan_kind == 1 ? TR("Vollständige Prüfung", "Full scan") : choose_root;
    int ch = 160;
    card(x, y, w, ch);
    char head[200];
    snprintf(head, sizeof head, "%s%s", s->running ? "" : s->cancel ? TR("Abgebrochen: ", "Stopped: ") : TR("Fertig: ", "Done: "), kind);
    text(F_HEAD, x + 18, y + 14, C_TEXT, head, w - 160);
    if (s->running) button(x + w - 18 - button_w(TR("Stopp", "Stop")), y + 10, TR("Stopp", "Stop"), 0, A_STOP, 0);
    else button(x + w - 18 - button_w(TR("Neue Prüfung", "New scan")), y + 10, TR("Neue Prüfung", "New scan"), 0, A_DONE, 0);
    progress_bar(x + 18, y + 48, w - 36, 10, s->files_done, s->running && s->walking ? 0 : s->files_seen);
    if (s->running) text_path(F_SMALL, x + 18, y + 66, C_DIM, s->current, w - 36);
    /* figures */
    unsigned long ms = (s->running ? ares_now_ms() : s->end_ms) - s->start_ms;
    char v[5][40];
    snprintf(v[0], 40, "%lu", s->files_done);
    fmt_bytes(v[1], 40, s->bytes_done);
    snprintf(v[2], 40, "%d", s->nfinds);
    unsigned long fps10 = ms ? (unsigned long)((unsigned long long)s->files_done * 10000 / ms) : 0;
    snprintf(v[3], 40, "%lu.%lu", fps10 / 10, fps10 % 10);
    snprintf(v[4], 40, "%lu:%02lu", ms / 60000, ms / 1000 % 60);
    const char *l[5] = { TR("Dateien", "Files"), TR("Daten", "Data"), TR("Funde", "Finds"), TR("Dateien/s", "Files/s"), TR("Zeit", "Time") };
    int cw = (w - 36) / 5;
    for (int i = 0; i < 5; i++) {
        text(F_SMALL, x + 18 + i * cw, y + 94, C_DIM, l[i], cw - 6);
        text(F_HEAD, x + 18 + i * cw, y + 112, i == 2 && s->nfinds ? C_BAD : C_TEXT, v[i], cw - 6);
    }
    /* the finds */
    y += ch + 14;
    int bottom = WIN_H - 14;
    if (!s->nfinds) {
        if (!s->running) {
            disc(x + 22, y + 14, 12, C_OK, 255);
            rect(x + 16, y + 14, 5, 2, C_WHITE); rect(x + 20, y + 10, 2, 7, C_WHITE);
            text(F_BODY, x + 44, y + 5, C_OK, TR("Keine Bedrohungen gefunden.", "No threats found."), w - 50);
        }
        return;
    }
    text(F_HEAD, x, y, C_TEXT, TR("Funde", "Finds"), 0);
    int open = 0;
    for (int i = 0; i < s->nfinds; i++) if (!s->finds[i].quarantined) open++;
    if (open > 1) button(x + w - button_w(TR("Alle in Quarantäne", "Quarantine all")), y - 6, TR("Alle in Quarantäne", "Quarantine all"), 1, A_QUAR_ALL, 0);
    y += 30;
    int rows = (bottom - y - 14) / 48;
    if (scroll_finds > s->nfinds - rows) scroll_finds = s->nfinds - rows;
    if (scroll_finds < 0) scroll_finds = 0;
    for (int i = scroll_finds; i < s->nfinds && i < scroll_finds + rows; i++, y += 48) {
        ares_find *f = &s->finds[i];
        rrect(x, y, w, 42, 10, C_PANEL, C_PANEL, 255);
        rrect(x, y, 4, 42, 2, f->quarantined ? C_OK : C_BAD, f->quarantined ? C_OK : C_BAD, 255);
        text(F_BTN, x + 14, y + 5, f->quarantined ? C_TEXT : C_BAD, f->virus, w - 170);
        text_path(F_SMALL, x + 14, y + 23, C_DIM, f->path, w - 170);
        if (f->quarantined) text(F_SMALL, x + w - 130, y + 14, C_OK, TR("in Quarantäne", "quarantined"), 120);
        else button(x + w - 12 - button_w(TR("Quarantäne", "Quarantine")), y + 6, TR("Quarantäne", "Quarantine"), 0, A_QUAR_FIND, i);
    }
    if (s->nfinds > rows) {
        int more = s->nfinds - scroll_finds - rows;
        char m[80];
        if (more > 0) snprintf(m, sizeof m, TR("... %d weitere (Klick oder Pfeiltasten)", "... %d more (click or cursor keys)"), more);
        else snprintf(m, sizeof m, "%s", TR("Ende der Liste (Pfeil hoch)", "End of the list (cursor up)"));
        text(F_SMALL, x + 4, y - 2, C_DIM, m, w);
        hit(x, y - rows * 48, w, rows * 48, A_SCROLL, 0);
    }
}

static void draw_quar(int x, int y, int w)
{
    text(F_HEAD, x, y, C_TEXT, TR("Quarantäne", "Quarantine"), 0);
    text_wrap(F_SMALL, x, y + 22, w, C_DIM, TR("Verschoben und unbrauchbar gemacht: Diese Dateien laufen nicht und werden nicht erneut gemeldet.",
                                       "Moved and scrambled: these files cannot run and are not reported again."), 2);
    y += 50;
    if (!nquar) {
        card(x, y, w, 80);
        text(F_BODY, x + 20, y + 30, C_DIM, TR("Die Quarantäne ist leer.", "The quarantine is empty."), w - 40);
        return;
    }
    int rows = (WIN_H - 14 - y) / 56;
    if (scroll_quar > nquar - rows) scroll_quar = nquar - rows;
    if (scroll_quar < 0) scroll_quar = 0;
    for (int i = scroll_quar; i < nquar && i < scroll_quar + rows; i++, y += 56) {
        ares_qentry *q = &quar[i];
        rrect(x, y, w, 50, 10, C_PANEL, C_PANEL, 255);
        text(F_BTN, x + 14, y + 6, C_BAD, q->virus, w - 260);
        char when[40], sz[24], l2[120];
        fmt_time(when, sizeof when, q->when);
        fmt_bytes(sz, sizeof sz, (unsigned long long)q->bytes);
        snprintf(l2, sizeof l2, "%s  \xC2\xB7  %s", when, sz);
        text_path(F_SMALL, x + 14, y + 24, C_DIM, q->path, w - 260);
        text(F_SMALL, x + 14, y + 36, C_DIM, l2, w - 260);
        int bx = x + w - 12 - button_w(TR("Löschen", "Delete"));
        button(bx, y + 9, TR("Löschen", "Delete"), 0, A_QDELETE, i);
        bx -= 8 + button_w(TR("Wiederherstellen", "Restore"));
        button(bx, y + 9, TR("Wiederherstellen", "Restore"), 0, A_RESTORE, i);
    }
    if (nquar > rows) hit(x, 108, w, rows * 56, A_SCROLL, 1);
}

static void draw_update(int x, int y, int w)
{
    text(F_HEAD, x, y, C_TEXT, TR("Signaturen", "Signatures"), 0);
    int bw = button_w(TR("Jetzt aktualisieren", "Update now"));
    if (!upd_running) button(x + w - bw, y - 6, TR("Jetzt aktualisieren", "Update now"), 1, A_UPDATE, 0);
    y += 36;
    int rh = 30, h = 36 + (ndbs ? ndbs : 1) * rh + 8;
    card(x, y, w, h);
    const char *cols[4] = { TR("Datei", "File"), "Version", TR("Signaturen", "Signatures"), TR("Stand", "Date") };
    int cx[4] = { x + 16, x + w * 34 / 100, x + w * 52 / 100, x + w * 72 / 100 };
    for (int i = 0; i < 4; i++) text(F_SMALL, cx[i], y + 12, C_DIM, cols[i], 0);
    int ry = y + 36;
    if (!ndbs) text(F_BODY, x + 16, ry + 4, C_WARN, TR("Noch keine Signaturen installiert.", "No signatures installed yet."), w - 32);
    for (int i = 0; i < ndbs; i++, ry += rh) {
        char v[24], s[24];
        rect(x + 12, ry - 2, w - 24, 1, C_LINE);
        text(F_BODY, cx[0], ry + 5, dbs[i].ok ? C_TEXT : C_BAD, dbs[i].name, cx[1] - cx[0] - 8);
        snprintf(v, sizeof v, dbs[i].version ? "%u" : "-", dbs[i].version);
        snprintf(s, sizeof s, dbs[i].sigs ? "%u" : "-", dbs[i].sigs);
        text(F_BODY, cx[1], ry + 5, C_TEXT, v, 0);
        text(F_BODY, cx[2], ry + 5, C_TEXT, s, 0);
        text(F_BODY, cx[3], ry + 5, C_DIM, dbs[i].date[0] ? dbs[i].date : "-", x + w - cx[3] - 12);
    }
    y += h + 14;
    {
        char ram[120];
        unsigned long need = ares_db_need_mb(), have = ares_free_mb();
        snprintf(ram, sizeof ram, TR("Arbeitsspeicher: Signaturen brauchen ca. %lu MB, frei %lu MB", "Memory: the signatures need about %lu MB, %lu MB free"), need, have);
        text(F_SMALL, x, y, need > have ? C_WARN : C_DIM, ram, w);
        y += 20;
    }
    if (upd_running) { progress_bar(x, y, w, 8, 0, 0); y += 18; }
    if (upd_status[0]) { text(F_BODY, x, y, upd_running ? C_TEXT : strstr(upd_status, "!") ? C_WARN : C_OK, upd_status, w); y += 26; }
    if (need_reload && !upd_running) { button(x, y, TR("Engine neu laden", "Reload engine"), 1, A_RELOAD, 0); y += 44; }
    y += text_wrap(F_SMALL, x, y, w, C_DIM, TR("Die Signaturen lädt der Host von database.clamav.net (signiert, die Engine prüft die Signatur).",
                                  "The host downloads the signatures from database.clamav.net (signed, the engine checks them)."), 2) + 4;
    text_wrap(F_SMALL, x, y, w, C_DIM, TR("Ohne Netz: main.cvd, daily.cvd und bytecode.cvd nach SYS:ARES/Signatures kopieren.",
                                       "Offline: copy main.cvd, daily.cvd and bytecode.cvd into SYS:ARES/Signatures."), 2);
}

enum { S_ARCH, S_HEUR, S_BYTE, S_PUA, S_AUTOQ, S_BOOT, S_SIZE, S_CORES, S_LANG, S_N };
static void draw_settings(int x, int y, int w)
{
    text(F_HEAD, x, y, C_TEXT, TR("Einstellungen", "Settings"), 0);
    y += 34;
    struct { const char *t, *d; } r[S_N] = {
        { TR("Archive prüfen", "Scan archives"), TR("ZIP, 7z, CAB, TAR, Installer, Dokumente", "ZIP, 7z, CAB, TAR, installers, documents") },
        { TR("Heuristik", "Heuristics"), TR("Defekte Programme, Phishing", "Broken executables, phishing") },
        { TR("Bytecode-Signaturen", "Bytecode signatures"), TR("Gründlicher, lädt und prüft langsamer", "More thorough, loads and scans slower") },
        { TR("Unerwünschte Programme (PUA)", "Unwanted programs (PUA)"), TR("Auch Adware und Werkzeuge melden", "Also report adware and tools") },
        { TR("Funde sofort in Quarantäne", "Quarantine finds at once"), TR("Ohne Rückfrage verschieben", "Move them without asking") },
        { TR("Beim Systemstart bereithalten", "Keep ready from boot"), TR("Engine im Hintergrund laden (RAM)", "Load the engine at boot (RAM)") },
        { TR("Größte Datei", "Largest file"), TR("Größere Dateien werden übersprungen", "Larger files are skipped") },
        { TR("Kerne", "Cores"), TR("Parallele Prüfthreads (Auto: alle)", "Parallel scan threads (Auto: all)") },
        { TR("Sprache", "Language"), "Deutsch / English" },
    };
    int vals[6] = { prefs.archives, prefs.heuristics, prefs.bytecode, prefs.pua, prefs.auto_quarantine, prefs.autostart };
    int rh = (WIN_H - 14 - y) / S_N;
    if (rh > 40) rh = 40;
    for (int i = 0; i < S_N; i++, y += rh) {
        text(F_BTN, x, y + 1, C_TEXT, r[i].t, w - 150);
        text(F_SMALL, x, y + 18, C_DIM, r[i].d, w - 150);
        int rx = x + w - 120;
        if (i < 6) toggle(x + w - 44, y + 4, vals[i], i);
        else {
            char v[24];
            if (i == S_SIZE) snprintf(v, sizeof v, "%d MB", prefs.max_file_mb);
            else if (i == S_CORES) { if (prefs.threads) snprintf(v, sizeof v, "%d", prefs.threads); else snprintf(v, sizeof v, "Auto (%d)", ares_cores()); }
            else snprintf(v, sizeof v, "%s", lang_ui == 2 ? "English" : "Deutsch");
            if (i == S_LANG) { int bw = button_w(v); button(x + w - bw, y, v, 0, A_LANG, 0); continue; }
            disc(rx + 11, y + 13, 11, is_hover(A_DEC, i) ? C_ACC : C_PANEL2, 255); rect(rx + 6, y + 12, 11, 2, C_TEXT);
            hit(rx, y + 2, 22, 22, A_DEC, i);
            int t = tw(F_BTN, v);
            text(F_BTN, rx + 60 - t / 2, y + 5, C_TEXT, v, 0);
            disc(rx + 109, y + 13, 11, is_hover(A_INC, i) ? C_ACC : C_PANEL2, 255); rect(rx + 104, y + 12, 11, 2, C_TEXT); rect(rx + 108, y + 8, 2, 11, C_TEXT);
            hit(rx + 98, y + 2, 22, 22, A_INC, i);
        }
        if (i < S_N - 1) rect(x, y + rh - 4, w, 1, C_LINE);
    }
}

static void redraw(void)
{
    nhits = 0; ntexts = 0;
    clip_x0 = 0; clip_y0 = 0; clip_x1 = WIN_W; clip_y1 = WIN_H;
    draw_frame();
    int x = NAV_W + 18, y = HEAD_H + 18, w = WIN_W - NAV_W - 36;
    switch (view) {
    case V_HOME: draw_home(x, y, w); break;
    case V_SCAN: if (ares_job_state.running || ares_job_state.start_ms) draw_scan_job(x, y, w); else draw_scan_choice(x, y, w); break;
    case V_QUAR: draw_quar(x, y, w); break;
    case V_UPDATE: draw_update(x, y, w); break;
    default: draw_settings(x, y, w); break;
    }
    /* a frame of its own (borderless window) */
    rect(0, 0, WIN_W, 1, C_LINE); rect(0, WIN_H - 1, WIN_W, 1, C_LINE);
    rect(0, 0, 1, WIN_H, C_LINE); rect(WIN_W - 1, 0, 1, WIN_H, C_LINE);
    WritePixelArray(cv, 0, 0, WIN_W * 4, rp, win->BorderLeft, win->BorderTop, WIN_W, WIN_H, RECTFMT_ARGB);
    flush_text();
}

/* ------------------------------------------------------------------ actions */
static void load_engine(void)
{
    if (ares_eng.state == ARES_ENG_LOADING || ares_job_state.running) return;
    need_reload = 0;
    ares_engine_load_async(&prefs, wake, NULL);
}
static void start_scan(int kind)
{
    const char *roots[16];
    static char full[16][64];
    int n = 0;
    if (ares_eng.state != ARES_ENG_READY || ares_job_state.running) return;
    if (kind == 0) n = ares_quick_roots(roots, 16);
    else if (kind == 1) { n = ares_full_roots(full, 16); for (int i = 0; i < n; i++) roots[i] = full[i]; }
    else { roots[0] = choose_root; n = 1; }
    scan_kind = kind; scroll_finds = 0;
    if (n && ares_job_start(roots, n, &prefs, wake, NULL) == 0) view = V_SCAN;
}
static void choose_and_scan(void)
{
    if (!AslBase) return;
    struct FileRequester *fr = AllocAslRequestTags(ASL_FileRequest, ASLFR_Window, (IPTR)win,
        ASLFR_TitleText, (IPTR)(lang_ui == 2 ? "ARES AV: file or folder to scan" : "ARES AV: Datei oder Ordner prüfen"),
        ASLFR_InitialDrawer, (IPTR)"SYS:", ASLFR_PositiveText, (IPTR)(lang_ui == 2 ? "Scan" : "Prüfen"), TAG_DONE);
    if (!fr) return;
    if (AslRequest(fr, NULL)) {
        snprintf(choose_root, sizeof choose_root, "%s", fr->fr_Drawer);
        if (fr->fr_File && fr->fr_File[0]) AddPart((STRPTR)choose_root, fr->fr_File, sizeof choose_root);
        if (choose_root[0]) start_scan(2);
    }
    FreeAslRequest(fr);
}
static void quarantine_find(int i)
{
    ares_find *f = &ares_job_state.finds[i];
    if (i < 0 || i >= ares_job_state.nfinds || f->quarantined) return;
    if (ares_quarantine(f->path, f->virus) == 0) f->quarantined = 1;
    refresh_data();
}
static void *update_thread(void *a)
{
    (void)a;
    char out[1024];
    int r = ares_host_ctl("ares-update", NULL, out, sizeof out);
    if (r < 0) {
        snprintf(upd_status, sizeof upd_status, "%s", TR("Kein Host für Downloads: Dateien von Hand kopieren!", "No host for downloads: copy the files by hand!"));
        upd_running = 0; wake(NULL); return NULL;
    }
    if (r != 0) { snprintf(upd_status, sizeof upd_status, "%s: %s!", TR("Fehler", "Error"), out); upd_running = 0; wake(NULL); return NULL; }
    for (int i = 0; i < 7200; i++) {
        usleep(1000000);
        if (ares_host_ctl("ares-status", NULL, out, sizeof out) < 0) break;
        char *nl = strchr(out, '\n'); if (nl) *nl = 0;
        if (!strncmp(out, "loading", 7)) {
            snprintf(upd_status, sizeof upd_status, "%s %s", TR("Lade:", "Loading:"), out + 8);
            wake(NULL);
            continue;
        }
        if (!strncmp(out, "done", 4)) { snprintf(upd_status, sizeof upd_status, "%s", TR("Neue Signaturen geladen.", "New signatures downloaded.")); need_reload = 1; }
        else if (!strncmp(out, "current", 7)) snprintf(upd_status, sizeof upd_status, "%s", TR("Die Signaturen sind aktuell.", "The signatures are up to date."));
        else snprintf(upd_status, sizeof upd_status, "%s: %s!", TR("Fehler", "Error"), out);
        break;
    }
    upd_running = 0;
    refresh_data();
    wake(NULL);
    return NULL;
}
static void start_update(void)
{
    if (upd_running) return;
    pthread_t t;
    upd_running = 1;
    snprintf(upd_status, sizeof upd_status, "%s", TR("Verbinde ...", "Connecting ..."));
    view = V_UPDATE;
    if (pthread_create(&t, NULL, update_thread, NULL)) upd_running = 0;
    else pthread_detach(t);
}
static void change_setting(int s, int d)
{
    int reload = 0;
    switch (s) {
    case S_ARCH: prefs.archives = !prefs.archives; reload = 1; break;
    case S_HEUR: prefs.heuristics = !prefs.heuristics; reload = 1; break;
    case S_BYTE: prefs.bytecode = !prefs.bytecode; reload = 1; break;
    case S_PUA: prefs.pua = !prefs.pua; reload = 1; break;
    case S_AUTOQ: prefs.auto_quarantine = !prefs.auto_quarantine; break;
    case S_BOOT: prefs.autostart = !prefs.autostart; break;
    case S_SIZE: { static const int st[] = { 10, 25, 50, 100, 200, 400, 1000 }; int i = 0;
        while (i < 6 && st[i] < prefs.max_file_mb) i++;
        i += d; if (i < 0) i = 0; if (i > 6) i = 6; prefs.max_file_mb = st[i]; reload = 1; break; }
    case S_CORES: prefs.threads += d; if (prefs.threads < 0) prefs.threads = 0; if (prefs.threads > 64) prefs.threads = 64; break;
    }
    ares_prefs_save(&prefs);
    if (reload && ares_eng.state == ARES_ENG_READY) need_reload = 1;
}

/* ------------------------------------------------------------------ the port "ARES" */
static struct MsgPort *port;
static volatile int show_req;
static void *serve_scan(void *a)
{
    struct ares_msg *m = a;
    m->result = ares_eng.state != ARES_ENG_READY ? -2 : ares_scan_one(m->path, m->virus, sizeof m->virus);
    if (m->result == 1) ares_log("FOUND %s: %s (download check)", m->path, m->virus);
    ReplyMsg(&m->msg);
    return NULL;
}
static int handle_port(void)       /* returns 1 to quit */
{
    struct ares_msg *m;
    int quit = 0;
    while ((m = (struct ares_msg *)GetMsg(port))) {
        switch (m->cmd) {
        case ARES_CMD_SCAN: {
            pthread_t t; pthread_attr_t at;
            pthread_attr_init(&at); pthread_attr_setstacksize(&at, 8u << 20);
            pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
            if (pthread_create(&t, &at, serve_scan, m)) { m->result = -1; ReplyMsg(&m->msg); }
            pthread_attr_destroy(&at);
            continue;
        }
        case ARES_CMD_PING: m->result = ares_eng.state; break;
        case ARES_CMD_RELOAD: refresh_data(); load_engine(); m->result = 0; break;
        case ARES_CMD_QUIT: quit = 1; m->result = 0; break;
        case ARES_CMD_SHOW: show_req = 1; m->result = 0; break;
        default: m->result = -1;
        }
        ReplyMsg(&m->msg);
    }
    return quit;
}

/* ------------------------------------------------------------------ the window */
static int win_x = -1, win_y = -1;
static int open_window(void)
{
    struct Screen *scr = LockPubScreen(NULL);
    int sw = scr ? scr->Width : 800, sh = scr ? scr->Height : 600, bar = scr ? scr->BarHeight + 1 : 12;
    WIN_W = W_DEF; WIN_H = H_DEF;
    if (WIN_W > sw - 8) WIN_W = sw - 8;
    if (WIN_H > sh - bar - 44) WIN_H = sh - bar - 44;          /* above the desktop's taskbar */
    if (WIN_W < 560) WIN_W = 560;
    if (WIN_H < 400) WIN_H = 400;
    if (win_x < 0) { win_x = (sw - WIN_W) / 2; win_y = bar + (sh - bar - 40 - WIN_H) / 2; if (win_y < bar) win_y = bar; }
    win = OpenWindowTags(NULL, WA_Left, win_x, WA_Top, win_y, WA_Width, WIN_W, WA_Height, WIN_H,
                         WA_PubScreen, (IPTR)scr, WA_Borderless, TRUE, WA_Activate, TRUE, WA_RMBTrap, TRUE, WA_ReportMouse, TRUE,
                         WA_Title, (IPTR)"ARES AV", WA_IDCMP, IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_VANILLAKEY | IDCMP_RAWKEY |
                                   IDCMP_REFRESHWINDOW | IDCMP_INTUITICKS,
                         WA_SimpleRefresh, TRUE, TAG_DONE);
    if (scr) UnlockPubScreen(NULL, scr);
    if (!win) return -1;
    if (!cv) cv = (ULONG *)AllocVec(W_DEF * H_DEF * 4, MEMF_ANY);
    if (!cv) { CloseWindow(win); win = NULL; return -1; }
    rp = win->RPort;
    open_fonts();
    refresh_data();
    redraw();
    return 0;
}
static void close_window(void)
{
    if (!win) return;
    win_x = win->LeftEdge; win_y = win->TopEdge;
    free_pens();
    CloseWindow(win);
    win = NULL;
}
/* a scan or a download is running: the window is refreshed four times a second */
static volatile int ticker_on = 1;
static void *ticker(void *a)
{
    (void)a;
    while (ticker_on) {
        usleep(250000);
        if (win && (ares_job_state.running || ares_eng.state == ARES_ENG_LOADING || upd_running)) wake(NULL);
    }
    return NULL;
}

static int find_hit(int mx, int my, int *arg)
{
    for (int i = nhits - 1; i >= 0; i--)
        if (mx >= hits[i].x && my >= hits[i].y && mx < hits[i].x + hits[i].w && my < hits[i].y + hits[i].h) { *arg = hits[i].arg; return hits[i].act; }
    *arg = -1;
    return A_NONE;
}

void qrx_bt_anchor(void);            /* libqrxaroscompat: the load base for tools/armithlon/ec64prof.py */
int main(int argc, char **argv)
{
    if (getenv("QRX_PROFILE_ANCHOR")) printf("QRXBT anchor %lx\n", (unsigned long)(IPTR)&qrx_bt_anchor);
    int daemon = argc >= 2 && !strcasecmp(argv[1], "DAEMON");
    if (argc >= 2 && !daemon) return ares_cli_main(argc, argv);
    ares_prefs_load(&prefs);
    lang_ui = prefs.lang;
    /* already running: bring it to the front */
    {
        struct ares_msg m; memset(&m, 0, sizeof m);
        m.cmd = daemon ? ARES_CMD_PING : ARES_CMD_SHOW;
        if (ares_port_call(&m) != -100) return 0;
    }
    /* no "Please insert volume" requesters: a full scan must not stop at a volume that went away */
    ((struct Process *)FindTask(NULL))->pr_WindowPtr = (APTR)-1;
    DiskfontBase = OpenLibrary((CONST_STRPTR)"diskfont.library", 0);
    CyberGfxBase = OpenLibrary((CONST_STRPTR)"cybergraphics.library", 0);
    AslBase = OpenLibrary((CONST_STRPTR)"asl.library", 0);
    me = FindTask(NULL);
    sig_wake = AllocSignal(-1);
    port = CreateMsgPort();
    if (port) { port->mp_Node.ln_Name = (char *)ARES_PORT_NAME; port->mp_Node.ln_Pri = 0; AddPort(port); }
    ares_engine_init();
    refresh_data();
    if (ndbs) load_engine();
    else { view = daemon ? V_HOME : V_UPDATE; }
    /* tests and screenshots (tests/run-gui.sh): the first view, a scan started at once */
    { const char *v = getenv("ARES_VIEW"); if (v && *v >= '1' && *v <= '5') view = *v - '1'; }
    if (!daemon && open_window()) { if (port) { RemPort(port); DeleteMsgPort(port); } return 20; }
    pthread_t tk;
    if (!pthread_create(&tk, NULL, ticker, NULL)) pthread_detach(tk);

    int done = 0, dragging = 0, drag_dx = 0, drag_dy = 0;
    while (!done) {
        ULONG wsig = win ? 1UL << win->UserPort->mp_SigBit : 0;
        ULONG got = Wait(wsig | (port ? 1UL << port->mp_SigBit : 0) | (sig_wake >= 0 ? 1UL << sig_wake : 0) | SIGBREAKF_CTRL_C);
        int dirty = 0;
        if (got & SIGBREAKF_CTRL_C) done = 1;
        if (port && (got & (1UL << port->mp_SigBit))) {
            if (handle_port()) done = 1;
            if (show_req) {
                show_req = 0;
                if (!win) open_window();
                else { WindowToFront(win); ActivateWindow(win); }
                dirty = 1;
            }
        }
        if (getenv("ARES_SCAN") && ares_eng.state == ARES_ENG_READY && !ares_job_state.start_ms) {
            snprintf(choose_root, sizeof choose_root, "%s", getenv("ARES_SCAN"));
            start_scan(2);
            dirty = 1;
        }
        if (busy_tick) {
            busy_tick = 0; anim++;
            if (!ares_job_state.running && ares_job_state.end_ms) refresh_data();
            dirty = 1;
        }
        while (win) {
            struct IntuiMessage *m = (struct IntuiMessage *)GetMsg(win->UserPort);
            if (!m) break;
            ULONG cl = m->Class; UWORD code = m->Code;
            int mx = m->MouseX, my = m->MouseY;
            ReplyMsg((struct Message *)m);
            int arg, act;
            switch (cl) {
            case IDCMP_REFRESHWINDOW: BeginRefresh(win); EndRefresh(win, TRUE); dirty = 1; break;
            case IDCMP_MOUSEMOVE:
                if (dragging) {
                    struct Screen *s = win->WScreen;
                    int nx = s->MouseX - drag_dx, ny = s->MouseY - drag_dy;
                    MoveWindow(win, nx - win->LeftEdge, ny - win->TopEdge);
                } else {
                    act = find_hit(mx, my, &arg);
                    if (act == A_DRAG || act == A_SCROLL) act = A_NONE;
                    if (act != hover_act || arg != hover_arg) { hover_act = act; hover_arg = arg; dirty = 1; }
                }
                break;
            case IDCMP_MOUSEBUTTONS:
                if (code == SELECTUP) { dragging = 0; break; }
                if (code != SELECTDOWN) break;
                act = find_hit(mx, my, &arg);
                switch (act) {
                case A_DRAG: dragging = 1; drag_dx = win->WScreen->MouseX - win->LeftEdge; drag_dy = win->WScreen->MouseY - win->TopEdge; break;
                case A_VIEW: view = arg; if (view == V_QUAR || view == V_UPDATE || view == V_HOME) refresh_data(); break;
                case A_CLOSE: if (prefs.autostart || ares_job_state.running) close_window(); else done = 1; break;
                case A_HIDE: WindowToBack(win); break;
                case A_QUICK: start_scan(0); break;
                case A_FULL: start_scan(1); break;
                case A_CHOOSE: choose_and_scan(); break;
                case A_STOP: ares_job_cancel(); break;
                case A_DONE: memset(&ares_job_state, 0, sizeof ares_job_state); break;
                case A_QUAR_FIND: quarantine_find(arg); break;
                case A_QUAR_ALL: for (int i = 0; i < ares_job_state.nfinds; i++) quarantine_find(i); break;
                case A_RESTORE: if (arg >= 0 && arg < nquar) { ares_quarantine_restore(quar[arg].id); refresh_data(); } break;
                case A_QDELETE: if (arg >= 0 && arg < nquar) { ares_quarantine_delete(quar[arg].id); refresh_data(); } break;
                case A_UPDATE: start_update(); break;
                case A_RELOAD: load_engine(); break;
                case A_TOGGLE: change_setting(arg, 0); break;
                case A_DEC: change_setting(arg, -1); break;
                case A_INC: change_setting(arg, 1); break;
                case A_LANG: prefs.lang = lang_ui = lang_ui == 2 ? 1 : 2; ares_prefs_save(&prefs); break;
                case A_SCROLL: if (arg == 0) scroll_finds++; else scroll_quar++; break;
                }
                dirty = 1;
                break;
            case IDCMP_VANILLAKEY:
                if (code == 27) { if (prefs.autostart) close_window(); else done = 1; }
                else if (code >= '1' && code <= '5') { view = code - '1'; refresh_data(); dirty = 1; }
                break;
            case IDCMP_RAWKEY:
                if (code == 0x4C) { scroll_finds--; scroll_quar--; dirty = 1; }        /* cursor up/down: lists */
                else if (code == 0x4D) { scroll_finds++; scroll_quar++; dirty = 1; }
                break;
            }
        }
        if (dirty && win) redraw();
        /* DAEMON without a window: nothing to draw; the engine serves the port */
    }
    ticker_on = 0;
    if (ares_job_state.running) { ares_job_cancel(); ares_job_wait(); }
    close_window();
    if (port) { Forbid(); RemPort(port); struct Message *m; while ((m = GetMsg(port))) { ((struct ares_msg *)m)->result = -100; ReplyMsg(m); } Permit(); DeleteMsgPort(port); }
    usleep(300000);                 /* the ticker */
    ares_engine_unload();
    for (int i = 0; i < F_N; i++) if (fonts[i]) CloseFont(fonts[i]);
    if (cv) FreeVec(cv);
    if (sig_wake >= 0) FreeSignal(sig_wake);
    if (AslBase) CloseLibrary(AslBase);
    if (CyberGfxBase) CloseLibrary(CyberGfxBase);
    if (DiskfontBase) CloseLibrary(DiskfontBase);
    return 0;
}
