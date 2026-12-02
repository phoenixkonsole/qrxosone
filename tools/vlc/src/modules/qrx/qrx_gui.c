/*****************************************************************************
 * qrx_gui.c: the player window of KittyPlay (VLC for QRX OS One 64)
 *****************************************************************************
 * Copyright (C) 2026 QRX OS One
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 *
 * One Intuition window on the Workbench screen: the video on top, a control
 * bar below (open, previous, play/pause, stop, next, the position bar with
 * the times, volume, full screen). Drawn like the QRX App Store: an ARGB
 * canvas written with WritePixelArray, the text on top with diskfont's Open
 * Sans when it is installed. Files come from the ASL requester, from the
 * command line, or dropped on the window from the desktop (AppWindow).
 * Everything here is integer arithmetic: the 68100EC64 has no FPU.
 *
 * Keys: Space play/pause, S stop, N/P next/previous, Left/Right -10s/+10s,
 * Shift+Left/Right -1min/+1min, Up/Down volume, M mute, F or a double click
 * full screen, Esc leaves full screen, O open, Q quit.
 *****************************************************************************/

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <vlc_common.h>
#include <vlc_plugin.h>
#include <vlc_interface.h>
#include <vlc_playlist.h>
#include <vlc_input.h>
#include <vlc_url.h>
#include <vlc_aout.h>
#include <stdatomic.h>

#include "qrx_ui.h"
#include "kittyplay_logo.h"   /* tools/vlc/branding/make-branding.py */

/* Library bases under our own names: under their usual names AROS's autoinit
 * would open the libraries at program start and complain when one (the
 * workbench.library for drag and drop) is missing; this module opens them
 * itself and copes without the optional ones. */
#define IntuitionBase qrxgui_IntuitionBase
#define GfxBase       qrxgui_GfxBase
#define CyberGfxBase  qrxgui_CyberGfxBase
#define AslBase       qrxgui_AslBase
#define DiskfontBase  qrxgui_DiskfontBase
#define WorkbenchBase qrxgui_WorkbenchBase

#include <aros/symbolsets.h>
#undef AROS_LIBREQ           /* the inline calls would ask autoinit for them */
#define AROS_LIBREQ(base, ver)

#include <exec/types.h>
#include <exec/ports.h>
#include <intuition/intuition.h>
#include <graphics/rastport.h>
#include <graphics/text.h>
#include <cybergraphx/cybergraphics.h>
#include <libraries/asl.h>
#include <workbench/workbench.h>
#include <workbench/startup.h>
#include <devices/inputevent.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/cybergraphics.h>
#include <proto/asl.h>
#include <proto/diskfont.h>
#include <proto/workbench.h>
#include <proto/dos.h>

qrx_ui_t qrx_ui = { .lock = VLC_STATIC_MUTEX };

/* library bases for this task */
struct IntuitionBase *IntuitionBase;
struct GfxBase *GfxBase;
struct Library *CyberGfxBase, *AslBase, *DiskfontBase, *WorkbenchBase;

#define BAR_H   52      /* the control bar under the video */
#define MIN_W   480
#define MIN_VH  120     /* smallest video area */
#define RGB(r, g, b) (((ULONG)(r) << 16) | ((ULONG)(g) << 8) | (ULONG)(b))
#define C_BAR     RGB(28, 28, 32)
#define C_BAR_TOP RGB(44, 44, 50)
#define C_BTN     RGB(225, 225, 230)
#define C_BTN_DIM RGB(120, 120, 128)
#define C_ACCENT  RGB(255, 136, 0)
#define C_TRACK   RGB(70, 70, 78)
#define C_TEXT    RGB(220, 220, 225)
#define C_SUB     RGB(150, 150, 158)

enum { B_OPEN, B_PREV, B_PLAY, B_STOP, B_NEXT, B_SEEK, B_VOL, B_FULL, B_N };

struct intf_sys_t
{
    vlc_thread_t thread;
    struct Task *task;
    BYTE tick_sig;
    vlc_timer_t timer;
    atomic_bool quit;
    atomic_bool done;       /* the thread has left its loop for good */

    playlist_t *pl;
    struct Screen *scr;
    struct Window *win;
    struct MsgPort *app_port;
    struct AppWindow *app_win;
    struct TextFont *font;
    ULONG *cv;              /* the bar's canvas, cv_w x BAR_H */
    int cv_w;
    int iw, ih;             /* the window's inside */
    int bx[B_N], bw[B_N];   /* the buttons' x and width in the bar */
    bool fullscreen;
    int norm_x, norm_y, norm_w, norm_h;  /* the window before full screen */
    bool dragging;          /* the position bar is being dragged */
    vlc_tick_t drag_time;
    unsigned last_src_w, last_src_h;
    ULONG last_secs, last_click_s, last_click_us;
    char title[256];
    struct { ULONG rgb; LONG pen; } pens[16];
    int npens;
};

/* ------------------------------------------------------------ drawing */

