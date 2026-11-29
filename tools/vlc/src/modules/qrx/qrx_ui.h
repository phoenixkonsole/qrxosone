/*****************************************************************************
 * qrx_ui.h: what the QRX VLC window (qrx_gui) shares with its video output
 *****************************************************************************
 * Copyright (C) 2026 QRX OS One
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 *
 * All modules are linked into one program (static modules), so the window
 * of the interface and the video output meet through this one object:
 * the interface owns the Intuition window and keeps the video rectangle up
 * to date; the video output draws its pictures into that rectangle. Without
 * the interface (qrxvlc -I dummy) the video output opens its own window.
 *****************************************************************************/
#ifndef QRX_UI_H
#define QRX_UI_H

#include <vlc_common.h>
#include <vlc_threads.h>

struct Window;

/* The name in window titles. "VLC" is VideoLAN's trademark: see tools/vlc/README.md
 * ("Name und Marke") before an App Store release under that name. */
#ifndef QRXVLC_APP_NAME
# define QRXVLC_APP_NAME "VLC media player"
#endif

typedef struct qrx_ui
{
    vlc_mutex_t lock;
    struct Window *win;     /* the player window, NULL while there is none */
    int vx, vy, vw, vh;     /* the video area, in the window's inner coordinates */
    bool fullscreen;
    /* set by the video output while it shows pictures (under lock) */
    void *vd;               /* vout_display_t * */
    void (*resized)(void *vd);  /* called under lock when the video area changes */
    unsigned src_w, src_h;  /* the picture size the video output last got */
    unsigned sar_num, sar_den;
} qrx_ui_t;

/* the one instance, defined in qrx_gui.c; its lock is always valid */
extern qrx_ui_t qrx_ui;

/* board registers of the 68100EC64 (docs/armithlon/68100ec64.md, "ARMithlon board") */
#define QRX_BOARD_BASE   0xFFFFFFFF00000000UL
#define QRX_BOARD_MAGIC  0x5152584543363442UL   /* "QRXEC64B" */
#define QRX_BOARD_Q(off) (*(volatile uint64_t *)(QRX_BOARD_BASE + (off)))
#define QRX_BOARD_L(off) (*(volatile uint32_t *)(QRX_BOARD_BASE + (off)))

#endif
