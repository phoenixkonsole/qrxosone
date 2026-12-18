/*
 * qrx-win32: MCI devices for sound files (waveaudio for .wav, mpegvideo for .mp3), next to the
 * cdaudio device in compat.c.  A file opened with MCI_OPEN_ELEMENT or "open x.mp3 ..." gets a
 * device ID from 2 up; play, stop, pause, resume, seek, status, set time format and close work
 * through mciSendCommand and mciSendString, with MCI_NOTIFY.  The sound is resampled to 44.1 kHz
 * stereo and streamed into a host mixer voice from the service thread, as the CD tracks are.
 * MP3 is decoded with minimp3 (public domain, CC0; minimp3.h).  Video files are not played: AVI
 * and MPEG video open as devices that report no video and finish at once.
 */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include "qrxwin.h"
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

#define C (&w->cpu)
#define RD32(x) x86_rd32(C, (x))
#define WR32(x, v) x86_wr32(C, (x), (v))

int qw_ds_voice(qwin *w, uint32_t op, uint32_t voice, uint32_t mem, uint32_t size, uint32_t rate, uint32_t ch, uint32_t bits, int loop, uint32_t arg, uint32_t *pos, int *playing);
void qw_fs_map(qwin *w, const char *win, char *host, size_t max);
void qw_service_start(qwin *w);
enum { DSV_START = 1, DSV_STOP, DSV_SET, DSV_POS, DSV_FREE };

#define MF_N 4
#define MF_DEV0 2u
#define MF_VOICE0 120u
#define MF_RING (1u << 17)
#define MF_RATE 44100u

typedef struct {
    int used, kind;                          /* 1 wave, 2 mp3, 3 video without picture */
    char alias[64];
    uint8_t *data; size_t size;              /* mp3: the file */
    int16_t *pcm;                            /* wave: stereo samples at the file's rate */
    uint32_t rate, nfr;                      /* source rate, length in source frames */
    mp3dec_t dec; size_t fpos; int16_t fb[MINIMP3_MAX_SAMPLES_PER_FRAME]; uint32_t fn, fch; uint64_t fbase;
    int playing, paused, pending;
    uint32_t hwnd, ring, lastpos, fmt;
    uint64_t written, played, clock0, src0, srcpos, to;   /* source frames */
} mfdev;
static mfdev g_mf[MF_N];

static uint32_t ms_of(mfdev *d, uint64_t fr) { return d->rate ? (uint32_t)(fr * 1000u / d->rate) : 0; }
static uint64_t fr_of(mfdev *d, uint32_t v) { uint64_t f = d->fmt == 8 ? v : (uint64_t)v * d->rate / 1000u; return f > d->nfr ? d->nfr : f; }   /* ms, or MCI_FORMAT_SAMPLES */
static uint32_t out_of(mfdev *d, uint64_t fr) { return d->fmt == 8 ? (uint32_t)fr : ms_of(d, fr); }