static inline void px(intf_sys_t *sys, int x, int y, ULONG c)
{
    if (x >= 0 && y >= 0 && x < sys->cv_w && y < BAR_H)
        sys->cv[y * sys->cv_w + x] = c;
}

static void rect(intf_sys_t *sys, int x, int y, int w, int h, ULONG c)
{
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++)
            px(sys, i, j, c);
}

/* a filled disc, radius r, with a one pixel soft edge (integer) */
static void disc(intf_sys_t *sys, int cx, int cy, int r, ULONG c)
{
    for (int y = -r; y <= r; y++)
        for (int x = -r; x <= r; x++)
            if (x * x + y * y <= r * r)
                px(sys, cx + x, cy + y, c);
}

/* a triangle pointing right (dir 1) or left (dir -1), height h, centred */
static void tri(intf_sys_t *sys, int cx, int cy, int h, int dir, ULONG c)
{
    int w = h * 7 / 8;
    for (int i = 0; i < w; i++)
    {
        int half = (h / 2) * (w - i) / w;
        int x = dir > 0 ? cx - w / 2 + i : cx + w / 2 - i;
        for (int y = -half; y <= half; y++)
            px(sys, x, cy + y, c);
    }
}

/* a triangle pointing up, height h, centred */
static void tri_up(intf_sys_t *sys, int cx, int cy, int h, ULONG c)
{
    for (int i = 0; i < h; i++)
    {
        int half = i * 7 / 8;
        for (int x = -half; x <= half; x++)
            px(sys, cx + x, cy - h / 2 + i, c);
    }
}

static LONG pen_of(intf_sys_t *sys, ULONG rgb)
{
    for (int i = 0; i < sys->npens; i++)
        if (sys->pens[i].rgb == rgb)
            return sys->pens[i].pen;
    struct ColorMap *cm = sys->win->WScreen->ViewPort.ColorMap;
    LONG p = ObtainBestPen(cm, ((rgb >> 16) & 255) * 0x01010101UL,
                           ((rgb >> 8) & 255) * 0x01010101UL, (rgb & 255) * 0x01010101UL,
                           OBP_Precision, (IPTR)PRECISION_EXACT, TAG_DONE);
    if (p < 0)
        p = 1;
    if (sys->npens < 16)
    {
        sys->pens[sys->npens].rgb = rgb;
        sys->pens[sys->npens].pen = p;
        sys->npens++;
    }
    return p;
}

static void text(intf_sys_t *sys, int x, int y, ULONG c, const char *s, int maxw)
{
    struct RastPort *rp = sys->win->RPort;
    int n = strlen(s);
    if (maxw < 0)
        return;
    if (maxw > 0)
        while (n > 0 && TextLength(rp, (STRPTR)s, n) > maxw)
            n--;
    SetAPen(rp, pen_of(sys, c));
    SetDrMd(rp, JAM1);
    Move(rp, sys->win->BorderLeft + x, sys->win->BorderTop + y + rp->TxBaseline);
    Text(rp, (STRPTR)s, n);
}

static int text_w(intf_sys_t *sys, const char *s)
{
    return TextLength(sys->win->RPort, (STRPTR)s, strlen(s));
}

static void fmt_time(char *buf, size_t n, vlc_tick_t t)
{
    long long s = t > 0 ? t / CLOCK_FREQ : 0;
    if (s >= 3600)
        snprintf(buf, n, "%lld:%02lld:%02lld", s / 3600, (s / 60) % 60, s % 60);
    else
        snprintf(buf, n, "%lld:%02lld", s / 60, s % 60);
}

static int vol_percent(intf_sys_t *sys)
{
    float v = playlist_VolumeGet(sys->pl);     /* 0..2, one float per redraw */
    return v < 0.f ? 100 : (int)(v * 100.f + .5f);
}

/* layout of the bar: buttons left, volume and full screen right, the
 * position bar in between */
static void layout(intf_sys_t *sys)
{
    int x = 10;
    const int w[] = { 34, 34, 42, 34, 34 };
    for (int b = B_OPEN; b <= B_NEXT; b++)
    {
        sys->bx[b] = x;
        sys->bw[b] = w[b];
        x += w[b] + 4;
    }
    sys->bw[B_FULL] = 34;
    sys->bx[B_FULL] = sys->cv_w - 10 - 34;
    sys->bw[B_VOL] = 90;
    sys->bx[B_VOL] = sys->bx[B_FULL] - 12 - 90;
    sys->bx[B_SEEK] = x + 12;
    sys->bw[B_SEEK] = sys->bx[B_VOL] - 16 - sys->bx[B_SEEK];
    if (sys->bw[B_SEEK] < 40)
        sys->bw[B_SEEK] = 40;
}

