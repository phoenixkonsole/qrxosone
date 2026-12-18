/* Aura: the AI assistant of QRX OS One 64. A chat window on the desktop that answers with a language
 * model running locally with llama.cpp (aura_engine.cpp), and the AI Assistant Settings: the model,
 * downloading small chat models (through the host, door service 11, as the App Store), the answers
 * (sampling), the performance (threads, context, cache) and Aura's personality.
 *
 *   Aura                 the chat
 *   Aura SETTINGS        the settings first
 *   Aura ASK "question"  load the model, ask, write the answer to T:aura-answer.txt (tests); with
 *                        QUIT after it, Aura ends once the answer is written
 *   Aura SETTINGS TAB n [GET id]   a page of the settings (0 model ... 4 personality); GET starts the
 *                        download of a catalog model as its button would (tests)
 *
 * Drawing as in the QRX App Store: the surfaces into an ARGB buffer (anti-aliased, integers only),
 * written with cybergraphics, the text on top with diskfont's Open Sans or topaz. Strings are UTF-8
 * here and in the engine; the screen fonts are Latin-1, text() converts.
 *
 * GPL-2.0-or-later. llama.cpp (MIT) is linked in, see SYS:Aura/LICENSES. */
#include <exec/types.h>
#include <exec/tasks.h>
#include <exec/memory.h>
#include <intuition/intuition.h>
#include <graphics/text.h>
#include <cybergraphx/cybergraphics.h>
#include <devices/rawkeycodes.h>
#include <dos/dostags.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/diskfont.h>
#include <proto/cybergraphics.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "aura_engine.h"
#include "aura_prefs.h"

struct IntuitionBase *IntuitionBase;
struct GfxBase *GfxBase;
struct Library *DiskfontBase, *CyberGfxBase;

/* Aura is the small assistant in the desktop's bottom right corner: a borderless panel above the
 * corner button (PANEL_W x PANEL_H); for the settings it grows to the left and up (FULL_W x FULL_H),
 * both bounded by the screen. WIN_W, WIN_H: the current size. */
#define PANEL_W 420
#define PANEL_H 540
#define FULL_W 780
#define FULL_H 560
static int WIN_W = PANEL_W, WIN_H = PANEL_H;
static int panel_w = PANEL_W, panel_h = PANEL_H, full_w = FULL_W, full_h = FULL_H;
#define HEAD_H 60
#define INPUT_H 56
#define TAB_W 196

static aura_prefs prefs;
static aura_snapshot_t snap;
static struct Task *me;
static BYTE sig_engine = -1;
static int lang_ui = 1;             /* 1 German, 2 English */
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
            if (!ok) { p++; continue; }           /* a piece cut in the middle (still being written) */
            cp = len == 2 ? (c & 0x1F) << 6 | (p[1] & 0x3F)
               : len == 3 ? (c & 0x0F) << 12 | (p[1] & 0x3F) << 6 | (p[2] & 0x3F)
                          : (c & 0x07) << 18 | (p[1] & 0x3F) << 12 | (p[2] & 0x3F) << 6 | (p[3] & 0x3F);
        }
        p += len;
        if (cp == '\r') continue;
        if (cp < 0x100) { d[n++] = (char)cp; continue; }
        const char *r = NULL;
        switch (cp) {
        case 0x2018: case 0x2019: case 0x201A: case 0x2032: r = "'"; break;
        case 0x201C: case 0x201D: case 0x201E: case 0x2033: r = "\""; break;
        case 0x2013: case 0x2014: case 0x2212: r = "-"; break;
        case 0x2026: r = "..."; break;
        case 0x2022: case 0x25CF: r = "*"; break;
        case 0x20AC: r = "EUR"; break;
        case 0x2192: r = "->"; break;
        case 0x2190: r = "<-"; break;
        case 0x00A0: case 0x2009: case 0x202F: r = " "; break;
        default: r = cp >= 0x1F000 || (cp >= 0x2600 && cp < 0x2800) || cp == 0xFE0F || cp == 0x200D ? "" : "?";
        }
        while (*r && n < cap - 1) d[n++] = *r++;
    }
    d[n] = 0;
}
/* Latin-1 typed in the window to UTF-8 for the model */
static void to_utf8(char *d, int cap, const char *s)
{
    int n = 0;
    for (const unsigned char *p = (const unsigned char *)s; *p && n < cap - 3; p++) {
        if (*p < 0x80) d[n++] = (char)*p;
        else { d[n++] = (char)(0xC0 | *p >> 6); d[n++] = (char)(0x80 | (*p & 0x3F)); }
    }
    d[n] = 0;
}

/* ------------------------------------------------------------------ drawing into an ARGB buffer */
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
            ULONG c = c0 == c1 ? c0 : lerp(c0, c1, (px - x) * 166 / w + (py - y) * 90 / h);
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
static void disc16(int cx, int cy, int r, ULONG c, int alpha)
{
    CLAMP_Y((cy - r) / Q - 1, (cy + r) / Q + 1);
    CLAMP_X((cx - r) / Q - 1, (cx + r) / Q + 1);
    for (int py = ya; py <= yb; py++)
        for (int px = xa; px <= xb; px++) {
            int dx = px * Q + Q / 2 - cx, dy = py * Q + Q / 2 - cy;
            int in = r + Q / 2 - (int)isqrt((ULONG)(dx * dx + dy * dy));
            if (in > 0) blend(px, py, c, cov_of(in) * alpha / 255);
        }
}

/* ------------------------------------------------------------------ text */
static struct Window *win;
static struct RastPort *rp;
enum { F_TITLE, F_HEAD, F_BODY, F_SMALL, F_BTN, F_N };
static struct TextFont *fonts[F_N];
static const struct { const char *name; UWORD size; } font_spec[F_N] = {
    { "Open Sans Bold.font", 20 }, { "Open Sans Semibold.font", 15 }, { "Open Sans Regular.font", 14 },
    { "Open Sans Regular.font", 11 }, { "Open Sans Semibold.font", 13 },
};
static void open_fonts(void)
{
    for (int i = 0; i < F_N; i++) {
        struct TextAttr ta = { (STRPTR)font_spec[i].name, font_spec[i].size, 0, 0 };
        fonts[i] = DiskfontBase ? OpenDiskFont(&ta) : NULL;
        if (!fonts[i]) { struct TextAttr t8 = { (STRPTR)"topaz.font", 8, 0, 0 }; fonts[i] = OpenFont(&t8); }
    }
}
static struct { ULONG rgb; LONG pen; } pens[40];
static int npens;
static LONG pen_of(ULONG rgb)
{
    for (int i = 0; i < npens; i++) if (pens[i].rgb == rgb) return pens[i].pen;
    struct ColorMap *cm = win->WScreen->ViewPort.ColorMap;
    LONG p = ObtainBestPen(cm, ((rgb >> 16) & 255) * 0x01010101UL, ((rgb >> 8) & 255) * 0x01010101UL, (rgb & 255) * 0x01010101UL,
                           OBP_Precision, PRECISION_EXACT, TAG_DONE);
    if (p < 0) p = 1;
    if (npens < 40) { pens[npens].rgb = rgb; pens[npens].pen = p; npens++; }
    return p;
}
static int font_h(int f) { return fonts[f]->tf_YSize; }
static int lh(int f) { return font_h(f) + 4; }
static int twl(int f, const char *latin1, int n) { SetFont(rp, fonts[f]); return TextLength(rp, (STRPTR)latin1, n); }
static int tw(int f, const char *utf8) { char b[256]; to_latin1(b, sizeof b, utf8); return twl(f, b, (int)strlen(b)); }

#define MAX_TEXT 400
static struct { int f, x, y, max; ULONG c; char s[128]; } texts[MAX_TEXT];
static int ntexts;
/* queues Latin-1 text; drawn after the buffer */
static void textl(int f, int x, int y, ULONG c, const char *latin1, int n, int max)
{
    if (ntexts >= MAX_TEXT || y + font_h(f) <= clip_y0 || y >= clip_y1) return;
    if (n > 127) n = 127;
    texts[ntexts].f = f; texts[ntexts].x = x; texts[ntexts].y = y; texts[ntexts].c = c; texts[ntexts].max = max;
    memcpy(texts[ntexts].s, latin1, n);
    texts[ntexts].s[n] = 0;
    ntexts++;
}
static void text(int f, int x, int y, ULONG c, const char *utf8, int max)
{
    char b[256];
    to_latin1(b, sizeof b, utf8);
    textl(f, x, y, c, b, (int)strlen(b), max);
}
static void flush_text(void)
{
    SetDrMd(rp, JAM1);
    for (int i = 0; i < ntexts; i++) {
        const char *s = texts[i].s;
        int n = (int)strlen(s);
        if (texts[i].y < clip_y0 || texts[i].y + font_h(texts[i].f) > clip_y1) continue;
        SetFont(rp, fonts[texts[i].f]);
        if (texts[i].max > 0) while (n > 0 && TextLength(rp, (STRPTR)s, n) > texts[i].max) n--;
        SetAPen(rp, pen_of(texts[i].c));
        Move(rp, win->BorderLeft + texts[i].x, win->BorderTop + texts[i].y + rp->TxBaseline);
        Text(rp, (STRPTR)s, n);
    }
    ntexts = 0;
}
/* word wrap of Latin-1 text into width w: calls line() for each line; returns the number of lines */
typedef void (*line_fn)(const char *s, int n, int i, void *ud);
static int wrap(int f, const char *s, int w, line_fn line, void *ud)
{
    int lines = 0;
    SetFont(rp, fonts[f]);
    while (*s) {
        int n = 0, last = -1;
        while (s[n] && s[n] != '\n') {
            if (s[n] == ' ') last = n;
            if (TextLength(rp, (STRPTR)s, n + 1) > w) { if (last > 0) n = last; else if (n == 0) n = 1; break; }
            n++;
        }
        if (line) line(s, n, lines, ud);
        lines++;
        s += n;
        if (*s == ' ' || *s == '\n') s++;
    }
    return lines;
}
struct para_ud { int f, x, y; ULONG c; int w; };
static void para_line(const char *s, int n, int i, void *ud)
{
    struct para_ud *p = ud;
    textl(p->f, p->x, p->y + i * lh(p->f), p->c, s, n, p->w);
}
struct paran_ud { struct para_ud p; int max; };
static void paran_line(const char *s, int n, int i, void *ud)
{
    struct paran_ud *p = ud;
    if (i < p->max) para_line(s, n, i, &p->p);
}
/* at most max lines; returns the height of the lines drawn */
static int para_n(int f, int x, int y, int w, ULONG c, const char *utf8, int max)
{
    static char b[4096];
    to_latin1(b, sizeof b, utf8);
    struct paran_ud ud = { { f, x, y, c, w }, max };
    int n = wrap(f, b, w, paran_line, &ud);
    return (n < max ? n : max) * lh(f);
}
static int para(int f, int x, int y, int w, ULONG c, const char *utf8)
{
    static char b[4096];
    to_latin1(b, sizeof b, utf8);
    struct para_ud ud = { f, x, y, c, w };
    return wrap(f, b, w, para_line, &ud) * lh(f);
}

