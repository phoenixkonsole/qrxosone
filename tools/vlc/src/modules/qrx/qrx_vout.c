/*****************************************************************************
 * qrx_vout.c: video output for QRX OS One 64 (Intuition window, RTG)
 *****************************************************************************
 * Copyright (C) 2026 QRX OS One
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 2.1 of the License, or
 * (at your option) any later version.
 *
 * Pictures are 32-bit XRGB in the byte order cybergraphics' RECTFMT_ARGB
 * reads (big endian), already scaled to the size they take in the window:
 * the core's converter (i420_rgb, swscale for other chromas) does the colour
 * conversion and the scaling in one pass into this module's pictures, and
 * Display() writes them with one WritePixelArray. No further copy, and no
 * floating point anywhere on the way (the 68100EC64 has no FPU).
 *
 * The window is the one of the QRX interface (qrx_gui, see qrx_ui.h), or
 * this module's own when there is no interface.
 *****************************************************************************/

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <vlc_common.h>
#include <vlc_plugin.h>
#include <vlc_vout_display.h>
#include <vlc_picture_pool.h>

#include "qrx_ui.h"

#include <exec/types.h>
#include <intuition/intuition.h>
#include <cybergraphx/cybergraphics.h>
#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/cybergraphics.h>

struct vout_display_sys_t
{
    picture_pool_t *pool;
    struct Window *own;         /* our own window, when there is no interface */
    struct Library *cgfx;
    struct Library *intui;
    struct Library *gfx;
    int last_x, last_y, last_w, last_h;  /* where the last picture went */
    bool size_changed;
};

/* the libraries for this task (AROS keeps the bases per opener) */
#define CyberGfxBase  (sys->cgfx)
#define IntuitionBase ((struct IntuitionBase *)sys->intui)
#define GfxBase       ((struct GfxBase *)sys->gfx)

static void ResizedCb(void *opaque)
{
    vout_display_t *vd = opaque;
    vd->sys->size_changed = true;
    vout_display_SendEventPicturesInvalid(vd);
}

/* The video area: the interface's, or our own window's inside. */
static void Area(vout_display_t *vd, struct Window **win, int *x, int *y,
                 int *w, int *h)
{
    vout_display_sys_t *sys = vd->sys;
    if (sys->own != NULL)
    {
        *win = sys->own;
        *x = sys->own->BorderLeft;
        *y = sys->own->BorderTop;
        *w = sys->own->Width - sys->own->BorderLeft - sys->own->BorderRight;
        *h = sys->own->Height - sys->own->BorderTop - sys->own->BorderBottom;
        return;
    }
    *win = qrx_ui.win;
    *x = qrx_ui.vx; *y = qrx_ui.vy; *w = qrx_ui.vw; *h = qrx_ui.vh;
}

/* vd->fmt: RV32 at the size the picture takes in the video area. */
static void SetFormat(vout_display_t *vd)
{
    vout_display_sys_t *sys = vd->sys;
    struct Window *win;
    int x, y, w, h;

    vlc_mutex_lock(&qrx_ui.lock);
    Area(vd, &win, &x, &y, &w, &h);
    vlc_mutex_unlock(&qrx_ui.lock);
    if (w < 16) w = 16;
    if (h < 16) h = 16;

    vout_display_cfg_t cfg = *vd->cfg;
    cfg.display.width = w;
    cfg.display.height = h;
    cfg.is_display_filled = true;   /* fit the area, keep the aspect */
    vout_display_place_t place;
    vout_display_PlacePicture(&place, &vd->source, &cfg, false);

    video_format_t fmt = vd->fmt;
    fmt.i_chroma = VLC_CODEC_RGB32;
    fmt.i_rmask = 0x00ff0000;       /* big endian: bytes X R G B = RECTFMT_ARGB */
    fmt.i_gmask = 0x0000ff00;
    fmt.i_bmask = 0x000000ff;
    fmt.i_width = fmt.i_visible_width = (place.width + 1) & ~1;
    fmt.i_height = fmt.i_visible_height = (place.height + 1) & ~1;
    fmt.i_x_offset = fmt.i_y_offset = 0;
    fmt.i_sar_num = fmt.i_sar_den = 1;
    fmt.orientation = ORIENT_NORMAL;
    vd->fmt = fmt;
    sys->size_changed = false;
}

static picture_pool_t *Pool(vout_display_t *vd, unsigned count)
{
    vout_display_sys_t *sys = vd->sys;
    if (sys->pool == NULL)
        sys->pool = picture_pool_NewFromFormat(&vd->fmt, count);
    return sys->pool;
}