static void draw_bar(intf_sys_t *sys)
{
    if (sys->fullscreen || sys->win == NULL || sys->cv == NULL)
        return;
    playlist_t *pl = sys->pl;
    input_thread_t *in = playlist_CurrentInput(pl);
    vlc_tick_t len = 0, time = 0;
    bool playing = false;
    if (in != NULL)
    {
        len = var_GetInteger(in, "length");
        time = sys->dragging ? sys->drag_time : var_GetInteger(in, "time");
        playing = var_GetInteger(in, "state") == PLAYING_S;
    }

    rect(sys, 0, 0, sys->cv_w, BAR_H, C_BAR);
    rect(sys, 0, 0, sys->cv_w, 1, C_BAR_TOP);
    const int cy = BAR_H / 2;
    ULONG fg = in ? C_BTN : C_BTN_DIM;

    /* open: a folder-like tray with an arrow up */
    int x = sys->bx[B_OPEN] + sys->bw[B_OPEN] / 2;
    rect(sys, x - 9, cy + 6, 19, 3, C_BTN);
    tri_up(sys, x, cy - 4, 9, C_BTN);
    rect(sys, x - 2, cy - 1, 5, 6, C_BTN);
    /* previous, next */
    x = sys->bx[B_PREV] + sys->bw[B_PREV] / 2;
    rect(sys, x - 8, cy - 7, 3, 15, fg);
    tri(sys, x + 2, cy, 15, -1, fg);
    x = sys->bx[B_NEXT] + sys->bw[B_NEXT] / 2;
    tri(sys, x - 2, cy, 15, 1, fg);
    rect(sys, x + 6, cy - 7, 3, 15, fg);
    /* play / pause: a disc in the accent colour */
    x = sys->bx[B_PLAY] + sys->bw[B_PLAY] / 2;
    disc(sys, x, cy, 18, C_ACCENT);
    if (playing)
    {
        rect(sys, x - 6, cy - 8, 4, 17, RGB(255, 255, 255));
        rect(sys, x + 2, cy - 8, 4, 17, RGB(255, 255, 255));
    }
    else
        tri(sys, x + 2, cy, 18, 1, RGB(255, 255, 255));
    /* stop */
    x = sys->bx[B_STOP] + sys->bw[B_STOP] / 2;
    rect(sys, x - 6, cy - 6, 13, 13, fg);
    /* position bar */
    int sx = sys->bx[B_SEEK], sw = sys->bw[B_SEEK];
    int ty = cy - 2;
    rect(sys, sx, ty, sw, 4, C_TRACK);
    if (len > 0)
    {
        int done = (int)(time * sw / len);
        if (done > sw) done = sw;
        rect(sys, sx, ty, done, 4, C_ACCENT);
        disc(sys, sx + done, ty + 2, 6, C_BTN);
    }
    /* volume: a speaker and a bar */
    int vx = sys->bx[B_VOL];
    int vol = vol_percent(sys);
    bool muted = playlist_MuteGet(pl) > 0;
    rect(sys, vx, cy - 3, 5, 7, C_BTN);
    tri(sys, vx + 7, cy, 13, -1, C_BTN);
    int vbw = sys->bw[B_VOL] - 20;
    rect(sys, vx + 20, ty, vbw, 4, C_TRACK);
    int vd = (vol > 125 ? 125 : vol) * vbw / 125;
    rect(sys, vx + 20, ty, vd, 4, muted ? C_BTN_DIM : C_BTN);
    /* full screen: four corners */
    x = sys->bx[B_FULL] + sys->bw[B_FULL] / 2;
    rect(sys, x - 8, cy - 8, 6, 2, fg); rect(sys, x - 8, cy - 8, 2, 6, fg);
    rect(sys, x + 3, cy - 8, 6, 2, fg); rect(sys, x + 7, cy - 8, 2, 6, fg);
    rect(sys, x - 8, cy + 7, 6, 2, fg); rect(sys, x - 8, cy + 3, 2, 6, fg);
    rect(sys, x + 3, cy + 7, 6, 2, fg); rect(sys, x + 7, cy + 3, 2, 6, fg);

    WritePixelArray(sys->cv, 0, 0, sys->cv_w * 4, sys->win->RPort,
                    sys->win->BorderLeft, sys->win->BorderTop + sys->ih - BAR_H,
                    sys->cv_w, BAR_H, RECTFMT_ARGB);

    /* the times over the position bar, the title */
    char a[32], b[32];
    fmt_time(a, sizeof a, time);
    fmt_time(b, sizeof b, len);
    int fy = sys->ih - BAR_H + 3;
    if (in != NULL)
    {
        char t[72];
        snprintf(t, sizeof t, "%s / %s", a, b);
        int tw = text_w(sys, t);
        if (tw <= sw)
            text(sys, sx + sw - tw, fy, C_SUB, t, 0);
        int room = sw - tw - 12;    /* the title only where it fits */
        if (room >= 40)
            text(sys, sx, fy, C_TEXT, sys->title, room);
    }
    else if (sw >= 40)
        text(sys, sx, fy, C_SUB, "Open a file (O) or drop it on the window", sw);
    char v[16];
    snprintf(v, sizeof v, muted ? "mute" : "%d%%", vol);
    text(sys, vx + 20, fy, C_SUB, v, 0);

    if (in != NULL)
        vlc_object_release(in);
}