/* ------------------------------------------------------------------ colours, hit areas */
#define C_BG     RGB(246, 246, 250)
#define C_TEXT   RGB(29, 29, 31)
#define C_GRAY   RGB(120, 120, 128)
#define C_LINE   RGB(225, 225, 232)
#define C_WHITE  RGB(255, 255, 255)
#define C_ACCENT RGB(124, 58, 237)        /* Aura's violet */
#define C_ACCENT2 RGB(37, 99, 235)
#define C_USER   RGB(37, 99, 235)
#define C_BOT    RGB(255, 255, 255)
#define C_RED    RGB(220, 38, 38)
#define C_GREEN  RGB(22, 163, 74)
#define C_PILL   RGB(236, 236, 242)

enum { A_NONE, A_SEND, A_STOP, A_NEW, A_SETTINGS, A_BACK, A_TAB, A_INPUT, A_DEC, A_INC, A_CYCLE, A_FIELD,
       A_USE, A_LOCALUSE, A_GET, A_REMOVE, A_RELOAD, A_FORCE, A_DEFAULTS, A_UNLOAD, A_GOTODL, A_REFRESH, A_CLOSE, A_DRAG };
static struct { int x, y, w, h, act, arg; } hits[96];
static int nhits;
static void hit(int x, int y, int w, int h, int act, int arg)
{
    /* only the visible part: scrolled content under the header must not take its clicks */
    if (y < clip_y0) { h -= clip_y0 - y; y = clip_y0; }
    if (y + h > clip_y1) h = clip_y1 - y;
    if (h <= 0 || w <= 0) return;
    if (nhits < 96) { hits[nhits].x = x; hits[nhits].y = y; hits[nhits].w = w; hits[nhits].h = h; hits[nhits].act = act; hits[nhits].arg = arg; nhits++; }
}
static int button(int x, int y, const char *label, int primary, int act, int arg)
{
    int w = tw(F_BTN, label) + 24, h = lh(F_BTN) + 10;
    rrect(x, y, w, h, h / 2, primary ? C_ACCENT : C_PILL, primary ? C_ACCENT2 : C_PILL, 255);
    text(F_BTN, x + 12, y + 5 + 2, primary ? C_WHITE : C_ACCENT, label, 0);
    hit(x, y, w, h, act, arg);
    return w;
}

/* ------------------------------------------------------------------ the conversation */
#define MAX_MSG 80
static struct { int me; char *text; } msgs[MAX_MSG];      /* text: UTF-8 */
static int nmsg, scroll_px, busy_dots;
static void msg_add(int mine, const char *utf8)
{
    if (nmsg == MAX_MSG) { free(msgs[0].text); memmove(msgs, msgs + 1, sizeof msgs[0] * (MAX_MSG - 1)); nmsg--; }
    msgs[nmsg].me = mine;
    msgs[nmsg].text = strdup(utf8 ? utf8 : "");
    nmsg++;
    scroll_px = 0;
}
static void msg_set_last(const char *utf8)
{
    if (!nmsg) return;
    free(msgs[nmsg - 1].text);
    msgs[nmsg - 1].text = strdup(utf8);
}
static void msgs_clear(void) { for (int i = 0; i < nmsg; i++) free(msgs[i].text); nmsg = 0; scroll_px = 0; }

static char input[600];             /* Latin-1, as typed */
static int view_settings, tab, focus_field = -1;
static char banner[200];            /* a message over the settings: errors, warnings */
static int banner_act, banner_arg;  /* a button in the banner (none at present) */
static int need_reload;
static unsigned long host_free; static char host_dir[120];

static const char *state_text(void)
{
    switch (snap.state) {
    case AURA_IDLE: return TR("Kein Modell geladen", "No model loaded");
    case AURA_LOADING: return TR("Lädt das Modell ...", "Loading the model ...");
    case AURA_READY: return snap.model_desc;
    case AURA_THINKING: return TR("Liest die Frage ...", "Reading the question ...");
    case AURA_ANSWERING: return TR("Schreibt ...", "Writing ...");
    case AURA_ERROR: return snap.error;
    }
    return "";
}

/* the AURA logo (art/aura-logo.png, art/make-logo-headers.py) */
#include "aura_logo.h"
/* an n x n picture (0xAARRGGBB) at x, y, scaled to s x s (each pixel the alpha weighted average of its area) */
static void picture(const unsigned int *pic, int n, int x, int y, int s)
{
    CLAMP_Y(y, y + s - 1);
    CLAMP_X(x, x + s - 1);
    for (int py = ya; py <= yb; py++) {
        int dy = py - y, sy0 = dy * n / s, sy1 = (dy + 1) * n / s;
        if (sy1 <= sy0) sy1 = sy0 + 1;
        for (int px = xa; px <= xb; px++) {
            int dx = px - x, sx0 = dx * n / s, sx1 = (dx + 1) * n / s;
            if (sx1 <= sx0) sx1 = sx0 + 1;
            unsigned r = 0, g = 0, b = 0, al = 0, cnt = 0;
            for (int sy = sy0; sy < sy1; sy++)
                for (int sx = sx0; sx < sx1; sx++) {
                    unsigned p = pic[sy * n + sx], pa = p >> 24;
                    r += ((p >> 16) & 255) * pa; g += ((p >> 8) & 255) * pa; b += (p & 255) * pa; al += pa; cnt++;
                }
            if (al) blend(px, py, RGB(r / al, g / al, b / al), (int)(al / cnt));
        }
    }
}
/* Aura: the cat of the logo in its round badge; pulse 0..7: a glow while she works */
static void avatar(int x, int y, int s, int pulse)
{
    if (pulse >= 0) {
        int cx = x * Q + s * Q / 2, cy = y * Q + s * Q / 2;
        disc16(cx, cy, s * Q / 2 + (2 + (pulse < 4 ? pulse : 8 - pulse)) * Q, C_ACCENT, 70);
    }
    if (s <= 28) picture(aura_badge_28, 28, x, y, s);
    else if (s <= 40) picture(aura_badge_40, 40, x, y, s);
    else picture(aura_badge_64, 64, x, y, s);
}

/* a round 28 px button with a drawn sign: '+' new chat, '*' settings (a gear), 'x' close */
static void round_button(int x, int y, char sign, int act)
{
    int c = x * Q + 14 * Q, d = y * Q + 14 * Q;
    disc16(c, d, 14 * Q, C_PILL, 255);
    if (sign == '+') {
        rect(x + 8, y + 13, 12, 2, C_ACCENT);
        rect(x + 13, y + 8, 2, 12, C_ACCENT);
    } else if (sign == 'x') {
        for (int i = -5; i <= 5; i++) { disc16(c + i * Q, d + i * Q, Q * 11 / 10, C_ACCENT, 255); disc16(c + i * Q, d - i * Q, Q * 11 / 10, C_ACCENT, 255); }
    } else {                                              /* gear: eight teeth, a ring, a hole */
        static const int tx[8] = { 0, 7, 10, 7, 0, -7, -10, -7 }, ty[8] = { -10, -7, 0, 7, 10, 7, 0, -7 };
        for (int i = 0; i < 8; i++) disc16(c + tx[i] * Q * 7 / 10, d + ty[i] * Q * 7 / 10, Q * 2, C_ACCENT, 255);
        disc16(c, d, Q * 6, C_ACCENT, 255);
        disc16(c, d, Q * 5 / 2, C_PILL, 255);
    }
    hit(x, y, 28, 28, act, 0);
}

static void draw_header(void)
{
    rect(0, 0, WIN_W, HEAD_H, C_WHITE);
    rect(0, HEAD_H - 1, WIN_W, 1, C_LINE);
    int busy = snap.state == AURA_LOADING || snap.state == AURA_THINKING || snap.state == AURA_ANSWERING;
    avatar(14, 10, 40, busy ? busy_dots % 8 : -1);
    text(F_TITLE, 66, 10, C_TEXT, view_settings ? TR("AI Assistant Settings", "AI Assistant Settings") : prefs.p.name, 0);
    char st[200];
    if (snap.state == AURA_LOADING) snprintf(st, sizeof st, "%s %d %%", state_text(), snap.progress / 10);
    else snprintf(st, sizeof st, "%s", state_text());
    text(F_SMALL, 66, 10 + lh(F_TITLE) + 2, snap.state == AURA_ERROR ? C_RED : C_GRAY, st, WIN_W - 66 - (view_settings ? 190 : 120));
    int x = WIN_W - 12 - 28;
    round_button(x, 16, 'x', A_CLOSE);
    x -= 34;
    if (view_settings) {
        x -= tw(F_BTN, TR("Zum Chat", "Back to chat")) + 24 - 28;
        button(x, 16, TR("Zum Chat", "Back to chat"), 1, A_BACK, 0);
    } else {
        round_button(x, 16, '*', A_SETTINGS);
        x -= 34;
        round_button(x, 16, '+', A_NEW);
    }
    /* the rest of the header moves the panel */
    hit(0, 0, x - 4, HEAD_H, A_DRAG, 0);
}