static int load_wav(mfdev *d, const uint8_t *b, size_t n)
{
    size_t p = 12;
    uint32_t ch = 0, bits = 0, i, ba, nf;
    const uint8_t *pcm = NULL;
    size_t plen = 0;
    if (n < 12 || memcmp(b, "RIFF", 4) || memcmp(b + 8, "WAVE", 4)) return 0;
    while (p + 8 <= n) {
        uint32_t len = b[p + 4] | b[p + 5] << 8 | b[p + 6] << 16 | (uint32_t)b[p + 7] << 24;
        if (!memcmp(b + p, "fmt ", 4) && len >= 16 && p + 24 <= n) {
            if ((b[p + 8] | b[p + 9] << 8) != 1) return 0;
            ch = b[p + 10] | b[p + 11] << 8;
            d->rate = b[p + 12] | b[p + 13] << 8 | b[p + 14] << 16 | (uint32_t)b[p + 15] << 24;
            bits = b[p + 22] | b[p + 23] << 8;
        } else if (!memcmp(b + p, "data", 4)) {
            pcm = b + p + 8; plen = len > n - p - 8 ? n - p - 8 : len;
            break;
        }
        p += 8 + len + (len & 1);
    }
    if (!pcm || (ch != 1 && ch != 2) || (bits != 8 && bits != 16) || !d->rate) return 0;
    ba = ch * bits / 8u; nf = (uint32_t)(plen / ba);
    d->pcm = malloc((size_t)nf * 4u + 4u);
    if (!d->pcm) return 0;
    for (i = 0; i < nf; i++) {
        const uint8_t *s = pcm + (size_t)i * ba;
        int l, r;
        if (bits == 16) { l = (int16_t)(s[0] | s[1] << 8); r = ch == 2 ? (int16_t)(s[2] | s[3] << 8) : l; }
        else { l = (s[0] - 128) << 8; r = ch == 2 ? (s[1] - 128) << 8 : l; }
        d->pcm[2 * i] = (int16_t)l; d->pcm[2 * i + 1] = (int16_t)r;
    }
    d->nfr = nf;
    return 1;
}
static int load_mp3(mfdev *d)
{
    mp3dec_frame_info_t fi;
    size_t p = 0;
    uint64_t total = 0;
    mp3dec_init(&d->dec);
    while (p < d->size) {
        int s = mp3dec_decode_frame(&d->dec, d->data + p, (int)(d->size - p > 0x7FFFFFFF ? 0x7FFFFFFF : d->size - p), NULL, &fi);
        if (!fi.frame_bytes) break;
        if (s && !d->rate) d->rate = (uint32_t)fi.hz;
        total += (uint64_t)s;
        p += (size_t)fi.frame_bytes;
    }
    if (!d->rate || !total) return 0;
    d->nfr = (uint32_t)total;
    mp3dec_init(&d->dec); d->fpos = 0; d->fn = 0; d->fbase = 0;
    return 1;
}
/* One stereo frame of the source; mp3 decodes forwards and restarts for a step back. */
static void src_frame(mfdev *d, uint64_t i, int16_t *lr)
{
    lr[0] = lr[1] = 0;
    if (i >= d->nfr) return;
    if (d->kind == 1) { lr[0] = d->pcm[2 * i]; lr[1] = d->pcm[2 * i + 1]; return; }
    if (d->kind != 2) return;
    if (i < d->fbase) { mp3dec_init(&d->dec); d->fpos = 0; d->fn = 0; d->fbase = 0; }
    while (i >= d->fbase + d->fn) {
        mp3dec_frame_info_t fi;
        int s;
        d->fbase += d->fn; d->fn = 0;
        if (d->fpos >= d->size) return;
        s = mp3dec_decode_frame(&d->dec, d->data + d->fpos, (int)(d->size - d->fpos), d->fb, &fi);
        if (!fi.frame_bytes) { d->fpos = d->size; return; }
        d->fpos += (size_t)fi.frame_bytes;
        d->fn = (uint32_t)s; d->fch = (uint32_t)fi.channels;
    }
    {
        uint32_t k = (uint32_t)(i - d->fbase);
        if (d->fch == 2) { lr[0] = d->fb[2 * k]; lr[1] = d->fb[2 * k + 1]; }
        else lr[0] = lr[1] = d->fb[k];
    }
}