/* the video area, black, with a hint while there is no video */
static void draw_idle(intf_sys_t *sys)
{
    if (sys->win == NULL)
        return;
    int vh = sys->fullscreen ? sys->ih : sys->ih - BAR_H;
    vlc_mutex_lock(&qrx_ui.lock);
    bool video = qrx_ui.vd != NULL;
    vlc_mutex_unlock(&qrx_ui.lock);
    if (video || vh <= 0)
        return;
    FillPixelArray(sys->win->RPort, sys->win->BorderLeft, sys->win->BorderTop,
                   sys->iw, vh, 0x000000);
    /* the KittyPlay emblem with the name under it, when there is room for both */
    const char *h = QRXVLC_APP_NAME;
    const int ls = KITTYPLAY_LOGO_SIZE, gap = 6, th = 14;
    if (vh >= ls + gap + th + 8 && sys->iw >= ls + 8)
    {
        int lx = (sys->iw - ls) / 2, ly = (vh - ls - gap - th) / 2;
        WritePixelArray((APTR)kittyplay_logo, 0, 0, ls * 4, sys->win->RPort,
                        sys->win->BorderLeft + lx, sys->win->BorderTop + ly, ls, ls, RECTFMT_ARGB);
        text(sys, (sys->iw - text_w(sys, h)) / 2, ly + ls + gap, C_ACCENT, h, 0);
    }
    else
        text(sys, (sys->iw - text_w(sys, h)) / 2, vh / 2 - 8, C_SUB, h, 0);
}

/* the video rectangle for qrx_vout, after a change of the window */
static void publish_area(intf_sys_t *sys)
{
    struct Window *w = sys->win;
    sys->iw = w->Width - w->BorderLeft - w->BorderRight;
    sys->ih = w->Height - w->BorderTop - w->BorderBottom;
    vlc_mutex_lock(&qrx_ui.lock);
    qrx_ui.win = w;
    qrx_ui.fullscreen = sys->fullscreen;
    qrx_ui.vx = w->BorderLeft;
    qrx_ui.vy = w->BorderTop;
    qrx_ui.vw = sys->iw;
    qrx_ui.vh = sys->fullscreen ? sys->ih : sys->ih - BAR_H;
    if (qrx_ui.vh < 0)
        qrx_ui.vh = 0;
    if (qrx_ui.resized != NULL)
        qrx_ui.resized(qrx_ui.vd);
    vlc_mutex_unlock(&qrx_ui.lock);

    if (sys->cv_w != sys->iw)
    {
        free(sys->cv);
        sys->cv_w = sys->iw > 0 ? sys->iw : 1;
        sys->cv = malloc(sizeof (ULONG) * sys->cv_w * BAR_H);
    }
    layout(sys);
}

#define IDCMP_FLAGS (IDCMP_CLOSEWINDOW | IDCMP_NEWSIZE | IDCMP_MOUSEBUTTONS | \
                     IDCMP_MOUSEMOVE | IDCMP_VANILLAKEY | IDCMP_RAWKEY | \
                     IDCMP_REFRESHWINDOW | IDCMP_INTUITICKS)

static struct Window *open_window(intf_sys_t *sys, bool full, int x, int y, int w, int h)
{
    struct Window *win;
    if (full)
        win = OpenWindowTags(NULL, WA_PubScreen, (IPTR)sys->scr,
            WA_Left, (IPTR)0, WA_Top, (IPTR)0, WA_Width, (IPTR)sys->scr->Width, WA_Height, (IPTR)sys->scr->Height,
            WA_Borderless, (IPTR)TRUE, WA_Activate, (IPTR)TRUE, WA_RMBTrap, (IPTR)TRUE,
            WA_ReportMouse, (IPTR)TRUE, WA_IDCMP, (IPTR)IDCMP_FLAGS,
            WA_SmartRefresh, (IPTR)TRUE, TAG_DONE);
    else
        win = OpenWindowTags(NULL, WA_PubScreen, (IPTR)sys->scr,
            WA_Title, (IPTR)QRXVLC_APP_NAME,
            x >= 0 ? WA_Left : TAG_IGNORE, (IPTR)x, y >= 0 ? WA_Top : TAG_IGNORE, (IPTR)y,
            WA_InnerWidth, (IPTR)w, WA_InnerHeight, (IPTR)h,
            WA_DragBar, (IPTR)TRUE, WA_DepthGadget, (IPTR)TRUE, WA_CloseGadget, (IPTR)TRUE,
            WA_SizeGadget, (IPTR)TRUE, WA_SizeBBottom, (IPTR)TRUE, WA_Activate, (IPTR)TRUE,
            WA_MinWidth, (IPTR)MIN_W, WA_MinHeight, (IPTR)(MIN_VH + BAR_H + 30),
            WA_MaxWidth, (IPTR)~0UL, WA_MaxHeight, (IPTR)~0UL, WA_ReportMouse, (IPTR)TRUE,
            WA_IDCMP, (IPTR)IDCMP_FLAGS, WA_SmartRefresh, (IPTR)TRUE, TAG_DONE);
    if (win != NULL && sys->font != NULL)
        SetFont(win->RPort, sys->font);
    return win;
}