/* the chat: bubbles from the bottom up, scrolled by scroll_px */
struct bubble_ud { int x, y, f; ULONG c; };
static void bubble_line(const char *s, int n, int i, void *ud)
{
    struct bubble_ud *b = ud;
    textl(b->f, b->x, b->y + i * lh(b->f), b->c, s, n, 0);
}
static int max_scroll;
static void draw_chat(void)
{
    int top = HEAD_H, bottom = WIN_H - INPUT_H;
    rect(0, top, WIN_W, bottom - top, C_BG);
    int saved0 = clip_y0, saved1 = clip_y1;
    if (clip_y0 < top) clip_y0 = top;
    if (clip_y1 > bottom) clip_y1 = bottom;
    int bw = WIN_W * 70 / 100, pad = 12;
    static char lat[8192];
    /* heights first: the newest at the bottom */
    int y = bottom - 12 + scroll_px, total = 0;
    for (int i = nmsg - 1; i >= 0; i--) {
        const char *t = msgs[i].text;
        int is_last_bot = i == nmsg - 1 && !msgs[i].me && (snap.state == AURA_THINKING || snap.state == AURA_ANSWERING);
        char tmp[64];
        if (is_last_bot && !t[0]) { snprintf(tmp, sizeof tmp, "%.*s", 1 + busy_dots % 3, "..."); t = tmp; }
        to_latin1(lat, sizeof lat, t);
        int lines = wrap(F_BODY, lat, bw - 2 * pad, NULL, NULL);
        int w = 0;
        if (lines == 1) { SetFont(rp, fonts[F_BODY]); w = TextLength(rp, (STRPTR)lat, strlen(lat)) + 2 * pad; }
        else w = bw;
        if (w < 40) w = 40;
        int h = lines * lh(F_BODY) + 2 * pad - 4;
        y -= h;
        total += h + 10;
        int x = msgs[i].me ? WIN_W - 16 - w : 56;
        if (y + h >= clip_y0 && y < clip_y1) {
            if (!msgs[i].me) avatar(16, y + h - 30, 30, -1);
            rrect(x, y, w, h, 14, msgs[i].me ? C_USER : C_BOT, msgs[i].me ? C_ACCENT : C_BOT, 255);
            if (!msgs[i].me) { rrect(x, y + h, w, 1, 0, C_LINE, C_LINE, 255); }
            struct bubble_ud ud = { x + pad, y + pad - 2, F_BODY, msgs[i].me ? C_WHITE : C_TEXT };
            wrap(F_BODY, lat, bw - 2 * pad, bubble_line, &ud);
        }
        y -= 10;
    }
    max_scroll = total > bottom - top - 24 ? total - (bottom - top - 24) : 0;
    if (!nmsg) {
        int ls = WIN_W - 40 < 176 ? WIN_W - 40 : 176, cy = top + 16;
        if (banner[0] || (snap.state == AURA_ERROR && snap.error[0])) ls = 112;   /* room for the reason */
        picture(aura_logo_176, 176, (WIN_W - ls) / 2, cy, ls);
        cy += ls + 12;
        const char *hello = TR("Hallo, ich bin Aura.", "Hello, I am Aura.");
        text(F_TITLE, (WIN_W - tw(F_TITLE, hello)) / 2, cy, C_TEXT, hello, 0);
        cy += lh(F_TITLE) + 10;
        const char *sub = snap.state == AURA_IDLE || (snap.state == AURA_ERROR && !snap.model_desc[0])
            ? TR("Ich laufe komplett auf diesem Rechner, ohne Internet. Lade in den Einstellungen unter \"Modelle laden\" ein kleines Sprachmodell herunter - empfohlen: Gemma 3 1B, bei wenig Speicher Qwen2.5 0.5B.",
                 "I run entirely on this computer, without internet. Download a small language model in the settings under \"Download models\" - recommended: Gemma 3 1B, with little memory Qwen2.5 0.5B.")
            : TR("Frag mich etwas - auf Deutsch oder Englisch.", "Ask me anything - in German or English.");
        int pw = WIN_W - 48 < 500 ? WIN_W - 48 : 500;
        /* a reason why no model is loaded (memory, missing file) comes first */
        if (banner[0]) cy += para(F_BODY, (WIN_W - pw) / 2, cy, pw, C_RED, banner) + 8;
        else if (snap.state == AURA_ERROR && snap.error[0]) cy += para(F_BODY, (WIN_W - pw) / 2, cy, pw, C_RED, snap.error) + 8;
        cy += para(F_BODY, (WIN_W - pw) / 2, cy, pw, C_GRAY, sub) + 10;
        if (snap.state == AURA_IDLE || snap.state == AURA_ERROR)
            button((WIN_W - tw(F_BTN, TR("Modelle laden", "Download models")) - 24) / 2, cy, TR("Modelle laden", "Download models"), 1, A_GOTODL, 0);
    }
    clip_y0 = saved0; clip_y1 = saved1;
}

static void draw_input(void)
{
    int y0 = WIN_H - INPUT_H;
    rect(0, y0, WIN_W, INPUT_H, C_WHITE);
    rect(0, y0, WIN_W, 1, C_LINE);
    int busy = snap.state == AURA_THINKING || snap.state == AURA_ANSWERING;
    const char *bl = busy ? TR("Stopp", "Stop") : TR("Senden", "Send");
    int bwid = tw(F_BTN, bl) + 24;
    int fx = 14, fw = WIN_W - 28 - bwid - 10, fh = lh(F_BODY) + 14;
    rrect(fx, y0 + (INPUT_H - fh) / 2, fw, fh, fh / 2, C_PILL, C_PILL, 255);
    hit(fx, y0, fw, INPUT_H, A_INPUT, 0);
    int tx = fx + 14, avail = fw - 28;
    if (input[0]) {
        /* the end of what is typed, so the cursor stays visible */
        const char *s = input;
        SetFont(rp, fonts[F_BODY]);
        while (*s && TextLength(rp, (STRPTR)s, strlen(s)) > avail - 10) s++;
        textl(F_BODY, tx, y0 + (INPUT_H - font_h(F_BODY)) / 2, C_TEXT, s, (int)strlen(s), avail);
        int cx = tx + TextLength(rp, (STRPTR)s, strlen(s)) + 1;
        if (focus_field < 0) rect(cx, y0 + (INPUT_H - font_h(F_BODY)) / 2, 2, font_h(F_BODY), C_ACCENT);
    } else {
        text(F_BODY, tx, y0 + (INPUT_H - font_h(F_BODY)) / 2, C_GRAY,
             snap.state == AURA_READY ? TR("Nachricht an Aura ...", "Message to Aura ...") : state_text(), avail);
        if (focus_field < 0) rect(tx, y0 + (INPUT_H - font_h(F_BODY)) / 2, 2, font_h(F_BODY), C_ACCENT);
    }
    button(WIN_W - 14 - bwid, y0 + (INPUT_H - lh(F_BTN) - 10) / 2, bl, 1, busy ? A_STOP : A_SEND, 0);
}

/* ------------------------------------------------------------------ the settings */
enum { T_MODEL, T_DOWNLOAD, T_ANSWERS, T_PERF, T_PERSONA, T_N };
static const char *tab_name(int t)
{
    switch (t) {
    case T_MODEL: return TR("Modell", "Model");
    case T_DOWNLOAD: return TR("Modelle laden", "Download models");
    case T_ANSWERS: return TR("Antworten", "Answers");
    case T_PERF: return TR("Leistung", "Performance");
    case T_PERSONA: return TR("Persönlichkeit", "Personality");
    }
    return "";
}
enum { S_TEMP, S_TOPK, S_TOPP, S_MINP, S_REP, S_REPN, S_MAXTOK, S_SEED, S_THREADS, S_CTX, S_BATCH, S_KV, S_FA,
       S_POLL, S_LANG, S_AUTOLOAD, S_KNOW, S_N };
enum { FLD_NAME, FLD_SYSTEM };