/* black bars around the picture, only where the picture does not cover */
static void Bars(vout_display_sys_t *sys, struct RastPort *rp, int ax, int ay,
                 int aw, int ah, int px, int py, int pw, int ph)
{
    if (aw <= 0 || ah <= 0)
        return;
    if (py > ay) FillPixelArray(rp, ax, ay, aw, py - ay, 0x000000);
    if (py + ph < ay + ah) FillPixelArray(rp, ax, py + ph, aw, ay + ah - py - ph, 0x000000);
    if (px > ax) FillPixelArray(rp, ax, py, px - ax, ph, 0x000000);
    if (px + pw < ax + aw) FillPixelArray(rp, px + pw, py, ax + aw - px - pw, ph, 0x000000);
}

static void Display(vout_display_t *vd, picture_t *pic, subpicture_t *sub)
{
    vout_display_sys_t *sys = vd->sys;
    struct Window *win;
    int x, y, w, h;

    vlc_mutex_lock(&qrx_ui.lock);
    Area(vd, &win, &x, &y, &w, &h);
    if (win != NULL && w > 0 && h > 0)
    {
        int pw = vd->fmt.i_visible_width, ph = vd->fmt.i_visible_height;
        if (pw > w) pw = w;
        if (ph > h) ph = h;
        int px = x + (w - pw) / 2, py = y + (h - ph) / 2;
        struct RastPort *rp = win->RPort;
        if (px != sys->last_x || py != sys->last_y || pw != sys->last_w ||
            ph != sys->last_h)
        {
            Bars(sys, rp, x, y, w, h, px, py, pw, ph);
            sys->last_x = px; sys->last_y = py; sys->last_w = pw; sys->last_h = ph;
        }
        WritePixelArray(pic->p[0].p_pixels, 0, 0, pic->p[0].i_pitch, rp,
                        px, py, pw, ph, RECTFMT_ARGB);
    }
    vlc_mutex_unlock(&qrx_ui.lock);

    picture_Release(pic);
    if (sub != NULL)
        subpicture_Delete(sub);
}

static int Control(vout_display_t *vd, int query, va_list args)
{
    vout_display_sys_t *sys = vd->sys;

    switch (query)
    {
        case VOUT_DISPLAY_CHANGE_DISPLAY_SIZE:
        case VOUT_DISPLAY_CHANGE_DISPLAY_FILLED:
        case VOUT_DISPLAY_CHANGE_ZOOM:
        case VOUT_DISPLAY_CHANGE_SOURCE_ASPECT:
        case VOUT_DISPLAY_CHANGE_SOURCE_CROP:
            vout_display_SendEventPicturesInvalid(vd);
            return VLC_SUCCESS;

        case VOUT_DISPLAY_RESET_PICTURES:
            if (sys->pool != NULL)
                picture_pool_Release(sys->pool);
            sys->pool = NULL;
            sys->last_w = sys->last_h = -1;
            SetFormat(vd);
            return VLC_SUCCESS;

        default:
            (void) args;
            return VLC_EGENERIC;
    }
}

/* Our own window, only without the interface. Its events are polled from
 * the video thread: close ends playback, a resize asks for new pictures. */
static void Manage(vout_display_t *vd)
{
    vout_display_sys_t *sys = vd->sys;
    if (sys->own == NULL)
        return;
    struct IntuiMessage *m;
    while ((m = (struct IntuiMessage *)GetMsg(sys->own->UserPort)) != NULL)
    {
        ULONG cls = m->Class;
        UWORD code = m->Code;
        ReplyMsg((struct Message *)m);
        switch (cls)
        {
            case IDCMP_CLOSEWINDOW:
                vout_display_SendEventClose(vd);
                break;
            case IDCMP_NEWSIZE:
                FillPixelArray(sys->own->RPort, sys->own->BorderLeft, sys->own->BorderTop,
                               sys->own->Width - sys->own->BorderLeft - sys->own->BorderRight,
                               sys->own->Height - sys->own->BorderTop - sys->own->BorderBottom, 0);
                vout_display_SendEventPicturesInvalid(vd);
                break;
            case IDCMP_VANILLAKEY:
                if (code == 27 || code == 'q')
                    vout_display_SendEventClose(vd);
                else if (code == ' ')
                    vout_display_SendEventKey(vd, ' ');
                else if (code == 'f')
                    vout_display_SendEventKey(vd, 'f');
                break;
        }
    }
}