static void attach_app_window(intf_sys_t *sys)
{
    if (WorkbenchBase != NULL && sys->app_port != NULL && sys->win != NULL)
        sys->app_win = AddAppWindow(1, 0, sys->win, sys->app_port, TAG_DONE);
}

static void detach_app_window(intf_sys_t *sys)
{
    if (sys->app_win != NULL)
    {
        RemoveAppWindow(sys->app_win);
        sys->app_win = NULL;
    }
}

/* full screen: a borderless window the size of the screen, without the bar */
static void set_fullscreen(intf_sys_t *sys, bool on)
{
    if (on == sys->fullscreen)
        return;
    struct Window *old = sys->win, *neu;
    if (on)
    {
        sys->norm_x = old->LeftEdge; sys->norm_y = old->TopEdge;
        sys->norm_w = sys->iw; sys->norm_h = sys->ih;
        neu = open_window(sys, true, 0, 0, 0, 0);
    }
    else
        neu = open_window(sys, false, sys->norm_x, sys->norm_y, sys->norm_w, sys->norm_h);
    if (neu == NULL)
        return;
    detach_app_window(sys);
    vlc_mutex_lock(&qrx_ui.lock);   /* qrx_vout must not draw into the old one */
    qrx_ui.win = neu;
    vlc_mutex_unlock(&qrx_ui.lock);
    CloseWindow(old);
    sys->win = neu;
    sys->fullscreen = on;
    sys->npens = 0;
    attach_app_window(sys);
    FillPixelArray(neu->RPort, neu->BorderLeft, neu->BorderTop,
                   neu->Width - neu->BorderLeft - neu->BorderRight,
                   neu->Height - neu->BorderTop - neu->BorderBottom, 0);
    publish_area(sys);
    draw_idle(sys);
    draw_bar(sys);
}

/* a new video: the window takes its size, within the screen */
static void fit_video(intf_sys_t *sys)
{
    vlc_mutex_lock(&qrx_ui.lock);
    unsigned w = qrx_ui.src_w, h = qrx_ui.src_h;
    unsigned sn = qrx_ui.sar_num, sd = qrx_ui.sar_den;
    vlc_mutex_unlock(&qrx_ui.lock);
    if (w == sys->last_src_w && h == sys->last_src_h)
        return;
    sys->last_src_w = w; sys->last_src_h = h;
    if (w == 0 || h == 0 || sys->fullscreen)
        return;
    if (sn && sd)
        w = (uint64_t)w * sn / sd;
    struct Window *win = sys->win;
    int bw = win->BorderLeft + win->BorderRight, bh = win->BorderTop + win->BorderBottom;
    int maxw = sys->scr->Width - bw - 16, maxh = sys->scr->Height - bh - BAR_H - 16;
    if ((int)w > maxw) { h = (uint64_t)h * maxw / w; w = maxw; }
    if ((int)h > maxh) { w = (uint64_t)w * maxh / h; h = maxh; }
    if ((int)w < MIN_W) w = MIN_W;
    int nw = w + bw, nh = h + BAR_H + bh;
    int nx = win->LeftEdge, ny = win->TopEdge;
    if (nx + nw > sys->scr->Width) nx = sys->scr->Width - nw;
    if (ny + nh > sys->scr->Height) ny = sys->scr->Height - nh;
    if (nx < 0) nx = 0;
    if (ny < 0) ny = 0;
    ChangeWindowBox(win, nx, ny, nw, nh);   /* IDCMP_NEWSIZE follows */
}

static void update_title(intf_sys_t *sys)
{
    input_thread_t *in = playlist_CurrentInput(sys->pl);
    char t[256] = "";
    if (in != NULL)
    {
        input_item_t *item = input_GetItem(in);
        char *name = item ? input_item_GetTitleFbName(item) : NULL;
        if (name)
            snprintf(t, sizeof t, "%s", name);
        free(name);
        vlc_object_release(in);
    }
    if (strcmp(t, sys->title))
    {
        snprintf(sys->title, sizeof sys->title, "%s", t);
        static char wt[300];
        snprintf(wt, sizeof wt, t[0] ? "%s - " QRXVLC_APP_NAME : QRXVLC_APP_NAME, t);
        if (!sys->fullscreen)
            SetWindowTitles(sys->win, (CONST_STRPTR)wt, (CONST_STRPTR)~0);
    }
}

/* ------------------------------------------------------------ actions */

static void add_path(intf_sys_t *sys, const char *path, bool play)
{
    char *uri = strstr(path, "://") ? strdup(path) : vlc_path2uri(path, NULL);
    if (uri != NULL)
    {
        playlist_Add(sys->pl, uri, play);
        free(uri);
    }
}