static void fmt_mb(char *b, int n, unsigned long bytes)
{
    unsigned long mb = (bytes + 512UL * 1024) / (1024UL * 1024);
    if (mb >= 1024) snprintf(b, n, "%lu,%lu GB", mb / 1024, (mb % 1024) * 10 / 1024);
    else snprintf(b, n, "%lu MB", mb);
}
static void setting_value(int s, char *b, int n)
{
    const aura_params *p = &prefs.p;
    switch (s) {
    case S_TEMP: snprintf(b, n, "%d.%02d", (int)(p->temp * 100 + 0.5f) / 100, (int)(p->temp * 100 + 0.5f) % 100); break;
    case S_TOPK: snprintf(b, n, "%d", p->top_k); break;
    case S_TOPP: snprintf(b, n, "0.%02d", (int)(p->top_p * 100 + 0.5f) % 100 + ((p->top_p >= 0.995f) ? 0 : 0)); if (p->top_p >= 0.995f) snprintf(b, n, "1.00"); break;
    case S_MINP: snprintf(b, n, "0.%02d", (int)(p->min_p * 100 + 0.5f)); break;
    case S_REP: snprintf(b, n, "%d.%02d", (int)(p->repeat_penalty * 100 + 0.5f) / 100, (int)(p->repeat_penalty * 100 + 0.5f) % 100); break;
    case S_REPN: snprintf(b, n, "%d", p->repeat_last_n); break;
    case S_MAXTOK: snprintf(b, n, "%d", p->max_tokens); break;
    case S_SEED: if (p->seed) snprintf(b, n, "%u", p->seed); else snprintf(b, n, "%s", TR("zufällig", "random")); break;
    case S_THREADS: if (p->threads) snprintf(b, n, "%d", p->threads); else snprintf(b, n, "%s (%d)", TR("Auto", "Auto"), aura_auto_threads()); break;
    case S_CTX: snprintf(b, n, "%d", p->ctx); break;
    case S_BATCH: snprintf(b, n, "%d", p->batch); break;
    case S_KV: snprintf(b, n, "%s", p->kv_f32 ? "float (f32)" : "half (f16)"); break;
    case S_FA: snprintf(b, n, "%s", p->flash_attn > 0 ? TR("an", "on") : p->flash_attn < 0 ? "Auto" : TR("aus", "off")); break;
    case S_POLL: snprintf(b, n, "%d", p->poll); break;
    case S_LANG: snprintf(b, n, "%s", prefs.lang == 1 ? "Deutsch" : prefs.lang == 2 ? "English" : TR("wie die Frage", "as the question")); break;
    case S_AUTOLOAD: snprintf(b, n, "%s", prefs.autoload ? TR("ja", "yes") : TR("nein", "no")); break;
    case S_KNOW: snprintf(b, n, "%s", prefs.p.use_knowledge ? TR("an", "on") : TR("aus", "off")); break;
    }
}
static int setting_needs_reload(int s) { return s == S_THREADS || s == S_CTX || s == S_BATCH || s == S_KV || s == S_FA || s == S_POLL; }
static void setting_step(int s, int d)
{
    aura_params *p = &prefs.p;
    static const int ctxs[] = { 512, 1024, 2048, 3072, 4096, 8192 };
    static const int batches[] = { 32, 64, 128, 256, 512 };
    int i;
    switch (s) {
    case S_TEMP: p->temp += d * 0.05f; if (p->temp < 0) p->temp = 0; if (p->temp > 2) p->temp = 2; break;
    case S_TOPK: p->top_k += d * 5; if (p->top_k < 0) p->top_k = 0; if (p->top_k > 200) p->top_k = 200; break;
    case S_TOPP: p->top_p += d * 0.05f; if (p->top_p < 0.05f) p->top_p = 0.05f; if (p->top_p > 1) p->top_p = 1; break;
    case S_MINP: p->min_p += d * 0.01f; if (p->min_p < 0) p->min_p = 0; if (p->min_p > 0.5f) p->min_p = 0.5f; break;
    case S_REP: p->repeat_penalty += d * 0.05f; if (p->repeat_penalty < 1) p->repeat_penalty = 1; if (p->repeat_penalty > 2) p->repeat_penalty = 2; break;
    case S_REPN: p->repeat_last_n += d * 16; if (p->repeat_last_n < 0) p->repeat_last_n = 0; if (p->repeat_last_n > 512) p->repeat_last_n = 512; break;
    case S_MAXTOK: p->max_tokens += d * 64; if (p->max_tokens < 32) p->max_tokens = 32; if (p->max_tokens > 4096) p->max_tokens = 4096; break;
    case S_SEED: if (d > 0) p->seed = p->seed ? p->seed + 1 : 42; else p->seed = p->seed > 1 ? p->seed - 1 : 0; break;
    case S_THREADS: p->threads += d; if (p->threads < 0) p->threads = 0; if (p->threads > 16) p->threads = 16; break;
    case S_CTX:
        for (i = 0; i < 6 && ctxs[i] < p->ctx; i++) ;
        i += d; if (i < 0) i = 0; if (i > 5) i = 5; p->ctx = ctxs[i]; break;
    case S_BATCH:
        for (i = 0; i < 5 && batches[i] < p->batch; i++) ;
        i += d; if (i < 0) i = 0; if (i > 4) i = 4; p->batch = batches[i]; break;
    case S_KV: p->kv_f32 = !p->kv_f32; break;
    case S_FA: p->flash_attn = p->flash_attn == 0 ? 1 : p->flash_attn > 0 ? -1 : 0; break;
    case S_POLL: p->poll += d * 10; if (p->poll < 0) p->poll = 0; if (p->poll > 100) p->poll = 100; break;
    case S_LANG: prefs.lang = (prefs.lang + (d > 0 ? 1 : 2)) % 3; break;
    case S_AUTOLOAD: prefs.autoload = !prefs.autoload; break;
    case S_KNOW: p->use_knowledge = !p->use_knowledge; break;
    }
}
static const char *setting_label(int s)
{
    switch (s) {
    case S_TEMP: return TR("Temperatur (Kreativität)", "Temperature (creativity)");
    case S_TOPK: return "Top-K";
    case S_TOPP: return "Top-P";
    case S_MINP: return "Min-P";
    case S_REP: return TR("Wiederholungsstrafe", "Repeat penalty");
    case S_REPN: return TR("... über die letzten Tokens", "... over the last tokens");
    case S_MAXTOK: return TR("Längste Antwort (Tokens)", "Longest answer (tokens)");
    case S_SEED: return TR("Zufallszahl (Seed)", "Random seed");
    case S_THREADS: return TR("Threads (Kerne)", "Threads (cores)");
    case S_CTX: return TR("Kontext (Tokens)", "Context (tokens)");
    case S_BATCH: return TR("Batch beim Lesen der Frage", "Batch for reading the question");
    case S_KV: return TR("KV-Cache", "KV cache");
    case S_FA: return "Flash Attention";
    case S_POLL: return TR("Thread-Pool: aktives Warten", "Thread pool: busy wait");
    case S_LANG: return TR("Sprache", "Language");
    case S_AUTOLOAD: return TR("Modell beim Start laden", "Load the model at start");
    case S_KNOW: return TR("Wissen über Amiga, AROS und QRX", "Knowledge of Amiga, AROS and QRX");
    }
    return "";
}
static const char *setting_hint(int s)
{
    switch (s) {
    case S_TEMP: return TR("0 = immer dieselbe, sachlichste Antwort; höher = abwechslungsreicher.", "0 = always the same, most factual answer; higher = more varied.");
    case S_MAXTOK: return TR("Begrenzt die Länge und damit die Wartezeit.", "Limits the length and with it the waiting time.");
    case S_THREADS: return TR("Auto nimmt alle Kerne, die QRX OS One 64 Programmen gibt.", "Auto takes every core QRX OS One 64 gives programs.");
    case S_CTX: return TR("Wie viel vom Gespräch das Modell sieht. Mehr braucht mehr RAM.", "How much of the conversation the model sees. More needs more RAM.");
    case S_KV: return TR("float spart Umrechnungen auf der CPU, braucht doppelt so viel RAM.", "float saves conversions on the CPU, needs twice the RAM.");
    case S_POLL: return TR("Höher = schnellere Antwort, mehr Last auf dem Host.", "Higher = faster answers, more load on the host.");
    case S_KNOW: return TR("Passende Einträge aus SYS:Aura/knowledge.tsv gehen mit der Frage ans Modell.", "Matching entries of SYS:Aura/knowledge.tsv go to the model with the question.");
    }
    return NULL;
}
/* a row: label, value, - and + */
static int setting_row(int x, int y, int w, int s)
{
    char v[64];
    setting_value(s, v, sizeof v);
    rrect(x, y, w, lh(F_BODY) + 18, 10, C_WHITE, C_WHITE, 255);
    text(F_BODY, x + 14, y + 9, C_TEXT, setting_label(s), w / 2);
    int bx = x + w - 14 - 28;
    int toggle = s == S_KV || s == S_FA || s == S_AUTOLOAD || s == S_KNOW;
    if (toggle) {
        int vw = tw(F_BODY, v) + 24;
        rrect(x + w - 14 - vw, y + 5, vw, lh(F_BODY) + 8, 10, C_PILL, C_PILL, 255);
        text(F_BODY, x + w - 14 - vw + 12, y + 9, C_ACCENT, v, 0);
        hit(x + w - 14 - vw, y + 5, vw, lh(F_BODY) + 8, A_CYCLE, s);
    } else {
        rrect(bx, y + 5, 28, lh(F_BODY) + 8, 8, C_PILL, C_PILL, 255);
        text(F_BTN, bx + 10, y + 9, C_ACCENT, "+", 0);
        hit(bx, y + 5, 28, lh(F_BODY) + 8, A_INC, s);
        int vw = tw(F_BODY, v);
        text(F_BODY, bx - 12 - vw, y + 9, C_TEXT, v, 0);
        int mx = bx - 24 - vw - 28;
        rrect(mx, y + 5, 28, lh(F_BODY) + 8, 8, C_PILL, C_PILL, 255);
        text(F_BTN, mx + 11, y + 9, C_ACCENT, "-", 0);
        hit(mx, y + 5, 28, lh(F_BODY) + 8, A_DEC, s);
    }
    int h = lh(F_BODY) + 18 + 6;
    const char *hint = setting_hint(s);
    if (hint) h += para(F_SMALL, x + 14, y + h - 4, w - 28, C_GRAY, hint) + 4;
    return h;
}

static int model_ram_need(unsigned long bytes) { return (int)(aura_mem_needed(bytes, prefs.p.ctx) / (1024 * 1024)); }