static int OpenVout(vlc_object_t *obj)
{
    vout_display_t *vd = (vout_display_t *)obj;
    vout_display_sys_t *sys = calloc(1, sizeof (*sys));
    if (unlikely(sys == NULL))
        return VLC_ENOMEM;

    sys->intui = OpenLibrary("intuition.library", 39);
    sys->gfx = OpenLibrary("graphics.library", 39);
    sys->cgfx = OpenLibrary("cybergraphics.library", 40);
    if (!sys->intui || !sys->gfx || !sys->cgfx)
    {
        msg_Err(vd, "needs intuition, graphics and cybergraphics.library");
        goto error;
    }
    vd->sys = sys;
    sys->last_w = sys->last_h = -1;

    vlc_mutex_lock(&qrx_ui.lock);
    bool have_ui = qrx_ui.win != NULL;
    if (have_ui)
    {
        qrx_ui.vd = vd;
        qrx_ui.resized = ResizedCb;
        qrx_ui.src_w = vd->source.i_visible_width;
        qrx_ui.src_h = vd->source.i_visible_height;
        qrx_ui.sar_num = vd->source.i_sar_num;
        qrx_ui.sar_den = vd->source.i_sar_den;
    }
    vlc_mutex_unlock(&qrx_ui.lock);

    if (!have_ui)
    {
        unsigned w = vd->source.i_visible_width, h = vd->source.i_visible_height;
        if (vd->source.i_sar_num && vd->source.i_sar_den)
            w = (uint64_t)w * vd->source.i_sar_num / vd->source.i_sar_den;
        sys->own = OpenWindowTags(NULL,
            WA_Title, (IPTR)QRXVLC_APP_NAME, WA_InnerWidth, (IPTR)w, WA_InnerHeight, (IPTR)h,
            WA_DragBar, (IPTR)TRUE, WA_DepthGadget, (IPTR)TRUE, WA_CloseGadget, (IPTR)TRUE,
            WA_SizeGadget, (IPTR)TRUE, WA_SizeBBottom, (IPTR)TRUE, WA_Activate, (IPTR)TRUE,
            WA_MinWidth, (IPTR)160, WA_MinHeight, (IPTR)120, WA_MaxWidth, (IPTR)~0UL, WA_MaxHeight, (IPTR)~0UL,
            WA_IDCMP, (IPTR)(IDCMP_CLOSEWINDOW | IDCMP_NEWSIZE | IDCMP_VANILLAKEY),
            WA_SmartRefresh, (IPTR)TRUE, WA_NoCareRefresh, (IPTR)TRUE, TAG_DONE);
        if (sys->own == NULL)
        {
            msg_Err(vd, "cannot open a window");
            goto error;
        }
    }

    SetFormat(vd);
    vd->info.has_pictures_invalid = true;
    vd->pool = Pool;
    vd->prepare = NULL;
    vd->display = Display;
    vd->control = Control;
    vd->manage = Manage;   /* our own window only; deprecated, but the only hook without a window module */
    return VLC_SUCCESS;

error:
    if (sys->cgfx) CloseLibrary(sys->cgfx);
    if (sys->gfx) CloseLibrary(sys->gfx);
    if (sys->intui) CloseLibrary(sys->intui);
    free(sys);
    return VLC_EGENERIC;
}

static void CloseVout(vlc_object_t *obj)
{
    vout_display_t *vd = (vout_display_t *)obj;
    vout_display_sys_t *sys = vd->sys;

    vlc_mutex_lock(&qrx_ui.lock);
    if (qrx_ui.vd == vd)
    {
        qrx_ui.vd = NULL;
        qrx_ui.resized = NULL;
        qrx_ui.src_w = qrx_ui.src_h = 0;
    }
    vlc_mutex_unlock(&qrx_ui.lock);

    if (sys->pool != NULL)
        picture_pool_Release(sys->pool);
    if (sys->own != NULL)
        CloseWindow(sys->own);
    CloseLibrary(sys->cgfx);
    CloseLibrary(sys->gfx);
    CloseLibrary(sys->intui);
    free(sys);
}

vlc_module_begin ()
    set_shortname ("QRX video")
    set_description ("QRX OS One 64 video output (Intuition, cybergraphics)")
    set_category (CAT_VIDEO)
    set_subcategory (SUBCAT_VIDEO_VOUT)
    set_capability ("vout display", 200)
    set_callbacks (OpenVout, CloseVout)
vlc_module_end ()