static void open_files(intf_sys_t *sys)
{
    if (AslBase == NULL)
        return;
    struct FileRequester *fr = AllocAslRequestTags(ASL_FileRequest,
        ASLFR_Window, (IPTR)sys->win, ASLFR_TitleText, (IPTR)"Open media",
        ASLFR_DoMultiSelect, (IPTR)TRUE, ASLFR_RejectIcons, (IPTR)TRUE, TAG_DONE);
    if (fr == NULL)
        return;
    if (AslRequest(fr, NULL))
    {
        char path[1024];
        bool first = true;
        if (fr->fr_NumArgs > 0)
            for (LONG i = 0; i < fr->fr_NumArgs; i++)
            {
                snprintf(path, sizeof path, "%s", fr->fr_Drawer);
                AddPart((STRPTR)path, fr->fr_ArgList[i].wa_Name, sizeof path);
                add_path(sys, path, first);
                first = false;
            }
        else if (fr->fr_File && fr->fr_File[0])
        {
            snprintf(path, sizeof path, "%s", fr->fr_Drawer);
            AddPart((STRPTR)path, fr->fr_File, sizeof path);
            add_path(sys, path, true);
        }
    }
    FreeAslRequest(fr);
}

static void seek_by(intf_sys_t *sys, vlc_tick_t delta)
{
    input_thread_t *in = playlist_CurrentInput(sys->pl);
    if (in == NULL)
        return;
    var_SetInteger(in, "time-offset", delta);
    vlc_object_release(in);
}

static void seek_to_x(intf_sys_t *sys, int x, bool commit)
{
    input_thread_t *in = playlist_CurrentInput(sys->pl);
    if (in == NULL)
        return;
    vlc_tick_t len = var_GetInteger(in, "length");
    int rel = x - sys->bx[B_SEEK];
    if (rel < 0) rel = 0;
    if (rel > sys->bw[B_SEEK]) rel = sys->bw[B_SEEK];
    if (len > 0)
    {
        sys->drag_time = len * rel / sys->bw[B_SEEK];
        if (commit)
            var_SetInteger(in, "time", sys->drag_time);
    }
    vlc_object_release(in);
}

static void volume_to_x(intf_sys_t *sys, int x)
{
    int vbw = sys->bw[B_VOL] - 20;
    int rel = x - (sys->bx[B_VOL] + 20);
    if (rel < 0) rel = 0;
    if (rel > vbw) rel = vbw;
    int pct = rel * 125 / vbw;
    playlist_VolumeSet(sys->pl, pct / 100.f);
    if (playlist_MuteGet(sys->pl) > 0)
        playlist_MuteSet(sys->pl, false);
}

static void key(intf_sys_t *sys, intf_thread_t *intf, UWORD code, UWORD qual, bool raw)
{
    playlist_t *pl = sys->pl;
    bool shift = (qual & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT)) != 0;
    if (raw)
    {
        switch (code)
        {
            case 0x4F: seek_by(sys, shift ? -60 * CLOCK_FREQ : -10 * CLOCK_FREQ); break;
            case 0x4E: seek_by(sys, shift ? 60 * CLOCK_FREQ : 10 * CLOCK_FREQ); break;
            case 0x4C: playlist_VolumeUp(pl, 1, NULL); break;
            case 0x4D: playlist_VolumeDown(pl, 1, NULL); break;
        }
        return;
    }
    switch (code)
    {
        case ' ': playlist_TogglePause(pl); break;
        case 's': case 'S': playlist_Stop(pl); break;
        case 'n': case 'N': playlist_Next(pl); break;
        case 'p': case 'P': playlist_Prev(pl); break;
        case 'm': case 'M': playlist_MuteToggle(pl); break;
        case 'f': case 'F': set_fullscreen(sys, !sys->fullscreen); break;
        case 27:
            if (sys->fullscreen) set_fullscreen(sys, false);
            break;
        case 'o': case 'O': open_files(sys); break;
        case 'q': case 'Q': libvlc_Quit(intf->obj.libvlc); break;
    }
}

static void button(intf_sys_t *sys, intf_thread_t *intf, int x, int y, bool down,
                   ULONG s, ULONG us)
{
    (void) intf;
    int vh = sys->fullscreen ? sys->ih : sys->ih - BAR_H;
    int ix = x - sys->win->BorderLeft, iy = y - sys->win->BorderTop;
    if (!down)
    {
        if (sys->dragging)
        {
            seek_to_x(sys, ix, true);
            sys->dragging = false;
        }
        return;
    }
    if (iy < vh)
    {   /* a double click in the video: full screen */
        if (DoubleClick(sys->last_click_s, sys->last_click_us, s, us))
            set_fullscreen(sys, !sys->fullscreen);
        sys->last_click_s = s; sys->last_click_us = us;
        return;
    }
    playlist_t *pl = sys->pl;
    for (int b = 0; b < B_N; b++)
    {
        if (ix < sys->bx[b] || ix >= sys->bx[b] + sys->bw[b])
            continue;
        switch (b)
        {
            case B_OPEN: open_files(sys); break;
            case B_PREV: playlist_Prev(pl); break;
            case B_PLAY:
            {
                input_thread_t *in = playlist_CurrentInput(pl);
                if (in == NULL)
                    playlist_Play(pl);
                else
                {
                    playlist_TogglePause(pl);
                    vlc_object_release(in);
                }
                break;
            }
            case B_STOP: playlist_Stop(pl); break;
            case B_NEXT: playlist_Next(pl); break;
            case B_SEEK: sys->dragging = true; seek_to_x(sys, ix, false); break;
            case B_VOL: volume_to_x(sys, ix); break;
            case B_FULL: set_fullscreen(sys, true); break;
        }
        break;
    }
}