static int draw_tab_model(int x, int y, int w)
{
    char b[200], m1[32], m2[32];
    fmt_mb(m1, sizeof m1, ram_free()); fmt_mb(m2, sizeof m2, ram_total());
    snprintf(b, sizeof b, TR("Arbeitsspeicher: %s frei von %s.", "Memory: %s free of %s."), m1, m2);
    text(F_BODY, x, y, C_GRAY, b, w);
    y += lh(F_BODY) + 10;
    int any = 0;
    for (int i = 0; i < nmodels; i++) {
        if (strcmp(models[i].state, "installed")) continue;
        any = 1;
        char path[160];
        model_path(&models[i], path, sizeof path);
        int active = !strcmp(path, prefs.p.model);
        int rh = lh(F_HEAD) + lh(F_SMALL) + 18;
        rrect(x, y, w, rh, 12, C_WHITE, C_WHITE, 255);
        if (active) rrect(x, y, 4, rh, 2, C_ACCENT, C_ACCENT, 255);
        text(F_HEAD, x + 16, y + 8, C_TEXT, models[i].name, w - 200);
        fmt_mb(m1, sizeof m1, models[i].bytes);
        snprintf(b, sizeof b, "%s %s · %s · %s %d MB RAM", models[i].params, models[i].quant, m1, TR("braucht etwa", "needs about"), model_ram_need(models[i].bytes));
        text(F_SMALL, x + 16, y + 10 + lh(F_HEAD), C_GRAY, b, w - 120);
        if (active && (snap.state == AURA_READY || snap.state == AURA_THINKING || snap.state == AURA_ANSWERING))
            text(F_BTN, x + w - 16 - tw(F_BTN, TR("Aktiv", "Active")), y + rh / 2 - font_h(F_BTN) / 2, C_GREEN, TR("Aktiv", "Active"), 0);
        else if (active && snap.state == AURA_LOADING)
            text(F_BTN, x + w - 16 - tw(F_BTN, TR("Lädt ...", "Loading ...")), y + rh / 2 - font_h(F_BTN) / 2, C_GRAY, TR("Lädt ...", "Loading ..."), 0);
        else {
            const char *l = TR("Verwenden", "Use");
            button(x + w - 16 - tw(F_BTN, l) - 24, y + (rh - lh(F_BTN) - 10) / 2, l, 1, A_USE, i);
        }
        y += rh + 8;
    }
    for (int i = 0; i < nlocal; i++) {
        any = 1;
        char path[160];
        snprintf(path, sizeof path, "%s/%s", AURA_MODELS_DIR, local_files[i]);
        int active = !strcmp(path, prefs.p.model);
        int rh = lh(F_HEAD) + lh(F_SMALL) + 18;
        rrect(x, y, w, rh, 12, C_WHITE, C_WHITE, 255);
        if (active) rrect(x, y, 4, rh, 2, C_ACCENT, C_ACCENT, 255);
        text(F_HEAD, x + 16, y + 8, C_TEXT, local_files[i], w - 200);
        text(F_SMALL, x + 16, y + 10 + lh(F_HEAD), C_GRAY, TR("Eigene Datei in SYS:Aura/Models", "Own file in SYS:Aura/Models"), w - 200);
        if (!active) { const char *l = TR("Verwenden", "Use"); button(x + w - 16 - tw(F_BTN, l) - 24, y + (rh - lh(F_BTN) - 10) / 2, l, 1, A_LOCALUSE, i); }
        else text(F_BTN, x + w - 16 - tw(F_BTN, TR("Aktiv", "Active")), y + rh / 2 - font_h(F_BTN) / 2, C_GREEN, TR("Aktiv", "Active"), 0);
        y += rh + 8;
    }
    if (!any) {
        y += para(F_BODY, x, y, w, C_TEXT, TR("Noch kein Modell vorhanden. Unter \"Modelle laden\" gibt es kleine Chat-Modelle zum Herunterladen; eigene .gguf-Dateien kommen nach SYS:Aura/Models.",
                                         "No model yet. \"Download models\" offers small chat models; your own .gguf files go into SYS:Aura/Models.")) + 10;
        button(x, y, TR("Modelle laden", "Download models"), 1, A_GOTODL, 0);
        y += lh(F_BTN) + 20;
    }
    y += 6;
    if (snap.state == AURA_READY || snap.state == AURA_ERROR) {
        int bwid = button(x, y, TR("Modell neu laden", "Reload the model"), 0, A_RELOAD, 0);
        if (snap.state == AURA_READY) button(x + bwid + 10, y, TR("Modell entladen", "Unload the model"), 0, A_UNLOAD, 0);
        y += lh(F_BTN) + 20;
    }
    if (snap.state == AURA_READY) {
        snprintf(b, sizeof b, TR("Geladen: %s · Kontext %d · %d Threads", "Loaded: %s · context %d · %d threads"), snap.model_desc, snap.ctx_size, snap.threads);
        text(F_SMALL, x, y, C_GRAY, b, w);
        y += lh(F_SMALL);
    }
    return y;
}

static int draw_tab_download(int x, int y, int w)
{
    char b[240], m1[32], m2[32];
    unsigned long fr = models_dir_free();
    fmt_mb(m1, sizeof m1, fr ? fr : host_free);
    fmt_mb(m2, sizeof m2, ram_total());
    if (host_ok) snprintf(b, sizeof b, TR("Freier Platz in SYS:Aura/Models: %s · RAM: %s", "Free space in SYS:Aura/Models: %s · RAM: %s"), m1, m2);
    else snprintf(b, sizeof b, "%s", TR("Herunterladen braucht die QRX-Appliance (Raspberry-Pi-Image). Hier: .gguf-Dateien selbst nach SYS:Aura/Models kopieren.",
                                      "Downloads need the QRX appliance (Raspberry Pi image). Here: copy .gguf files into SYS:Aura/Models yourself."));
    y += para(F_SMALL, x, y, w, host_ok ? C_GRAY : C_RED, b) + 8;
    for (int i = 0; i < nmodels; i++) {
        aura_model *m = &models[i];
        char d[320];
        snprintf(d, sizeof d, "%s %s: %s", lang_ui == 2 ? m->desc_en : m->desc_de, TR("Lizenz", "License"), m->license);
        int tw2 = w - 210;
        int dl = para_n(F_SMALL, -10000, -10000, tw2, C_GRAY, d, 3) / lh(F_SMALL);   /* lines only */
        int rh = lh(F_HEAD) + lh(F_SMALL) * (1 + dl) + 24;
        rrect(x, y, w, rh, 12, C_WHITE, C_WHITE, 255);
        text(F_HEAD, x + 16, y + 8, C_TEXT, m->name, tw2);
        fmt_mb(m1, sizeof m1, m->bytes);
        int need = model_ram_need(m->bytes);
        snprintf(b, sizeof b, "%s %s · %s · RAM ~%d MB", m->params, m->quant, m1, need);
        text(F_SMALL, x + 16, y + 10 + lh(F_HEAD), (unsigned long)need * 1024UL * 1024UL > ram_total() ? C_RED : C_GRAY, b, tw2);
        para_n(F_SMALL, x + 16, y + 12 + lh(F_HEAD) + lh(F_SMALL), tw2, C_GRAY, d, 3);
        int bx = x + w - 16;
        if (!strcmp(m->state, "loading")) {
            int pw = 150, py = y + rh / 2 - 4;
            rrect(bx - pw, py, pw, 8, 4, C_PILL, C_PILL, 255);
            int f = m->total ? (int)((unsigned long long)m->done * pw / m->total) : 0;
            if (f > 0) rrect(bx - pw, py, f, 8, 4, C_ACCENT2, C_ACCENT, 255);
            snprintf(b, sizeof b, "%d %%", m->total ? (int)((unsigned long long)m->done * 100 / m->total) : 0);
            text(F_SMALL, bx - pw, py - lh(F_SMALL) - 2, C_GRAY, b, 0);
        } else if (!strcmp(m->state, "installed")) {
            const char *l = TR("Löschen", "Delete");
            int bw2 = tw(F_BTN, l) + 24;
            button(bx - bw2, y + (rh - lh(F_BTN) - 10) / 2, l, 0, A_REMOVE, i);
            text(F_BTN, bx - bw2 - 12 - tw(F_BTN, TR("Installiert", "Installed")), y + rh / 2 - font_h(F_BTN) / 2, C_GREEN, TR("Installiert", "Installed"), 0);
        } else if (host_ok) {
            const char *l = !strcmp(m->state, "failed") ? TR("Erneut", "Retry") : TR("Laden", "Get");
            int bw2 = tw(F_BTN, l) + 24;
            button(bx - bw2, y + (rh - lh(F_BTN) - 10) / 2, l, 1, A_GET, i);
            if (!strcmp(m->state, "failed")) text(F_SMALL, bx - bw2 - 8 - 170, y + rh / 2 - font_h(F_SMALL) / 2, C_RED, m->msg, 166);
        }
        y += rh + 8;
    }
    return y;
}

static int draw_tab_rows(int x, int y, int w, const int *ids, int n)
{
    for (int i = 0; i < n; i++) y += setting_row(x, y, w, ids[i]);
    if (need_reload) {
        y += 4;
        y += para(F_SMALL, x, y, w, C_GRAY, TR("Diese Einstellungen gelten nach dem Neuladen des Modells.", "These settings apply once the model is reloaded.")) + 6;
        button(x, y, TR("Übernehmen und neu laden", "Apply and reload"), 1, A_RELOAD, 0);
        y += lh(F_BTN) + 10;
    }
    return y;
}

static void draw_field(int x, int y, int w, int fld, const char *label, const char *val, int lines)
{
    text(F_BODY, x, y, C_TEXT, label, w);
    y += lh(F_BODY) + 4;
    int h = lines * lh(F_BODY) + 16;
    rrect(x, y, w, h, 10, C_WHITE, C_WHITE, 255);
    if (focus_field == fld) rrect(x, y + h - 2, w, 2, 1, C_ACCENT, C_ACCENT, 255);
    int saved = clip_y1;
    if (clip_y1 > y + h - 4) clip_y1 = y + h - 4;
    para(F_BODY, x + 12, y + 8, w - 24, C_TEXT, val);
    clip_y1 = saved;
    hit(x, y, w, h, A_FIELD, fld);
}

static int draw_tab_persona(int x, int y, int w)
{
    draw_field(x, y, w, FLD_NAME, TR("Name des Assistenten", "The assistant's name"), prefs.p.name, 1);
    y += lh(F_BODY) * 2 + 28;
    y += setting_row(x, y, w, S_LANG);
    y += setting_row(x, y, w, S_AUTOLOAD);
    y += setting_row(x, y, w, S_KNOW) + 4;
    draw_field(x, y, w, FLD_SYSTEM, TR("System-Prompt (%s = Name)", "System prompt (%s = name)"), prefs.p.system, 7);
    y += lh(F_BODY) * 8 + 30;
    button(x, y, TR("Standard wiederherstellen", "Restore the default"), 0, A_DEFAULTS, 0);
    y += lh(F_BTN) + 18;
    y += para(F_SMALL, x, y, w, C_GRAY, TR("Feld anklicken und tippen; Return beendet die Eingabe. Änderungen gelten ab dem nächsten neuen Chat.",
                                           "Click a field and type; Return ends the input. Changes apply from the next new chat."));
    return y;
}

