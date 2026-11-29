/*****************************************************************************
 * qrx_aout.c: audio output for QRX OS One 64 (the 68100EC64 board's sound)
 *****************************************************************************
 * Copyright (C) 2026 QRX OS One
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation; either version 2.1 of the License, or
 * (at your option) any later version.
 *
 * The board plays 48 kHz stereo; a frame is one big-endian word left << 16 |
 * right, which is exactly VLC's S16N stereo on this big-endian CPU: blocks go
 * to the host as they are, without a copy or a conversion.
 *   $500 .q  address of a run of frames      $508 .l  number of frames
 *   $50C .l  write: queue the run; read: frames the last write took
 *   $510 .l  frames queued and not played    $514 .l  the sample rate
 * The host's ring holds 65536 frames. To keep pause, seek and volume quick,
 * this module keeps at most qrx-aout-latency milliseconds queued there.
 *****************************************************************************/

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <vlc_common.h>
#include <vlc_plugin.h>
#include <vlc_aout.h>

#include "qrx_ui.h"

#define REG_ADDR   0x500
#define REG_COUNT  0x508
#define REG_QUEUE  0x50C
#define REG_QUEUED 0x510
#define REG_RATE   0x514
#define RING       65536

struct aout_sys_t
{
    unsigned rate;
    unsigned max_queued;    /* frames */
    float soft_gain;
    bool soft_mute;
};

#include "../audio_output/volume.h"

static unsigned queued(void)
{
    return QRX_BOARD_L(REG_QUEUED);
}

static int TimeGet(audio_output_t *aout, vlc_tick_t *delay)
{
    aout_sys_t *sys = aout->sys;
    *delay = (vlc_tick_t)queued() * CLOCK_FREQ / sys->rate;
    return 0;
}

/* Waits until the ring has room for n frames below the latency limit. */
static void WaitRoom(aout_sys_t *sys, unsigned n)
{
    unsigned limit = sys->max_queued > n ? sys->max_queued - n : 0;
    for (;;)
    {
        unsigned q = queued();
        if (q <= limit)
            return;
        /* sleep about the time the surplus takes to play, at least 2 ms */
        vlc_tick_t t = (vlc_tick_t)(q - limit) * CLOCK_FREQ / sys->rate;
        msleep(t < 2000 ? 2000 : t);
    }
}

static void Play(audio_output_t *aout, block_t *block)
{
    aout_sys_t *sys = aout->sys;
    const uint8_t *p = block->p_buffer;
    unsigned frames = block->i_buffer / 4;

    while (frames > 0)
    {
        unsigned n = frames > 4096 ? 4096 : frames;
        WaitRoom(sys, n);
        QRX_BOARD_Q(REG_ADDR) = (uint64_t)(uintptr_t)p;
        QRX_BOARD_L(REG_COUNT) = n;
        QRX_BOARD_L(REG_QUEUE) = 1;
        unsigned took = QRX_BOARD_L(REG_QUEUE);
        if (took == 0)
        {
            msleep(2000);      /* the ring is full: the host plays behind */
            continue;
        }
        if (took > n)
            took = n;
        p += (size_t)took * 4;
        frames -= took;
    }
    block_Release(block);
}

static void Pause(audio_output_t *aout, bool paused, vlc_tick_t date)
{
    /* the host's ring cannot be held: at most max_queued frames play on */
    (void) aout; (void) paused; (void) date;
}

static void Flush(audio_output_t *aout, bool wait)
{
    aout_sys_t *sys = aout->sys;
    if (wait)
        while (queued() > 0)
            msleep((vlc_tick_t)queued() * CLOCK_FREQ / sys->rate + 1000);
}

static int Start(audio_output_t *aout, audio_sample_format_t *restrict fmt)
{
    aout_sys_t *sys = aout->sys;

    if (!AOUT_FMT_LINEAR(fmt))
        return VLC_EGENERIC;        /* no S/PDIF pass-through */

    fmt->i_format = VLC_CODEC_S16N;
    fmt->i_rate = sys->rate;
    fmt->i_physical_channels = AOUT_CHANS_STEREO;
    fmt->i_chan_mode = 0;
    aout_FormatPrepare(fmt);

    unsigned ms = var_InheritInteger(aout, "qrx-aout-latency");
    sys->max_queued = sys->rate * ms / 1000;
    if (sys->max_queued < 4096)
        sys->max_queued = 4096;
    if (sys->max_queued > RING - 4096)
        sys->max_queued = RING - 4096;

    aout_SoftVolumeStart(aout);
    return VLC_SUCCESS;
}

static void Stop(audio_output_t *aout)
{
    (void) aout;
}

static int OpenAout(vlc_object_t *obj)
{
    audio_output_t *aout = (audio_output_t *)obj;

    if (QRX_BOARD_Q(0x000) != QRX_BOARD_MAGIC)
        return VLC_EGENERIC;

    aout_sys_t *sys = malloc(sizeof (*sys));
    if (unlikely(sys == NULL))
        return VLC_ENOMEM;
    sys->rate = QRX_BOARD_L(REG_RATE);
    if (sys->rate == 0)
        sys->rate = 48000;

    aout->sys = sys;
    aout->start = Start;
    aout->stop = Stop;
    aout->time_get = TimeGet;
    aout->play = Play;
    aout->pause = Pause;
    aout->flush = Flush;
    aout_SoftVolumeInit(aout);
    return VLC_SUCCESS;
}

static void CloseAout(vlc_object_t *obj)
{
    audio_output_t *aout = (audio_output_t *)obj;
    free(aout->sys);
}

vlc_module_begin ()
    set_shortname ("QRX audio")
    set_description ("QRX OS One 64 audio output (68100EC64 board)")
    set_category (CAT_AUDIO)
    set_subcategory (SUBCAT_AUDIO_AOUT)
    add_sw_gain ()
    add_integer ("qrx-aout-latency", 200, "Audio buffer (ms)",
                 "How much audio is queued on the host. Less makes pause and "
                 "seeking quicker, more protects against drop-outs.", true)
        change_integer_range (50, 1000)
    set_capability ("audio output", 200)
    set_callbacks (OpenAout, CloseAout)
vlc_module_end ()