/* ------------------------------------------------------------ the thread */

/* four times a second: the times and the position bar move */
static void Tick(void *data)
{
    intf_sys_t *sys = data;
    Signal(sys->task, 1UL << sys->tick_sig);
}

static void handle_appmsg(intf_sys_t *sys)
{
    struct AppMessage *am;
    bool first = true;
    while ((am = (struct AppMessage *)GetMsg(sys->app_port)) != NULL)
    {
        for (LONG i = 0; i < am->am_NumArgs; i++)
        {
            char path[1024];
            if (NameFromLock(am->am_ArgList[i].wa_Lock, (STRPTR)path, sizeof path))
            {
                if (am->am_ArgList[i].wa_Name && am->am_ArgList[i].wa_Name[0])
                    AddPart((STRPTR)path, am->am_ArgList[i].wa_Name, sizeof path);
                add_path(sys, path, first);
                first = false;
            }
        }
        ReplyMsg((struct Message *)am);
    }
}

static void *Thread(void *data)
{
    intf_thread_t *intf = data;
    intf_sys_t *sys = intf->p_sys;

    sys->task = FindTask(NULL);
    sys->tick_sig = AllocSignal(-1);
    sys->scr = LockPubScreen(NULL);
    if (sys->scr == NULL || sys->tick_sig < 0)
        goto out;

    if (DiskfontBase != NULL)
    {
        struct TextAttr ta = { (STRPTR)"Open Sans Semibold.font", 13, 0, 0 };
        sys->font = OpenDiskFont(&ta);
    }
    int w = var_InheritInteger(intf, "qrx-gui-width");
    int h = var_InheritInteger(intf, "qrx-gui-height");
    sys->win = open_window(sys, false, -1, -1, w, h + BAR_H);
    if (sys->win == NULL)
    {
        msg_Err(intf, "cannot open the player window");
        goto out;
    }
    sys->app_port = WorkbenchBase ? CreateMsgPort() : NULL;
    attach_app_window(sys);
    publish_area(sys);
    draw_idle(sys);
    draw_bar(sys);

    if (vlc_timer_create(&sys->timer, Tick, sys) == 0)
        vlc_timer_schedule(sys->timer, false, CLOCK_FREQ / 4, CLOCK_FREQ / 4);
    else
        sys->timer = NULL;

    while (!atomic_load(&sys->quit))
    {
        ULONG wsig = 1UL << sys->win->UserPort->mp_SigBit;
        ULONG asig = sys->app_port ? 1UL << sys->app_port->mp_SigBit : 0;
        ULONG got = Wait(wsig | asig | (1UL << sys->tick_sig) | SIGBREAKF_CTRL_C);
        if (got & SIGBREAKF_CTRL_C)
            break;
        if (got & asig)
            handle_appmsg(sys);

        bool redraw = (got & (1UL << sys->tick_sig)) != 0;
        struct IntuiMessage *m;
        while (sys->win && (m = (struct IntuiMessage *)GetMsg(sys->win->UserPort)) != NULL)
        {
            ULONG cls = m->Class;
            UWORD code = m->Code, qual = m->Qualifier;
            int mx = m->MouseX, my = m->MouseY;
            ULONG secs = m->Seconds, micros = m->Micros;
            ReplyMsg((struct Message *)m);
            switch (cls)
            {
                case IDCMP_CLOSEWINDOW:
                    libvlc_Quit(intf->obj.libvlc);
                    break;
                case IDCMP_NEWSIZE:
                    publish_area(sys);
                    draw_idle(sys);
                    redraw = true;
                    break;
                case IDCMP_REFRESHWINDOW:
                    BeginRefresh(sys->win);
                    EndRefresh(sys->win, TRUE);
                    draw_idle(sys);
                    redraw = true;
                    break;
                case IDCMP_MOUSEBUTTONS:
                    if (code == SELECTDOWN || code == SELECTUP)
                        button(sys, intf, mx, my, code == SELECTDOWN, secs, micros);
                    redraw = true;
                    break;
                case IDCMP_MOUSEMOVE:
                    if (sys->dragging)
                    {
                        seek_to_x(sys, mx - sys->win->BorderLeft, false);
                        redraw = true;
                    }
                    break;
                case IDCMP_VANILLAKEY:
                    key(sys, intf, code, qual, false);
                    redraw = true;
                    break;
                case IDCMP_RAWKEY:
                    if (!(code & IECODE_UP_PREFIX))
                    {
                        key(sys, intf, code, qual, true);
                        redraw = true;
                    }
                    break;
            }
            /* set_fullscreen() may have replaced the window: its port too */
        }
        if (redraw)
        {
            fit_video(sys);
            update_title(sys);
            if (!sys->fullscreen)
                draw_bar(sys);
            draw_idle(sys);
        }
    }

out:
    if (sys->timer != NULL)
        vlc_timer_destroy(sys->timer);
    detach_app_window(sys);
    if (sys->app_port != NULL)
    {
        struct Message *msg;
        while ((msg = GetMsg(sys->app_port)) != NULL)
            ReplyMsg(msg);
        DeleteMsgPort(sys->app_port);
    }
    vlc_mutex_lock(&qrx_ui.lock);
    qrx_ui.win = NULL;
    vlc_mutex_unlock(&qrx_ui.lock);
    if (sys->win != NULL)
    {
        for (int i = 0; i < sys->npens; i++)
            ReleasePen(sys->win->WScreen->ViewPort.ColorMap, sys->pens[i].pen);
        CloseWindow(sys->win);
    }
    if (sys->font != NULL)
        CloseFont(sys->font);
    if (sys->scr != NULL)
        UnlockPubScreen(NULL, sys->scr);
    if (sys->tick_sig >= 0)
        FreeSignal(sys->tick_sig);
    free(sys->cv);
    if (!atomic_load(&sys->quit))
        libvlc_Quit(intf->obj.libvlc);      /* the window is gone: so is the player */
    atomic_store(&sys->done, true);
    return NULL;
}