static void mf_post(qwin *w, mfdev *d, uint32_t code)
{
    if (d->pending && d->hwnd) win_post(w, d->hwnd, 0x3B9, code, MF_DEV0 + (uint32_t)(d - g_mf));   /* MM_MCINOTIFY */
    d->pending = 0;
}
static uint64_t mf_now(qwin *w, mfdev *d)
{
    uint64_t p;
    (void)w;
    if (!d->playing) return d->srcpos;
    p = d->src0 + d->played / 4u * d->rate / MF_RATE;
    return p > d->to ? d->to : p;
}
static void mf_halt(qwin *w, mfdev *d, uint32_t code)
{
    if (d->playing) {
        d->srcpos = mf_now(w, d);
        qw_ds_voice(w, DSV_STOP, MF_VOICE0 + (uint32_t)(d - g_mf), 0, 0, 0, 0, 0, 0, 0, NULL, NULL);
        d->playing = 0;
    }
    mf_post(w, d, code);
}
static void mf_fill(qwin *w, mfdev *d)
{
    int16_t buf[2048];
    while (d->written + sizeof(buf) < d->played + MF_RING - 4096u) {
        uint32_t wp = (uint32_t)(d->written & (MF_RING - 1u)), n, k, j;
        for (j = 0; j < 1024; j++) {
            uint64_t o = d->written / 4u + j, s = d->src0 + o * d->rate / MF_RATE;
            if (s < d->to) src_frame(d, s, buf + 2 * j); else buf[2 * j] = buf[2 * j + 1] = 0;
        }
        for (n = 0; n < sizeof(buf); n += k) {
            k = (uint32_t)sizeof(buf) - n;
            if (k > MF_RING - wp) k = MF_RING - wp;
            x86_write_mem(C, d->ring + wp, (uint8_t *)buf + n, k);
            wp = (wp + k) & (MF_RING - 1u);
        }
        d->written += sizeof(buf);
    }
}
static uint32_t mf_play(qwin *w, mfdev *d, uint64_t from, uint64_t to, uint32_t hwnd, int notify)
{
    uint32_t v = MF_VOICE0 + (uint32_t)(d - g_mf);
    mf_halt(w, d, 2);                        /* MCI_NOTIFY_SUPERSEDED */
    if (to > d->nfr) to = d->nfr;
    if (from > to) return 282;               /* MCIERR_OUTOFRANGE */
    d->hwnd = hwnd; d->pending = notify;
    d->src0 = d->srcpos = from; d->to = to;
    d->paused = 0;
    if (d->kind == 3 || from == to || !d->rate) { d->srcpos = to; mf_post(w, d, 1); return 0; }
    if (!d->ring) d->ring = qw_alloc(w, MF_RING + 16);
    if (!d->ring) return 7;
    d->written = d->played = 0; d->lastpos = 0;
    d->clock0 = w->be->now(w);
    d->playing = 1;
    qw_service_start(w);
    mf_fill(w, d);
    qw_ds_voice(w, DSV_SET, v, d->ring, MF_RING, MF_RATE, 2, 16, 1, 1, NULL, NULL);
    qw_ds_voice(w, DSV_START, v, d->ring, MF_RING, MF_RATE, 2, 16, 1, 0, NULL, NULL);
    return 0;
}
/* Called from the service thread with the CD and waveOut ticks. */
void qw_mcif_tick(qwin *w)
{
    int i;
    for (i = 0; i < MF_N; i++) {
        mfdev *d = &g_mf[i];
        uint32_t vp = 0;
        int on = 0;
        uint64_t end;
        if (!d->used || !d->playing) continue;
        if (qw_ds_voice(w, DSV_POS, MF_VOICE0 + (uint32_t)i, 0, 0, 0, 0, 0, 0, 0, &vp, &on)) {
            d->played += (uint64_t)((vp - d->lastpos) & (MF_RING - 1u));
            d->lastpos = vp;
        } else d->played = (w->be->now(w) - d->clock0) * MF_RATE * 4u / 1000u;
        end = (d->to - d->src0) * MF_RATE / d->rate * 4u;
        if (d->played >= end) { d->played = end; d->srcpos = d->to; d->playing = 0;
            qw_ds_voice(w, DSV_STOP, MF_VOICE0 + (uint32_t)i, 0, 0, 0, 0, 0, 0, 0, NULL, NULL);
            mf_post(w, d, 1); continue; }   /* MCI_NOTIFY_SUCCESSFUL */
        mf_fill(w, d);
    }
}