static int set_scroll, set_max;
static void draw_settings(void)
{
    int top = HEAD_H, bottom = WIN_H;
    rect(0, top, WIN_W, bottom - top, C_BG);
    rect(0, top, TAB_W, bottom - top, RGB(240, 240, 246));
    rect(TAB_W - 1, top, 1, bottom - top, C_LINE);
    int y = top + 14;
    for (int t = 0; t < T_N; t++) {
        int h = lh(F_BODY) + 14;
        if (t == tab) rrect(10, y, TAB_W - 20, h, 10, C_ACCENT, C_ACCENT2, 255);
        text(F_BODY, 24, y + 7, t == tab ? C_WHITE : C_TEXT, tab_name(t), TAB_W - 40);
        hit(10, y, TAB_W - 20, h, A_TAB, t);
        y += h + 4;
    }
    int x = TAB_W + 20, w = WIN_W - TAB_W - 40;
    int sx0 = clip_x0, sy0 = clip_y0;
    if (clip_x0 < TAB_W) clip_x0 = TAB_W;
    if (clip_y0 < top) clip_y0 = top;
    y = top + 16 - set_scroll;
    if (banner[0]) {
        int bh = para(F_SMALL, x + 12, y + 8, w - 24 - (banner_act ? 150 : 0), C_TEXT, banner) + 16;
        if (bh < lh(F_BTN) + 18) bh = lh(F_BTN) + 18;
        rrect(x, y, w, bh, 10, RGB(254, 243, 199), RGB(254, 243, 199), 255);
        para(F_SMALL, x + 12, y + 8, w - 24 - (banner_act ? 150 : 0), C_TEXT, banner);
        if (banner_act) button(x + w - 12 - tw(F_BTN, TR("Trotzdem laden", "Get anyway")) - 24, y + (bh - lh(F_BTN) - 10) / 2, TR("Trotzdem laden", "Get anyway"), 1, banner_act, banner_arg);
        y += bh + 10;
    }
    text(F_HEAD, x, y, C_TEXT, tab_name(tab), 0);
    y += lh(F_HEAD) + 10;
    static const int answers[] = { S_TEMP, S_MAXTOK, S_TOPK, S_TOPP, S_MINP, S_REP, S_REPN, S_SEED };
    static const int perf[] = { S_THREADS, S_CTX, S_BATCH, S_KV, S_POLL, S_FA };
    int end = y;
    switch (tab) {
    case T_MODEL: end = draw_tab_model(x, y, w); break;
    case T_DOWNLOAD: end = draw_tab_download(x, y, w); break;
    case T_ANSWERS: end = draw_tab_rows(x, y, w, answers, 8); break;
    case T_PERF: end = draw_tab_rows(x, y, w, perf, 6); break;
    case T_PERSONA: end = draw_tab_persona(x, y, w); break;
    }
    set_max = end + set_scroll + 16 > bottom ? end + set_scroll + 16 - bottom : 0;
    clip_x0 = sx0; clip_y0 = sy0;
}

/* ------------------------------------------------------------------ the window */
static void redraw_clip(int x0, int y0, int x1, int y1)
{
    nhits = 0; ntexts = 0;
    clip_x0 = x0; clip_y0 = y0; clip_x1 = x1; clip_y1 = y1;
    if (y0 < HEAD_H) draw_header();
    if (view_settings) { if (y1 > HEAD_H) draw_settings(); }
    else {
        if (y1 > HEAD_H && y0 < WIN_H - INPUT_H) draw_chat();
        if (y1 > WIN_H - INPUT_H) draw_input();
    }
    /* the panel has no window border: a frame of its own */
    rect(0, 0, WIN_W, 1, C_ACCENT); rect(0, WIN_H - 1, WIN_W, 1, C_ACCENT);
    rect(0, 0, 1, WIN_H, C_ACCENT); rect(WIN_W - 1, 0, 1, WIN_H, C_ACCENT);
    WritePixelArray(cv, x0, y0, WIN_W * 4, rp, win->BorderLeft + x0, win->BorderTop + y0, x1 - x0, y1 - y0, RECTFMT_ARGB);
    flush_text();
}
static void redraw(void) { redraw_clip(0, 0, WIN_W, WIN_H); }

static void apply_lang(void)
{
    lang_ui = prefs.lang == 2 ? 2 : 1;
}
static void load_model(void)
{
    aura_params ep;
    prefs_engine_params(&prefs, &ep);
    need_reload = 0;
    if (!ep.model[0]) return;
    unsigned long fsz = 0;
    BPTR l = Lock((STRPTR)ep.model, ACCESS_READ);
    if (!l) { snprintf(banner, sizeof banner, TR("Die Modelldatei fehlt: %s", "The model file is missing: %s"), ep.model); return; }
    struct FileInfoBlock *fib = AllocDosObject(DOS_FIB, NULL);
    if (fib && Examine(l, fib)) fsz = (unsigned long)fib->fib_Size;
    if (fib) FreeDosObject(DOS_FIB, fib);
    UnLock(l);
    /* With no model loaded, the free memory is all there is: refuse here, before anything is freed. With
     * one loaded, the engine checks after freeing it (aura_engine.cpp, do_load). */
    if (fsz && (snap.state == AURA_IDLE || (snap.state == AURA_ERROR && !snap.model_desc[0])) &&
        aura_mem_needed(fsz, ep.ctx) > ram_free()) {
        snprintf(banner, sizeof banner, TR("Zu wenig Arbeitsspeicher: Das Modell braucht etwa %d MB, frei sind %lu MB. Es wird nicht geladen; ein kleineres Modell oder ein kleinerer Kontext (Leistung) hilft.",
                                           "Not enough memory: the model needs about %d MB, %lu MB are free. It is not loaded; a smaller model or context (Performance) helps."),
                 model_ram_need(fsz), ram_free() / (1024 * 1024));
        return;
    }
    aura_load(&ep);
}
static void use_model(const char *path)
{
    snprintf(prefs.p.model, sizeof prefs.p.model, "%s", path);
    prefs_save(&prefs);
    msgs_clear();
    banner[0] = 0;
    load_model();
}

static void start_download(int i, int force)
{
    aura_model *m = &models[i];
    unsigned long need, fr;
    char msg[120], a[32], b[32];
    banner[0] = 0; banner_act = 0;
    set_scroll = 0;                                  /* the banner is at the top */
    (void)force;
    /* a model that cannot fit into this system's memory at all is not downloaded */
    if (aura_mem_needed(m->bytes, prefs.p.ctx) > ram_total()) {
        fmt_mb(a, sizeof a, aura_mem_needed(m->bytes, prefs.p.ctx)); fmt_mb(b, sizeof b, ram_total());
        snprintf(banner, sizeof banner, TR("%s braucht etwa %s RAM, dieses System hat %s. Es kann hier nicht laufen und wird nicht geladen.",
                                           "%s needs about %s of RAM, this system has %s. It cannot run here and is not downloaded."), m->name, a, b);
        return;
    }
    int r = models_get(i, &need, &fr, msg, sizeof msg);
    if (r == -2) {
        fmt_mb(a, sizeof a, need); fmt_mb(b, sizeof b, fr);
        snprintf(banner, sizeof banner, TR("Nicht genug Speicherplatz für %s: gebraucht %s, frei %s. Nichts wurde geladen.",
                                           "Not enough disk space for %s: needs %s, %s free. Nothing was downloaded."), m->name, a, b);
    } else if (r == -1) snprintf(banner, sizeof banner, "%s", TR("Der Host bietet keine Downloads an.", "The host offers no downloads."));
    else if (r < 0) snprintf(banner, sizeof banner, TR("Download nicht gestartet: %s", "Download not started: %s"), msg);
}

static void ask(void)
{
    if (!input[0] || snap.state != AURA_READY) return;
    static char u[1300];
    to_utf8(u, sizeof u, input);
    if (aura_ask(u) != 0) return;
    msg_add(1, u);
    msg_add(0, "");
    input[0] = 0;
}

static void on_engine(void *user) { (void)user; if (me && sig_engine >= 0) Signal(me, 1UL << sig_engine); }

/* Markdown, as small models like to write it, for a plain text bubble: "**" and "__" go, a line
 * starting with "* ", "- " or "+ " (after spaces) becomes "- ", "#" headings lose their hashes */
static void md_plain(char *s)
{
    char *r = s, *w = s;
    int line_start = 1;
    while (*r) {
        if (line_start) {
            char *t = r;
            while (*t == ' ') t++;
            if ((*t == '*' || *t == '-' || *t == '+') && t[1] == ' ') {
                *w++ = '-'; *w++ = ' ';
                r = t + 1;
                while (*r == ' ') r++;
                line_start = 0;
                continue;
            }
            if (*t == '#') { while (*t == '#') t++; while (*t == ' ') t++; r = t; }
            line_start = 0;
            continue;
        }
        if ((r[0] == '*' && r[1] == '*') || (r[0] == '_' && r[1] == '_')) { r += 2; continue; }
        if (*r == '\n') line_start = 1;
        *w++ = *r++;
    }
    *w = 0;
}

/* the answer so far into the last bubble */
static char answer_buf[16384];
static void pull_answer(void)
{
    size_t n = aura_text(answer_buf, sizeof answer_buf, 0);
    (void)n;
    static char shown[16384];
    snprintf(shown, sizeof shown, "%s", answer_buf);
    md_plain(shown);
    if (nmsg && !msgs[nmsg - 1].me) msg_set_last(shown);
}

/* panel <-> settings: the window grows or shrinks around its bottom right corner */
static int corner_r, corner_b;
static void set_view(int settings)
{
    view_settings = settings;
    int w = settings ? full_w : panel_w, h = settings ? full_h : panel_h;
    if (!win || (w == WIN_W && h == WIN_H)) return;
    corner_r = win->LeftEdge + win->Width;
    corner_b = win->TopEdge + win->Height;
    int l = corner_r - w, t = corner_b - h;
    if (l < 0) l = 0;
    if (t < 0) t = 0;
    WIN_W = w; WIN_H = h;
    ChangeWindowBox(win, l, t, w, h);
}