static int OpenGui(vlc_object_t *obj)
{
    intf_thread_t *intf = (intf_thread_t *)obj;

    IntuitionBase = (struct IntuitionBase *)OpenLibrary("intuition.library", 39);
    GfxBase = (struct GfxBase *)OpenLibrary("graphics.library", 39);
    CyberGfxBase = OpenLibrary("cybergraphics.library", 40);
    if (IntuitionBase == NULL || GfxBase == NULL || CyberGfxBase == NULL)
    {
        msg_Err(intf, "needs intuition, graphics and cybergraphics.library");
        goto error;
    }
    AslBase = OpenLibrary("asl.library", 39);
    DiskfontBase = OpenLibrary("diskfont.library", 39);
    WorkbenchBase = OpenLibrary("workbench.library", 39);

    intf_sys_t *sys = calloc(1, sizeof (*sys));
    if (unlikely(sys == NULL))
        goto error;
    sys->pl = pl_Get(intf);
    sys->tick_sig = -1;
    atomic_init(&sys->quit, false);
    atomic_init(&sys->done, false);
    intf->p_sys = sys;

    if (vlc_clone(&sys->thread, Thread, intf, VLC_THREAD_PRIORITY_LOW))
    {
        free(sys);
        goto error;
    }
    return VLC_SUCCESS;

error:
    if (WorkbenchBase) CloseLibrary(WorkbenchBase);
    if (DiskfontBase) CloseLibrary(DiskfontBase);
    if (AslBase) CloseLibrary(AslBase);
    if (CyberGfxBase) CloseLibrary(CyberGfxBase);
    if (GfxBase) CloseLibrary((struct Library *)GfxBase);
    if (IntuitionBase) CloseLibrary((struct Library *)IntuitionBase);
    WorkbenchBase = DiskfontBase = AslBase = CyberGfxBase = NULL;
    GfxBase = NULL; IntuitionBase = NULL;
    return VLC_EGENERIC;
}

static void CloseGui(vlc_object_t *obj)
{
    intf_thread_t *intf = (intf_thread_t *)obj;
    intf_sys_t *sys = intf->p_sys;

    /* AROS has no cancellation inside Wait(): a signal ends the loop */
    atomic_store(&sys->quit, true);
    while (sys->task == NULL && !atomic_load(&sys->done))
        msleep(1000);
    if (!atomic_load(&sys->done))
        Signal(sys->task, SIGBREAKF_CTRL_C);
    vlc_join(sys->thread, NULL);
    free(sys);

    if (WorkbenchBase) CloseLibrary(WorkbenchBase);
    if (DiskfontBase) CloseLibrary(DiskfontBase);
    if (AslBase) CloseLibrary(AslBase);
    CloseLibrary(CyberGfxBase);
    CloseLibrary((struct Library *)GfxBase);
    CloseLibrary((struct Library *)IntuitionBase);
}

vlc_module_begin ()
    set_shortname ("QRX")
    set_description ("QRX OS One 64 player window")
    set_category (CAT_INTERFACE)
    set_subcategory (SUBCAT_INTERFACE_MAIN)
    add_integer ("qrx-gui-width", 640, "Window width", "Width of the video area at start.", true)
    add_integer ("qrx-gui-height", 360, "Window height", "Height of the video area at start.", true)
    set_capability ("interface", 100)
    set_callbacks (OpenGui, CloseGui)
vlc_module_end ()
