/*****************************************************************************
 * qrxvlc.c: KittyPlay, the program (VLC media player 3.0.24 for QRX OS One 64)
 *****************************************************************************
 * Copyright (C) 2026 QRX OS One
 * Based on bin/vlc.c of VLC (Copyright (C) 1998-2008 the VideoLAN team).
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the Free
 * Software Foundation; either version 2 of the License, or (at your option)
 * any later version.
 *
 *   qrxvlc [options] [file or URL ...]     the player window (qrx_gui)
 *   qrxvlc -I dummy file                   no window but the video's
 * All modules are in the program (vlc_static_modules, modules.h is written
 * by tools/vlc/gen-modules.py from tools/vlc/modules.list).
 *****************************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdlib.h>
#include <pthread.h>
#include <semaphore.h>
#include <vlc/vlc.h>

#include "modules.h"    /* vlc_static_modules[] */

static sem_t quit;

static void exit_handler(void *data)
{
    (void) data;
    sem_post(&quit);
}

int main(int argc, char **argv)
{
    const char *args[argc + 8];
    int n = 0;
    bool has_intf = false;

    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "-I") || !strncmp(argv[i], "--intf", 6) ||
            !strncmp(argv[i], "-I", 2))
            has_intf = true;

    /* the defaults for this machine; options on the command line come later and win */
    args[n++] = "--no-ignore-config";
    args[n++] = "--avcodec-threads=0";          /* one decoding thread per core */
    args[n++] = "--avcodec-skip-idct=0";
    args[n++] = "--avcodec-fast";               /* FFmpeg's non-spec-compliant speedups */
    args[n++] = "--avcodec-hurry-up";           /* skip work when late */
    args[n++] = "--avcodec-skiploopfilter=1";   /* no H.264 deblocking on non-reference frames */
    args[n++] = "--swscale-mode=0";             /* fast bilinear scaling, integer only */
    args[n++] = "--no-video-title-show";        /* no OSD text (no FreeType) */
#if !defined(QRX_FPU) || QRX_FPU == 0
    args[n++] = "--no-audio-time-stretch";      /* no scaletempo: float DSP, soft float */
#endif
    args[n++] = "--no-sub-autodetect-file";     /* no subtitle renderer yet */
    if (!has_intf)
        args[n++] = "--intf=qrx_gui";

    const int fixed = n;
    for (int i = 1; i < argc; i++)
        args[n++] = argv[i];
    (void) fixed;

    if (getenv("QRXVLC_DEBUG")) fprintf(stderr, "QRXDBG main=%p\n", (void *)main);
    sem_init(&quit, 0, 0);
    libvlc_instance_t *vlc = libvlc_new(n, args);
    if (vlc == NULL)
    {
        fprintf(stderr, "qrxvlc: cannot start VLC\n");
        return 20;
    }
    libvlc_set_exit_handler(vlc, exit_handler, NULL);
    libvlc_set_user_agent(vlc, "KittyPlay", "KittyPlay/1.0 LibVLC/3.0.24 QRX-OS-One-64");
    libvlc_set_app_id(vlc, "org.qrxosone.kittyplay", "1.0", "kittyplay");

    if (libvlc_add_intf(vlc, NULL) != 0)
    {
        libvlc_release(vlc);
        return 20;
    }
    libvlc_playlist_play(vlc, -1, 0, NULL);

    sem_wait(&quit);
    libvlc_release(vlc);
    return 0;
}