/* One Aura: a second start (the corner button, the home menu) asks the first through the public port
 * "AURA" to come to the front, or to go back if it is in front already, and ends. */
struct aura_msg { struct Message m; LONG cmd; };      /* 1: show or hide, 2: the settings */
static struct MsgPort *aura_port;
static int ask_running(int cmd)
{
    struct MsgPort *reply = CreateMsgPort();
    if (!reply) return 0;
    struct aura_msg am;
    memset(&am, 0, sizeof am);
    am.m.mn_ReplyPort = reply;
    am.m.mn_Length = sizeof am;
    am.cmd = cmd;
    Forbid();
    struct MsgPort *p = FindPort((STRPTR)"AURA");
    if (p) PutMsg(p, &am.m);
    Permit();
    if (p) { WaitPort(reply); GetMsg(reply); }
    DeleteMsgPort(reply);
    return p != NULL;
}

static int app_main(int argc, char **argv);
int main(int argc, char **argv)
{
    struct StackSwapStruct sss;
    struct StackSwapArgs ssa;
    ULONG size = 512 * 1024;
    UBYTE *stack = AllocVec(size, MEMF_ANY);
    if (!stack) return app_main(argc, argv);
    sss.stk_Lower = stack; sss.stk_Upper = (APTR)(stack + size); sss.stk_Pointer = (APTR)(stack + size);
    ssa.Args[0] = (IPTR)argc; ssa.Args[1] = (IPTR)argv;
    int r = (int)NewStackSwap(&sss, (LONG_FUNC)app_main, &ssa);
    FreeVec(stack);
    return r;
}