static void mf_free(qwin *w, mfdev *d)
{
    mf_halt(w, d, 4);                        /* MCI_NOTIFY_ABORTED */
    qw_ds_voice(w, DSV_FREE, MF_VOICE0 + (uint32_t)(d - g_mf), 0, 0, 0, 0, 0, 0, 0, NULL, NULL);
    free(d->data); free(d->pcm);
    { uint32_t ring = d->ring; memset(d, 0, sizeof(*d)); d->ring = ring; }
}
static int ends_with(const char *s, const char *e) { size_t a = strlen(s), b = strlen(e); return a >= b && !strcasecmp(s + a - b, e); }
/* Opens a file; type is the device type the program named or "". Returns the MCI error. */
static uint32_t mf_open(qwin *w, const char *file, const char *type, const char *alias, uint32_t *id)
{
    char host[1100];
    FILE *f;
    long n;
    int i, kind;
    mfdev *d;
    if (!strcasecmp(type, "waveaudio") || (!*type && ends_with(file, ".wav"))) kind = 1;
    else if (!strcasecmp(type, "mpegvideo") || !strcasecmp(type, "mpegaudio") || (!*type && (ends_with(file, ".mp3") || ends_with(file, ".mp2") || ends_with(file, ".mpa")))) kind = ends_with(file, ".mp3") || ends_with(file, ".mp2") || ends_with(file, ".mpa") || ends_with(file, ".wav") ? 2 : 3;
    else if (!strcasecmp(type, "avivideo") || (!*type && (ends_with(file, ".avi") || ends_with(file, ".mpg") || ends_with(file, ".mpeg")))) kind = 3;
    else return 266;                         /* MCIERR_CANNOT_LOAD_DRIVER */
    if (kind == 2 && ends_with(file, ".wav")) kind = 1;
    for (i = 0; i < MF_N; i++) if (!g_mf[i].used) break;
    if (i == MF_N) return 7;
    d = &g_mf[i];
    qw_fs_map(w, file, host, sizeof(host));
    if (!(f = fopen(host, "rb"))) return 275;   /* MCIERR_FILE_NOT_FOUND */
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    d->data = n > 0 ? malloc((size_t)n) : NULL;
    if (!d->data || fread(d->data, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(d->data); d->data = NULL; return 275; }
    fclose(f);
    d->size = (size_t)n; d->kind = kind;
    if ((kind == 1 && !load_wav(d, d->data, d->size)) || (kind == 2 && !load_mp3(d))) {
        free(d->data); free(d->pcm); d->data = NULL; d->pcm = NULL; return 0x113;   /* MCIERR_INVALID_FILE */
    }
    if (kind == 1) { free(d->data); d->data = NULL; d->size = 0; }
    if (kind == 3) { d->rate = 1000; d->nfr = 0; }
    d->used = 1; d->fmt = 0;
    snprintf(d->alias, sizeof(d->alias), "%s", alias && *alias ? alias : file);
    *id = MF_DEV0 + (uint32_t)i;
    if (w->verbose) qw_log(w, "MCI: opened %s as device %u (%s, %u ms)", file, *id, kind == 1 ? "waveaudio" : kind == 2 ? "mpegvideo" : "no picture", ms_of(d, d->nfr));
    return 0;
}
static mfdev *mf_dev(uint32_t id) { uint32_t i = id - MF_DEV0; return i < MF_N && g_mf[i].used ? &g_mf[i] : NULL; }
static mfdev *mf_named(const char *s)
{
    int i;
    for (i = 0; i < MF_N; i++) if (g_mf[i].used && !strcasecmp(g_mf[i].alias, s)) return &g_mf[i];
    return NULL;
}
uint32_t qw_mcif_devid(const char *name) { mfdev *d = mf_named(name); return d ? MF_DEV0 + (uint32_t)(d - g_mf) : 0; }
void qw_mcif_close_all(qwin *w) { int i; for (i = 0; i < MF_N; i++) if (g_mf[i].used) mf_free(w, &g_mf[i]); }

static void rd(qwin *w, uint32_t p, char *o, int max) { int i = 0; if (p) for (; i < max - 1; i++) { o[i] = (char)x86_rd8(C, p + (uint32_t)i); if (!o[i]) break; } o[i] = 0; }

/* mciSendCommand for these devices. *handled is 0 when the call is not for them. */
uint32_t qw_mcif_command(qwin *w, uint32_t dev, uint32_t msg, uint32_t fl, uint32_t p, int *handled)
{
    mfdev *d;
    uint32_t r = 0;
    *handled = 0;
    if (msg == 0x803) {                      /* MCI_OPEN with MCI_OPEN_ELEMENT */
        char file[600] = "", type[64] = "", alias[64] = "";
        uint32_t id = 0;
        if (!(fl & 0x200u) || !p) return 0;
        if (fl & 0x1000u) {                  /* MCI_OPEN_TYPE_ID */
            uint32_t t = RD32(p + 8) & 0xFFFF;
            if (t == 516) return 0;          /* cdaudio */
            snprintf(type, sizeof(type), "%s", t == 522 ? "waveaudio" : t == 512 ? "avivideo" : "");
        } else if (fl & 0x2000u) rd(w, RD32(p + 8), type, sizeof(type));
        if (!strcasecmp(type, "cdaudio")) return 0;
        rd(w, RD32(p + 12), file, sizeof(file));
        if (fl & 0x400u) rd(w, RD32(p + 16), alias, sizeof(alias));
        *handled = 1;
        if ((r = mf_open(w, file, type, alias, &id)) != 0) return r;
        WR32(p + 4, id);
        if (fl & 1u) win_post(w, RD32(p), 0x3B9, 1, id);
        return 0;
    }
    if (dev == 0xFFFFu && msg == 0x804) { qw_mcif_close_all(w); return 0; }   /* the caller closes the CD too */
    if (!(d = mf_dev(dev))) return 0;
    *handled = 1;
    switch (msg) {
    case 0x804: mf_free(w, d); return 0;     /* CLOSE */
    case 0x806: {                            /* PLAY */
        uint64_t from = (fl & 4u) ? fr_of(d, RD32(p + 4)) : (mf_now(w, d) >= d->nfr ? d->nfr : mf_now(w, d));
        uint64_t to = (fl & 8u) ? fr_of(d, RD32(p + 8)) : d->nfr;
        return mf_play(w, d, from, to, p ? RD32(p) : 0, (fl & 1u) != 0);
    }
    case 0x807:                              /* SEEK */
        mf_halt(w, d, 4); d->paused = 0;
        d->srcpos = (fl & 0x200u) ? d->nfr : (fl & 8u) ? fr_of(d, RD32(p + 4)) : 0;
        break;
    case 0x808: mf_halt(w, d, 4); d->paused = 0; break;   /* STOP */
    case 0x809: if (d->playing) { mf_halt(w, d, 4); d->paused = 1; } break;   /* PAUSE */
    case 0x855: if (d->paused) return mf_play(w, d, d->srcpos, d->to ? d->to : d->nfr, p ? RD32(p) : 0, (fl & 1u) != 0); break;   /* RESUME */
    case 0x80D:                              /* SET */
        if (fl & 0x400u) { uint32_t f = RD32(p + 4); if (f != 0 && f != 8) return 274; d->fmt = f; }
        break;
    case 0x814: {                            /* STATUS */
        uint32_t it = RD32(p + 8), v;
        if (!(fl & 0x100u)) return 274;
        switch (it) {
        case 1: v = out_of(d, d->nfr); break;                    /* LENGTH */
        case 2: v = (fl & 0x200u) ? 0 : out_of(d, mf_now(w, d)); break;   /* POSITION (START) */
        case 3: v = 1; break;                                    /* NUMBER_OF_TRACKS */
        case 4: v = d->playing ? 526u : d->paused ? 529u : 525u; break;   /* MODE */
        case 5: case 7: v = 1; break;                            /* MEDIA_PRESENT, READY */
        case 6: v = d->fmt; break;                               /* TIME_FORMAT */
        case 8: v = 1; break;                                    /* CURRENT_TRACK */
        default: v = 0; break;
        }
        WR32(p + 4, v);
        break;
    }
    case 0x80B: {                            /* GETDEVCAPS */
        uint32_t it = RD32(p + 8), v;
        switch (it) {
        case 2: case 8: v = 1; break;        /* HAS_AUDIO, CAN_PLAY */
        case 4: v = d->kind == 1 ? 522u : 524u; break;   /* DEVICE_TYPE: waveaudio, digitalvideo */
        case 11: v = 1; break;               /* USES_FILES */
        default: v = 0; break;               /* no video, no recording, no eject, no save */
        }
        WR32(p + 4, v);
        break;
    }
    case 0x80A: if (p && RD32(p + 4)) { uint32_t i, n = RD32(p + 8); const char *s = "QRX sound file"; for (i = 0; s[i] && i + 1 < n; i++) x86_wr8(C, RD32(p + 4) + i, (uint8_t)s[i]); if (n) x86_wr8(C, RD32(p + 4) + i, 0); } break;
    default: break;                          /* WHERE, WINDOW, PUT, UPDATE ...: nothing to show */
    }
    if ((fl & 1u) && p) win_post(w, RD32(p), 0x3B9, 1, dev);
    return 0;
}

static uint32_t str_time(mfdev *d, const char *s) { return (uint32_t)strtoul(s, NULL, 10); (void)d; }
/* mciSendString for these devices; tok are lower-case words, otok the same words as written. */
uint32_t qw_mcif_string(qwin *w, char **tok, char **otok, int nt, char *out, int outn, uint32_t hwnd, int notify, int *handled)
{
    mfdev *d;
    int i;
    *handled = 0;
    if (!strcmp(tok[0], "open")) {
        char type[64] = "", alias[64] = "", file[600];
        uint32_t id = 0, r;
        const char *f = otok[1];
        if (!strcmp(tok[1], "cdaudio")) return 0;
        for (i = 2; i + 1 < nt; i++) {
            if (!strcmp(tok[i], "type")) snprintf(type, sizeof(type), "%s", tok[i + 1]);
            if (!strcmp(tok[i], "alias")) snprintf(alias, sizeof(alias), "%s", otok[i + 1]);
        }
        if (!strcasecmp(type, "cdaudio")) return 0;
        { char *bang = strchr(f, '!'); snprintf(file, sizeof(file), "%s", bang ? bang + 1 : f); }   /* "waveaudio!x.wav" */
        if (f[0] == '"') { snprintf(file, sizeof(file), "%s", f + 1); if (strchr(file, '"')) *strchr(file, '"') = 0; }
        *handled = 1;
        if ((r = mf_open(w, file, type, alias, &id)) != 0) return r;
        snprintf(out, (size_t)outn, "%u", id);
        if (notify && hwnd) win_post(w, hwnd, 0x3B9, 1, id);
        return 0;
    }
    if (!strcmp(tok[0], "close") && !strcmp(tok[1], "all")) { qw_mcif_close_all(w); return 0; }
    if (!(d = mf_named(otok[1])) && !(d = mf_named(tok[1]))) return 0;
    *handled = 1;
    if (!strcmp(tok[0], "close")) { mf_free(w, d); return 0; }
    if (!strcmp(tok[0], "play")) {
        uint64_t from = mf_now(w, d) >= d->nfr ? d->nfr : mf_now(w, d), to = d->nfr;
        int rep = 0;
        for (i = 2; i < nt; i++) {
            if (i + 1 < nt && !strcmp(tok[i], "from")) from = fr_of(d, str_time(d, tok[i + 1]));
            if (i + 1 < nt && !strcmp(tok[i], "to")) to = fr_of(d, str_time(d, tok[i + 1]));
            if (!strcmp(tok[i], "repeat")) rep = 1;
        }
        (void)rep;
        return mf_play(w, d, from, to, hwnd, notify);
    }
    if (!strcmp(tok[0], "stop")) { mf_halt(w, d, 4); d->paused = 0; }
    else if (!strcmp(tok[0], "pause")) { if (d->playing) { mf_halt(w, d, 4); d->paused = 1; } }
    else if (!strcmp(tok[0], "resume")) { if (d->paused) return mf_play(w, d, d->srcpos, d->to ? d->to : d->nfr, hwnd, notify); }
    else if (!strcmp(tok[0], "seek")) {
        mf_halt(w, d, 4); d->paused = 0; d->srcpos = 0;
        for (i = 2; i + 1 < nt; i++) if (!strcmp(tok[i], "to"))
            d->srcpos = !strcmp(tok[i + 1], "start") ? 0 : !strcmp(tok[i + 1], "end") ? d->nfr : fr_of(d, str_time(d, tok[i + 1]));
    } else if (!strcmp(tok[0], "set")) {
        for (i = 2; i + 2 < nt; i++) if (!strcmp(tok[i], "time") && !strcmp(tok[i + 1], "format")) d->fmt = !strcmp(tok[i + 2], "samples") ? 8u : 0u;
    } else if (!strcmp(tok[0], "status")) {
        const char *it = nt > 2 ? tok[2] : "";
        if (!strcmp(it, "length")) snprintf(out, (size_t)outn, "%u", out_of(d, d->nfr));
        else if (!strcmp(it, "position")) snprintf(out, (size_t)outn, "%u", out_of(d, mf_now(w, d)));
        else if (!strcmp(it, "mode")) snprintf(out, (size_t)outn, "%s", d->playing ? "playing" : d->paused ? "paused" : "stopped");
        else if (!strcmp(it, "ready") || !strcmp(it, "media")) snprintf(out, (size_t)outn, "true");
        else if (!strcmp(it, "time")) snprintf(out, (size_t)outn, "%s", d->fmt == 8 ? "samples" : "milliseconds");
        else if (!strcmp(it, "volume")) snprintf(out, (size_t)outn, "1000");
        else snprintf(out, (size_t)outn, "0");
    } else if (!strcmp(tok[0], "info")) snprintf(out, (size_t)outn, "QRX sound file");
    /* setaudio, window, put, where, capability ...: accepted, nothing to change */
    if (notify && hwnd) win_post(w, hwnd, 0x3B9, 1, MF_DEV0 + (uint32_t)(d - g_mf));
    return 0;
}