static int app_main(int argc, char **argv)
{
    IntuitionBase = (struct IntuitionBase *)OpenLibrary((STRPTR)"intuition.library", 39);
    GfxBase = (struct GfxBase *)OpenLibrary((STRPTR)"graphics.library", 39);
    DiskfontBase = OpenLibrary((STRPTR)"diskfont.library", 0);
    CyberGfxBase = OpenLibrary((STRPTR)"cybergraphics.library", 0);
    if (!IntuitionBase || !GfxBase || !CyberGfxBase) { printf("Aura needs intuition, graphics and cybergraphics.\n"); return 20; }
    const char *ask_q = NULL, *get_id = NULL;
    int quit_after = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcasecmp(argv[i], "SETTINGS")) view_settings = 1;
        else if (!strcasecmp(argv[i], "ASK") && i + 1 < argc) ask_q = argv[++i];
        else if (!strcasecmp(argv[i], "QUIT")) quit_after = 1;
        else if (!strcasecmp(argv[i], "TAB") && i + 1 < argc) { view_settings = 1; tab = atoi(argv[++i]) % T_N; }
        else if (!strcasecmp(argv[i], "GET") && i + 1 < argc) get_id = argv[++i];
        else if (!strcasecmp(argv[i], "SCROLL") && i + 1 < argc) set_scroll = atoi(argv[++i]);
    }
    if (!ask_q && ask_running(view_settings ? 2 : 1)) return 0;
    aura_port = CreateMsgPort();
    if (aura_port) { aura_port->mp_Node.ln_Name = (char *)"AURA"; aura_port->mp_Node.ln_Pri = 0; AddPort(aura_port); }
    prefs_load(&prefs);
    apply_lang();
    models_load();
    char tmp[64];
    if (host_ctl("aura-free", NULL, tmp, sizeof tmp) == 0) { host_free = strtoul(tmp, NULL, 10); char *t = strchr(tmp, '\t'); if (t) snprintf(host_dir, sizeof host_dir, "%s", t + 1); }
    /* no model chosen yet: the first installed one */
    if (!prefs.p.model[0]) {
        /* Gemma 3 1B (the best German) when it is there, else the first installed model */
        for (int i = 0; i < nmodels && !prefs.p.model[0]; i++)
            if (!strcmp(models[i].id, "gemma3-1b-q4") && !strcmp(models[i].state, "installed")) model_path(&models[i], prefs.p.model, sizeof prefs.p.model);
        for (int i = 0; i < nmodels && !prefs.p.model[0]; i++) if (!strcmp(models[i].state, "installed")) model_path(&models[i], prefs.p.model, sizeof prefs.p.model);
        if (!prefs.p.model[0] && nlocal) snprintf(prefs.p.model, sizeof prefs.p.model, "%s/%s", AURA_MODELS_DIR, local_files[0]);
    }

    struct Screen *scr = LockPubScreen(NULL);
    int sw = scr ? scr->Width : 800, sh = scr ? scr->Height : 600, bar = scr ? scr->BarHeight + 1 : 12;
    /* the space above the desktop's taskbar (40) and its corner button (48 and a margin) */
    int room_h = sh - bar - 40 - 64 - 4;
    if (panel_w > sw - 24) panel_w = sw - 24;
    if (panel_h > room_h) panel_h = room_h;
    if (panel_h < 360) panel_h = sh - bar - 8 < 360 ? sh - bar - 8 : 360;
    if (full_w > sw - 24) full_w = sw - 24;
    if (full_h > sh - bar - 48) full_h = sh - bar - 48;
    if (full_h < panel_h) full_h = panel_h;
    if (full_w < panel_w) full_w = panel_w;
    WIN_W = view_settings ? full_w : panel_w;
    WIN_H = view_settings ? full_h : panel_h;
    /* the bottom right corner: just above the corner button */
    corner_r = sw - 12;
    corner_b = sh - 40 - 64;
    if (corner_b - WIN_H < bar) corner_b = bar + WIN_H;
    win = OpenWindowTags(NULL, WA_Left, corner_r - WIN_W, WA_Top, corner_b - WIN_H, WA_Width, WIN_W, WA_Height, WIN_H,
                         WA_PubScreen, (IPTR)scr, WA_Borderless, TRUE, WA_Activate, TRUE, WA_RMBTrap, TRUE, WA_ReportMouse, TRUE,
                         WA_IDCMP, IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_INTUITICKS | IDCMP_VANILLAKEY | IDCMP_RAWKEY |
                                   IDCMP_REFRESHWINDOW | IDCMP_NEWSIZE,
                         WA_SimpleRefresh, TRUE, TAG_DONE);
    if (scr) UnlockPubScreen(NULL, scr);
    if (!win) return 20;
    cv = (ULONG *)AllocVec(full_w * full_h * 4, MEMF_ANY);
    if (!cv) { CloseWindow(win); return 20; }
    rp = win->RPort;
    open_fonts();

    me = FindTask(NULL);
    sig_engine = AllocSignal(-1);
    aura_init(on_engine, NULL);
    if (prefs.p.model[0] && (prefs.autoload || ask_q)) load_model();
    aura_snapshot(&snap);
    if (get_id) for (int i = 0; i < nmodels; i++) if (!strcmp(models[i].id, get_id)) start_download(i, 0);
    redraw();

    int done = 0, ticks = 0, asked = 0, last_state = -1, text_dirty = 0, last_text_tick = 0, head_dirty = 0;
    ULONG wsig = 1UL << win->UserPort->mp_SigBit, esig = sig_engine >= 0 ? 1UL << sig_engine : 0;
    ULONG psig = aura_port ? 1UL << aura_port->mp_SigBit : 0;
    int dragging = 0, drag_dx = 0, drag_dy = 0;
    while (!done) {
        ULONG got = Wait(wsig | esig | psig | SIGBREAKF_CTRL_C);
        int dirty = 0;
        if (got & SIGBREAKF_CTRL_C) done = 1;
        if (got & psig) {
            struct aura_msg *am;
            while ((am = (struct aura_msg *)GetMsg(aura_port))) {
                LONG cmd = am->cmd;
                ReplyMsg(&am->m);
                if (cmd == 2) { set_view(1); WindowToFront(win); ActivateWindow(win); dirty = 1; }
                else if (!win->WLayer->front) WindowToBack(win);          /* in front: away with it */
                else { WindowToFront(win); ActivateWindow(win); }
            }
        }
        if (got & esig) {
            aura_snapshot(&snap);
            if (snap.state == AURA_THINKING || snap.state == AURA_ANSWERING || (last_state == AURA_ANSWERING && snap.state == AURA_READY)) pull_answer();
            if (snap.state == AURA_READY && last_state == AURA_ANSWERING && ask_q) {
                BPTR f = Open((STRPTR)"T:aura-answer.txt", MODE_NEWFILE);
                if (f) {
                    char st[200];
                    FPuts(f, (CONST_STRPTR)answer_buf);
                    snprintf(st, sizeof st, "\n[prompt %d tokens %d ms, answer %d tokens %d ms, %d threads, %s]\n", snap.prompt_tokens,
                             (int)snap.prompt_ms, snap.gen_tokens, (int)snap.gen_ms, snap.threads, snap.model_desc);
                    FPuts(f, (CONST_STRPTR)st);
                    Close(f);
                }
                if (quit_after) done = 1;
            }
            if (snap.state == AURA_ERROR && ask_q && quit_after) {
                BPTR f = Open((STRPTR)"T:aura-answer.txt", MODE_NEWFILE);
                if (f) { FPuts(f, (CONST_STRPTR)"error: "); FPuts(f, (CONST_STRPTR)snap.error); Close(f); }
                done = 1;
            }
            if (snap.state == AURA_READY && ask_q && !asked) {
                asked = 1;
                to_latin1(input, sizeof input, ask_q);
                ask();
            }
            /* a new state: everything; only more text: the chat, a few times a second (the ggml
             * threads need the cores more than the window does) */
            if (snap.state != last_state) dirty = 1;
            else if (snap.state == AURA_LOADING) head_dirty = 1;     /* only the progress in the header */
            else if (!view_settings) text_dirty = 1;
            last_state = snap.state;
        }
        struct IntuiMessage *m;
        while ((m = (struct IntuiMessage *)GetMsg(win->UserPort))) {
            ULONG cl = m->Class;
            UWORD code = m->Code;
            int mx = m->MouseX - win->BorderLeft, my = m->MouseY - win->BorderTop;
            ReplyMsg((struct Message *)m);
            switch (cl) {
            case IDCMP_CLOSEWINDOW: done = 1; break;
            case IDCMP_REFRESHWINDOW: BeginRefresh(win); EndRefresh(win, TRUE); dirty = 1; break;
            case IDCMP_NEWSIZE: WIN_W = win->Width; WIN_H = win->Height; dirty = 1; break;
            case IDCMP_MOUSEMOVE:
                if (dragging) {
                    struct Screen *s2 = win->WScreen;
                    MoveWindow(win, s2->MouseX - drag_dx - win->LeftEdge, s2->MouseY - drag_dy - win->TopEdge);
                }
                break;
            case IDCMP_INTUITICKS:
                ticks++;
                if ((snap.state == AURA_THINKING || (snap.state == AURA_ANSWERING && !answer_buf[0])) && ticks % 10 == 0) { busy_dots++; dirty = dirty ? dirty : 2; }
                if (snap.state == AURA_LOADING && ticks % 10 == 0) { busy_dots++; if (!dirty) dirty = 4; }
                if (text_dirty && ticks - last_text_tick >= 4) { text_dirty = 0; last_text_tick = ticks; dirty = dirty == 1 ? 1 : 3; }
                /* loading: the header once a second; the model's threads need the cores */
                if (head_dirty && ticks % 10 == 0) { head_dirty = 0; if (!dirty) dirty = 4; }
                if (ticks % 5 == 0 && models_any_loading()) {
                    int fin = 0;
                    for (int i = 0; i < nmodels; i++) if (!strcmp(models[i].state, "loading")) fin |= models_poll(i);
                    if (fin) { models_load(); if (!prefs.p.model[0]) for (int i = 0; i < nmodels; i++) if (!strcmp(models[i].state, "installed")) { model_path(&models[i], prefs.p.model, sizeof prefs.p.model); prefs_save(&prefs); load_model(); break; } }
                    if (view_settings) dirty = 1;
                }
                break;
            case IDCMP_RAWKEY:
                if (view_settings) {
                    if (code == RAWKEY_NM_WHEEL_UP || code == RAWKEY_UP) set_scroll -= 48;
                    else if (code == RAWKEY_NM_WHEEL_DOWN || code == RAWKEY_DOWN) set_scroll += 48;
                    else if (code == RAWKEY_PAGEUP) set_scroll -= 300;
                    else if (code == RAWKEY_PAGEDOWN) set_scroll += 300;
                    else break;
                    if (set_scroll > set_max) set_scroll = set_max;
                    if (set_scroll < 0) set_scroll = 0;
                    dirty = 1;
                    break;
                }
                if (code == RAWKEY_NM_WHEEL_UP || code == RAWKEY_UP) { scroll_px += code == RAWKEY_UP ? 40 : 60; dirty = 1; }
                else if (code == RAWKEY_NM_WHEEL_DOWN || code == RAWKEY_DOWN) { scroll_px -= code == RAWKEY_DOWN ? 40 : 60; dirty = 1; }
                else if (code == RAWKEY_PAGEUP) { scroll_px += 300; dirty = 1; }
                else if (code == RAWKEY_PAGEDOWN) { scroll_px -= 300; dirty = 1; }
                if (scroll_px < 0) scroll_px = 0;
                if (scroll_px > max_scroll) scroll_px = max_scroll;
                break;
            case IDCMP_VANILLAKEY:
                if (focus_field >= 0) {
                    char *f = focus_field == FLD_NAME ? prefs.p.name : prefs.p.system;
                    int cap = focus_field == FLD_NAME ? (int)sizeof prefs.p.name : (int)sizeof prefs.p.system;
                    static char lat[2200];
                    to_latin1(lat, sizeof lat, f);
                    int l = (int)strlen(lat);
                    if (code == 8) { if (l) lat[l - 1] = 0; }
                    else if (code == 13 || code == 27) { focus_field = -1; prefs_save(&prefs); { aura_params ep; prefs_engine_params(&prefs, &ep); aura_update_sampling(&ep); } }
                    else if (code >= 32 && l < cap / 2 - 2) { lat[l] = (char)code; lat[l + 1] = 0; }
                    to_utf8(f, cap, lat);
                    dirty = 1;
                    break;
                }
                if (view_settings) { if (code == 27) { set_view(0); dirty = 1; } break; }
                if (code == 13) ask();
                else if (code == 27) aura_stop();
                else if (code == 8) { int l = (int)strlen(input); if (l) input[l - 1] = 0; }
                else if (code >= 32 && strlen(input) < sizeof input - 1) { int l = (int)strlen(input); input[l] = (char)code; input[l + 1] = 0; }
                dirty = 1;
                break;
            case IDCMP_MOUSEBUTTONS:
                if (code == SELECTUP) dragging = 0;
                if (code != SELECTDOWN) break;
                for (int i = nhits - 1; i >= 0; i--) {
                    if (mx < hits[i].x || my < hits[i].y || mx >= hits[i].x + hits[i].w || my >= hits[i].y + hits[i].h) continue;
                    int arg = hits[i].arg, act = hits[i].act;
                    if (act != A_FIELD && focus_field >= 0) { focus_field = -1; prefs_save(&prefs); }
                    switch (act) {
                    case A_SEND: ask(); break;
                    case A_STOP: aura_stop(); break;
                    case A_NEW: aura_new_chat(); msgs_clear(); break;
                    case A_SETTINGS: set_view(1); banner[0] = 0; banner_act = 0; models_load(); break;
                    case A_BACK: set_view(0); break;
                    case A_GOTODL: set_view(1); tab = T_DOWNLOAD; models_load(); break;
                    case A_CLOSE: done = 1; break;
                    case A_DRAG: dragging = 1; drag_dx = mx; drag_dy = my; break;
                    case A_TAB: tab = arg; set_scroll = 0; banner[0] = 0; banner_act = 0; if (tab <= T_DOWNLOAD) models_load(); break;
                    case A_DEC: case A_INC: case A_CYCLE:
                        setting_step(arg, act == A_DEC ? -1 : 1);
                        if (arg == S_LANG) { apply_lang(); prefs_match_language(&prefs); }
                        if (setting_needs_reload(arg)) need_reload = 1;
                        prefs_save(&prefs);
                        { aura_params ep; prefs_engine_params(&prefs, &ep); aura_update_sampling(&ep); }
                        break;
                    case A_FIELD: focus_field = arg; break;
                    case A_USE: { char p[160]; model_path(&models[arg], p, sizeof p); use_model(p); } break;
                    case A_LOCALUSE: { char p[160]; snprintf(p, sizeof p, "%s/%s", AURA_MODELS_DIR, local_files[arg]); use_model(p); } break;
                    case A_GET: start_download(arg, 0); break;
                    case A_FORCE: start_download(arg, 1); break;
                    case A_REMOVE: {
                        char p[160];
                        model_path(&models[arg], p, sizeof p);
                        if (!strcmp(p, prefs.p.model) && snap.state != AURA_IDLE) {
                            snprintf(banner, sizeof banner, "%s", TR("Das aktive Modell kann nicht gelöscht werden. Erst ein anderes verwenden oder entladen.",
                                                                     "The active model cannot be deleted. Use or unload another one first."));
                            break;
                        }
                        models_remove(arg); models_load();
                    } break;
                    case A_RELOAD: msgs_clear(); banner[0] = 0; load_model(); break;
                    case A_UNLOAD: { aura_params empty; prefs_engine_params(&prefs, &empty); empty.model[0] = 0; } aura_shutdown(); aura_init(on_engine, NULL); msgs_clear(); break;
                    case A_DEFAULTS: { aura_params d; aura_params_default(&d); snprintf(d.system, sizeof d.system, "%s", aura_default_system(prefs.lang == 1)); memcpy(prefs.p.system, d.system, sizeof d.system); memcpy(prefs.p.name, d.name, sizeof d.name); prefs_save(&prefs); aura_params ep; prefs_engine_params(&prefs, &ep); aura_update_sampling(&ep); } break;
                    case A_INPUT: break;
                    }
                    aura_snapshot(&snap);
                    dirty = 1;
                    break;
                }
                break;
            }
        }
        if (!done) {
            if (dirty == 1) { redraw(); text_dirty = 0; }
            else if (dirty == 2) {                       /* the animation: the avatar (and the loading text) */
                redraw_clip(0, 0, WIN_W, HEAD_H);
                if (!view_settings && nmsg && (snap.state == AURA_THINKING || snap.state == AURA_ANSWERING)) redraw_clip(0, HEAD_H, WIN_W, WIN_H - INPUT_H);
            }
            else if (dirty == 3) redraw_clip(0, HEAD_H, WIN_W, WIN_H - INPUT_H);
            else if (dirty == 4) redraw_clip(0, 0, WIN_W, HEAD_H);
        }
    }
    aura_shutdown();
    if (aura_port) {
        RemPort(aura_port);
        struct Message *m;
        while ((m = GetMsg(aura_port))) ReplyMsg(m);
        DeleteMsgPort(aura_port);
    }
    if (sig_engine >= 0) FreeSignal(sig_engine);
    for (int i = 0; i < npens; i++) ReleasePen(win->WScreen->ViewPort.ColorMap, pens[i].pen);
    CloseWindow(win);
    for (int i = 0; i < F_N; i++) if (fonts[i]) CloseFont(fonts[i]);
    msgs_clear();
    FreeVec(cv);
    if (DiskfontBase) CloseLibrary(DiskfontBase);
    CloseLibrary(CyberGfxBase);
    CloseLibrary((struct Library *)GfxBase);
    CloseLibrary((struct Library *)IntuitionBase);
    return 0;
}
