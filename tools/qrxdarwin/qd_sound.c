/* qd_sound.c - QRXDarwin: the Sound Manager on SDL audio.
 *
 * Sound channels are mixed natively at 44.1 kHz stereo. A channel plays one sampled sound at a
 * time (bufferCmd plays a SoundHeader once; soundCmd installs it and freqCmd/freqDurationCmd play
 * it at a note, looping when the header has a loop), with volumeCmd/ampCmd/rateMultiplierCmd/
 * rateCmd applied while mixing. SndDoCommand queues behind the playing sound; quietCmd/flushCmd
 * stop and clear. callBackCmd runs the channel's callback on the program's thread when the queue
 * reaches it (from qd_sound_pump, called with the host event pump and every time slice; the mixer itself
 * chains queued buffers, decoded up to QRX_DARWIN_SOUND_LEAD ms ahead so streaming programs keep up). Sample data is decoded into
 * host memory when a sound starts: 8-bit offset binary, 16-bit big-endian ('twos', extended
 * headers), 'sowt', 'raw ' and Apple IMA4.
 *
 * Streams: the sound of QuickTime movies (music and narration, mostly AAC in .m4a) is decoded with
 * libavformat/libavcodec/libswresample when QRXDarwin is built with them (QD_HAVE_AV) - in a
 * background thread, into 44.1 kHz stereo - and mixed like a channel. Without them movies are silent.
 */
#include "qd.h"

#include <SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))

#define OUT_RATE 44100
#define MAX_CHANNELS 64
#define QUEUE 128
#define AHEAD 64
#define noErr 0

enum {
    nullCmd = 0, quietCmd = 3, flushCmd = 4, reInitCmd = 5, waitCmd = 10, pauseCmd = 11, resumeCmd = 12,
    callBackCmd = 13, syncCmd = 14, availableCmd = 24, versionCmd = 25, totalLoadCmd = 26, loadCmd = 27,
    freqDurationCmd = 40, restCmd = 41, freqCmd = 42, ampCmd = 43, timbreCmd = 44, getAmpCmd = 45,
    volumeCmd = 46, getVolumeCmd = 47, clockComponentCmd = 50, getClockComponentCmd = 51,
    waveTableCmd = 60, phaseCmd = 61, soundCmd = 80, bufferCmd = 81, rateCmd = 82, continueCmd = 83,
    doubleBufferCmd = 84, getRateCmd = 85, rateMultiplierCmd = 86, getRateMultiplierCmd = 87,
};

typedef struct {
    int16_t *pcm;               /* decoded, interleaved */
    uint32_t frames, nch;
    double rate;                /* sample rate */
    uint32_t loop_start, loop_end;
    int base_note;
} snd_t;

typedef struct { uint16_t cmd; int16_t p1; uint32_t p2; } cmd_t;

typedef struct {
    uint32_t guest;             /* SndChannelPtr */
    uint32_t callback;
    int used;
    /* mixer state (under the audio lock) */
    snd_t cur;                  /* the playing sound (owns pcm) */
    snd_t installed;            /* soundCmd */
    int playing, looping, paused;
    double pos, step_mul;       /* position in frames; pitch from the note */
    double rate_mul;            /* rateMultiplierCmd */
    int vol_l, vol_r, amp;      /* 0x100 = unity; amp 0..255 */
    /* queue (program thread) */
    cmd_t q[QUEUE];
    int qh, qt;
    int waiting;                /* waiting for the playing sound before the next queued command */
    snd_t ahead[AHEAD];            /* queued buffers (bufferCmd) decoded ahead of the playing one */
    int ah, at;
    cmd_t cb[QUEUE];            /* callBackCmds reached, for the program thread */
    int cbh, cbt;
} chan_t;

static chan_t chans[MAX_CHANNELS];

#define MAX_STREAMS 16
typedef struct {
    int used, playing;
    int16_t *pcm;               /* stereo, OUT_RATE */
    uint32_t cap;               /* frames allocated */
    volatile uint32_t ready;    /* frames decoded */
    volatile int done;          /* decoding finished */
    double pos;
    int vol;                    /* 0x100 = unity */
    SDL_Thread *thread;
    char path[1024];
} stream_t;
static stream_t streams[MAX_STREAMS];
static SDL_AudioDeviceID dev;
static int audio_failed;
static uint32_t cb_cmd;         /* guest SndCommand for callbacks */

static qd_t *snd_q;              /* for the mixer: it starts queued buffers itself */
static void step_queue(qd_t *q, chan_t *ch, int mixer);
static void snd_free(snd_t *s);

/* the ring that CoreAudio output units feed (qd_coreaudio.c): 16-bit stereo at OUT_RATE */
#define RING 16384
static int16_t ring[RING * 2];
static volatile uint32_t ring_w, ring_r;      /* frames written / mixed, ever */
static int audio_open(void);

static int trace(void) { static int t = -1; if (t < 0) t = getenv("QRX_DARWIN_TRACE_SOUND") != NULL; return t; }

static void mix(void *ud, Uint8 *stream, int len)
{
    (void)ud;
    int16_t *out = (int16_t *)stream;
    int n = len / 4;
    static int32_t *acc;
    static int acc_n;
    if (acc_n < n) { free(acc); acc = malloc(sizeof *acc * 2 * n); acc_n = n; }
    memset(acc, 0, sizeof *acc * 2 * n);
    for (int c = 0; c < MAX_CHANNELS; c++) {
        chan_t *ch = &chans[c];
        if (!ch->used || ch->paused) continue;
        if (!ch->playing && ch->qt != ch->qh) step_queue(snd_q, ch, 1);
        if (!ch->playing || !ch->cur.pcm) continue;
        snd_t *s = &ch->cur;
        double step = s->rate / OUT_RATE * ch->step_mul * ch->rate_mul;
        int vl = ch->vol_l * ch->amp / 255, vr = ch->vol_r * ch->amp / 255;
        for (int i = 0; i < n; i++) {
            uint32_t f = (uint32_t)ch->pos;
            if (f >= s->frames || (ch->looping && f >= s->loop_end)) {
                if (ch->looping) { ch->pos = s->loop_start + (ch->pos - s->loop_end); f = (uint32_t)ch->pos; if (f >= s->frames) { ch->playing = 0; break; } }
                else {
                    /* the next queued buffer follows without a gap, as on the Mac where the Sound Manager
                     * works the queue at interrupt time */
                    ch->playing = 0;
                    if (ch->at != ch->ah) {
                        double over = ch->pos - s->frames;
                        snd_free(&ch->cur);
                        ch->cur = ch->ahead[ch->at];
                        ch->at = (ch->at + 1) % AHEAD;
                        ch->pos = over > 0 ? over : 0;
                        ch->step_mul = 1.0;
                        ch->looping = 0;
                        ch->playing = 1;
                    } else if (ch->qt != ch->qh)
                        step_queue(snd_q, ch, 1);
                    if (!ch->playing || !ch->cur.pcm) break;
                    s = &ch->cur;
                    step = s->rate / OUT_RATE * ch->step_mul * ch->rate_mul;
                    vl = ch->vol_l * ch->amp / 255; vr = ch->vol_r * ch->amp / 255;
                    f = (uint32_t)ch->pos;
                    if (f >= s->frames) { i--; continue; }
                }
            }
            int l, r;
            if (s->nch == 1) l = r = s->pcm[f];
            else { l = s->pcm[2 * f]; r = s->pcm[2 * f + 1]; }
            acc[2 * i] += l * vl >> 8;
            acc[2 * i + 1] += r * vr >> 8;
            ch->pos += step;
        }
    }
    for (int k = 0; k < MAX_STREAMS; k++) {
        stream_t *st = &streams[k];
        if (!st->used || !st->playing || !st->pcm) continue;
        uint32_t f = (uint32_t)st->pos, ready = st->ready;
        for (int i = 0; i < n && f < ready; i++, f++) {
            acc[2 * i] += st->pcm[2 * f] * st->vol >> 8;
            acc[2 * i + 1] += st->pcm[2 * f + 1] * st->vol >> 8;
        }
        st->pos = f;
        if (st->done && f >= ready) st->playing = 0;
    }
    uint32_t avail = ring_w - ring_r;
    for (int i = 0; i < n && avail; i++, avail--, ring_r++) {
        uint32_t f = ring_r % RING;
        acc[2 * i] += ring[2 * f];
        acc[2 * i + 1] += ring[2 * f + 1];
    }
    for (int i = 0; i < 2 * n; i++) {
        int32_t v = acc[i];
        out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
    }
}

static int audio_open(void)
{
    if (dev) return 1;
    if (audio_failed) return 0;
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0) {
        fprintf(stderr, "qrx-darwin: no audio: %s\n", SDL_GetError());
        audio_failed = 1;
        return 0;
    }
    SDL_AudioSpec want = { .freq = OUT_RATE, .format = AUDIO_S16SYS, .channels = 2, .samples = 1024, .callback = mix };
    SDL_AudioSpec have;
    dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (!dev) {
        fprintf(stderr, "qrx-darwin: no audio device: %s\n", SDL_GetError());
        audio_failed = 1;
        return 0;
    }
    SDL_PauseAudioDevice(dev, 0);
    return 1;
}

static chan_t *chan_of(uint32_t g)
{
    for (int i = 0; i < MAX_CHANNELS; i++) if (chans[i].used && chans[i].guest == g) return &chans[i];
    return NULL;
}

/* ---- decoding ---- */
static const int ima_index[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };
static const int ima_step[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
    107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767,
};
static void ima4_packet(const uint8_t *p, int16_t *out, int stride)
{
    int pred = (int16_t)(p[0] << 8 | (p[1] & 0x80));
    int idx = p[1] & 0x7F;
    if (idx > 88) idx = 88;
    for (int i = 0; i < 64; i++) {
        int nib = i & 1 ? p[2 + i / 2] >> 4 : p[2 + i / 2] & 15;
        int step = ima_step[idx];
        int diff = step >> 3;
        if (nib & 4) diff += step;
        if (nib & 2) diff += step >> 1;
        if (nib & 1) diff += step >> 2;
        pred += nib & 8 ? -diff : diff;
        if (pred > 32767) pred = 32767;
        if (pred < -32768) pred = -32768;
        idx += ima_index[nib];
        if (idx < 0) idx = 0;
        if (idx > 88) idx = 88;
        out[i * stride] = (int16_t)pred;
    }
}

/* a SoundHeader in guest memory -> host PCM */
static int decode_header(qd_t *q, uint32_t h, snd_t *s)
{
    memset(s, 0, sizeof *s);
    uint32_t sp = qd_r32(q, h);
    uint8_t enc = *qd_ptr(q, h + 20);
    s->rate = qd_r32(q, h + 8) / 65536.0;
    s->loop_start = qd_r32(q, h + 12);
    s->loop_end = qd_r32(q, h + 16);
    s->base_note = *qd_ptr(q, h + 21);
    if (!s->base_note) s->base_note = 60;
    const uint8_t *d;
    if (enc == 0x00) {                                  /* standard: 8-bit mono */
        uint32_t n = qd_r32(q, h + 4);
        d = qd_ptr(q, sp ? sp : h + 22);
        s->nch = 1; s->frames = n;
        s->pcm = malloc(2 * (n ? n : 1));
        for (uint32_t i = 0; i < n; i++) s->pcm[i] = (int16_t)((d[i] - 128) << 8);
    } else if (enc == 0xFF) {                           /* extended */
        uint32_t nch = qd_r32(q, h + 4), n = qd_r32(q, h + 22);
        uint16_t bits = qd_r16(q, h + 48);
        d = qd_ptr(q, sp ? sp : h + 64);
        if (nch < 1 || nch > 2) return -1;
        s->nch = nch; s->frames = n;
        s->pcm = malloc(2 * nch * (n ? n : 1));
        for (uint32_t i = 0; i < n * nch; i++)
            s->pcm[i] = bits == 8 ? (int16_t)((d[i] - 128) << 8) : (int16_t)(d[2 * i] << 8 | d[2 * i + 1]);
    } else if (enc == 0xFE) {                           /* compressed */
        uint32_t nch = qd_r32(q, h + 4), n = qd_r32(q, h + 22);
        uint32_t fmt = qd_r32(q, h + 40);
        uint16_t bits = qd_r16(q, h + 62);
        d = qd_ptr(q, sp ? sp : h + 64);
        if (nch < 1 || nch > 2) return -1;
        s->nch = nch;
        if (fmt == 0x696D6134u) {                       /* 'ima4': n packets of 64 frames, 34 bytes per channel */
            s->frames = n * 64;
            s->pcm = malloc(2 * nch * (s->frames ? s->frames : 1));
            for (uint32_t pk = 0; pk < n; pk++)
                for (uint32_t c = 0; c < nch; c++)
                    ima4_packet(d + (pk * nch + c) * 34, s->pcm + pk * 64 * nch + c, (int)nch);
        } else if (fmt == 0x74776F73u || fmt == 0x736F7774u || fmt == 0x72617720u || fmt == 0) {   /* twos sowt raw */
            s->frames = n;
            s->pcm = malloc(2 * nch * (n ? n : 1));
            for (uint32_t i = 0; i < n * nch; i++) {
                if (bits == 8) s->pcm[i] = fmt == 0x74776F73u ? (int16_t)((int8_t)d[i] << 8) : (int16_t)((d[i] - 128) << 8);
                else if (fmt == 0x736F7774u) s->pcm[i] = (int16_t)(d[2 * i + 1] << 8 | d[2 * i]);
                else s->pcm[i] = (int16_t)(d[2 * i] << 8 | d[2 * i + 1]);
            }
        } else {
            if (trace()) fprintf(stderr, "qrx-darwin: sound format %.4s not supported\n", (const char *)qd_ptr(q, h + 40));
            return -1;
        }
    } else
        return -1;
    if (s->loop_end > s->frames) s->loop_end = s->frames;
    return 0;
}

static void snd_free(snd_t *s) { free(s->pcm); s->pcm = NULL; }
static void snd_copy(snd_t *d, const snd_t *s)
{
    *d = *s;
    size_t b = 2 * (size_t)s->nch * (s->frames ? s->frames : 1);
    d->pcm = malloc(b);
    memcpy(d->pcm, s->pcm, b);
}

/* seconds of sound a channel has decoded but not yet played */
static double lead_of(chan_t *ch)
{
    double t = 0;
    if (ch->playing && ch->cur.pcm && !ch->looping && ch->cur.rate > 0)
        t = (ch->cur.frames - ch->pos) / (ch->cur.rate * ch->step_mul * ch->rate_mul);
    for (int i = ch->at; i != ch->ah; i = (i + 1) % AHEAD)
        if (ch->ahead[i].rate > 0) t += ch->ahead[i].frames / (ch->ahead[i].rate * ch->rate_mul);
    return t;
}
/* how far ahead buffers are taken from the queue: on the Mac the Sound Manager runs the callbacks of
 * streaming programs (Halo: one 550-frame buffer, refilled from the callback) at interrupt time; here they
 * run on the program thread, so the queue is worked that much early. QRX_DARWIN_SOUND_LEAD=ms */
static double lead_target(void)
{
    static double t = -1;
    if (t < 0) t = (getenv("QRX_DARWIN_SOUND_LEAD") ? atof(getenv("QRX_DARWIN_SOUND_LEAD")) : 400) / 1000.0;
    return t;
}
static void ahead_clear(chan_t *ch)
{
    while (ch->at != ch->ah) { snd_free(&ch->ahead[ch->at]); ch->at = (ch->at + 1) % AHEAD; }
}

/* ---- commands ---- */
static void start(chan_t *ch, snd_t *s, int note, int loop)
{
    if (!dev) { snd_free(s); return; }   /* no audio: the sound is over at once */
    SDL_LockAudioDevice(dev);
    snd_free(&ch->cur);
    ch->cur = *s;
    ch->pos = 0;
    ch->step_mul = note >= 0 ? pow(2.0, (note - s->base_note) / 12.0) : 1.0;
    ch->looping = loop && s->loop_end > s->loop_start + 2;
    ch->playing = 1;
    SDL_UnlockAudioDevice(dev);
}

static void callback(qd_t *q, chan_t *ch, cmd_t *c)
{
    if (!ch->callback) return;
    if (!cb_cmd) cb_cmd = qd_malloc(q, 8);
    qd_w16(q, cb_cmd, c->cmd);
    qd_w16(q, cb_cmd + 2, (uint16_t)c->p1);
    qd_w32(q, cb_cmd + 4, c->p2);
    uint32_t args[2] = { ch->guest, cb_cmd };
    qd_call(q, ch->callback, 2, args);
}

/* runs one command now; returns 1 when the queue has to wait for the playing sound */
static int run_cmd(qd_t *q, chan_t *ch, cmd_t *c, int immediate)
{
    switch (c->cmd & 0x7FFF) {
    case bufferCmd: {
        snd_t s;
        if (decode_header(q, c->p2, &s)) return 0;
        if (trace()) fprintf(stderr, "qrx-darwin: chan %u plays %u frames at %.0f Hz\n", ch->guest, s.frames, s.rate);
        if (!immediate && dev) {
            SDL_LockAudioDevice(dev);
            if (ch->playing && !ch->looping && (ch->ah + 1) % AHEAD != ch->at) {   /* behind the playing one */
                ch->ahead[ch->ah] = s;
                ch->ah = (ch->ah + 1) % AHEAD;
                SDL_UnlockAudioDevice(dev);
                return 1;
            }
            SDL_UnlockAudioDevice(dev);
        }
        if (immediate && dev) { SDL_LockAudioDevice(dev); ahead_clear(ch); SDL_UnlockAudioDevice(dev); }
        start(ch, &s, -1, 0);
        return !immediate;
    }
    case soundCmd: {
        snd_t s;
        if (decode_header(q, c->p2, &s)) return 0;
        snd_free(&ch->installed);
        ch->installed = s;
        return 0;
    }
    case freqDurationCmd:
    case freqCmd:
        if (ch->installed.pcm) {
            snd_t s;
            snd_copy(&s, &ch->installed);
            int note = (int)(c->p2 & 0xFF);
            start(ch, &s, note, 1);
        }
        return 0;
    case quietCmd:
        if (!dev) return 0;
        SDL_LockAudioDevice(dev);
        ahead_clear(ch);
        ch->playing = 0;
        SDL_UnlockAudioDevice(dev);
        return 0;
    case flushCmd:
        if (dev) { SDL_LockAudioDevice(dev); ahead_clear(ch); SDL_UnlockAudioDevice(dev); }
        ch->qh = ch->qt = 0;
        ch->waiting = 0;
        return 0;
    case volumeCmd:
        SDL_LockAudioDevice(dev);
        ch->vol_l = (int)(c->p2 & 0xFFFF);
        ch->vol_r = (int)(c->p2 >> 16);
        SDL_UnlockAudioDevice(dev);
        return 0;
    case ampCmd: ch->amp = c->p1 < 0 ? 0 : c->p1 > 255 ? 255 : c->p1; return 0;
    case rateMultiplierCmd: ch->rate_mul = c->p2 ? c->p2 / 65536.0 : 1.0; return 0;
    case rateCmd: ch->rate_mul = c->p2 ? c->p2 / 65536.0 : 1.0; return 0;
    case getVolumeCmd: if (c->p2) qd_w32(q, c->p2, (uint32_t)ch->vol_r << 16 | (uint32_t)ch->vol_l); return 0;
    case getAmpCmd: if (c->p2) qd_w16(q, c->p2, (uint16_t)ch->amp); return 0;
    case getRateMultiplierCmd: if (c->p2) qd_w32(q, c->p2, (uint32_t)(ch->rate_mul * 65536)); return 0;
    case pauseCmd: ch->paused = 1; return 0;
    case resumeCmd: ch->paused = 0; return 0;
    case callBackCmd: callback(q, ch, c); return 0;
    case reInitCmd: case nullCmd: case availableCmd: case versionCmd: case syncCmd: case waitCmd:
    case totalLoadCmd: case loadCmd: case restCmd: case timbreCmd: case continueCmd: case clockComponentCmd:
    case getClockComponentCmd:
        return 0;
    default:
        if (trace()) fprintf(stderr, "qrx-darwin: sound command %u ignored\n", c->cmd);
        return 0;
    }
}

/* works the queue until a command has to wait for the playing sound. Called with the audio device locked; the
 * mixer (mixer=1) only runs commands that need no program code, and leaves callBackCmds for the program thread */
static void step_queue(qd_t *q, chan_t *ch, int mixer)
{
    while (ch->qt != ch->qh) {
        cmd_t c = ch->q[ch->qt];
        if (ch->waiting) {
            /* behind a buffer the next buffer or callback may go early, within the lead; anything else
             * waits for the sound to end */
            int k = c.cmd & 0x7FFF;
            if (ch->playing && !((k == bufferCmd || k == callBackCmd) && !ch->looping && lead_of(ch) < lead_target() &&
                                 (ch->ah + 1) % AHEAD != ch->at))
                return;
            ch->waiting = 0;
        }
        switch (c.cmd & 0x7FFF) {
        case callBackCmd:
            if ((ch->cbh + 1) % QUEUE != ch->cbt) { ch->cb[ch->cbh] = c; ch->cbh = (ch->cbh + 1) % QUEUE; }
            ch->qt = (ch->qt + 1) % QUEUE;
            continue;
        case bufferCmd: case volumeCmd: case ampCmd: case rateMultiplierCmd: case rateCmd: case nullCmd:
        case quietCmd: case pauseCmd: case resumeCmd: case syncCmd: case waitCmd: case availableCmd:
            break;
        default:
            if (mixer) return;
        }
        ch->qt = (ch->qt + 1) % QUEUE;
        if (run_cmd(q, ch, &c, 0)) ch->waiting = 1;
    }
}

static void drain(qd_t *q, chan_t *ch, int callbacks)
{
    if (dev) SDL_LockAudioDevice(dev);
    step_queue(q, ch, 0);
    if (dev) SDL_UnlockAudioDevice(dev);
    while (callbacks) {                          /* the callbacks reached, outside the lock */
        if (dev) SDL_LockAudioDevice(dev);
        int have = ch->cbt != ch->cbh;
        cmd_t c;
        if (have) { c = ch->cb[ch->cbt]; ch->cbt = (ch->cbt + 1) % QUEUE; }
        if (dev) SDL_UnlockAudioDevice(dev);
        if (!have || !ch->used) break;
        callback(q, ch, &c);
    }
}

void qd_sound_pump(qd_t *q)
{
    static int busy;
    if (busy) return;                   /* a callback's own sound calls drain their channel themselves */
    busy = 1;
    for (int i = 0; i < MAX_CHANNELS; i++)
        if (chans[i].used && (chans[i].qt != chans[i].qh || chans[i].cbt != chans[i].cbh)) drain(q, &chans[i], 1);
    busy = 0;
}

/* SndNewChannel(SndChannelPtr *, synth, init, SndCallBackUPP) */
static void f_SndNewChannel(qd_t *q)
{
    audio_open();
    snd_q = q;
    if (trace()) fprintf(stderr, "qrx-darwin: SndNewChannel synth %u init %x callback %x (audio %s)\n", A(1), A(2), A(3), dev ? "open" : "closed");
    uint32_t c = qd_r32(q, A(0));
    if (!c) {
        c = qd_malloc(q, 1100);
        memset(qd_ptr(q, c), 0, 1100);
        qd_w32(q, A(0), c);
    }
    qd_w32(q, c + 8, A(3));
    chan_t *ch = NULL;
    for (int i = 0; i < MAX_CHANNELS; i++) if (!chans[i].used) { ch = &chans[i]; break; }
    if (!ch) { RET(-205); return; }        /* badChannel */
    SDL_LockAudioDevice(dev);
    memset(ch, 0, sizeof *ch);
    ch->guest = c;
    ch->callback = A(3);
    ch->vol_l = ch->vol_r = 0x100;
    ch->amp = 255;
    ch->rate_mul = 1.0;
    ch->step_mul = 1.0;
    ch->used = 1;
    SDL_UnlockAudioDevice(dev);
    RET(noErr);
}

/* SndDisposeChannel(chan, quietNow) */
static void f_SndDisposeChannel(qd_t *q)
{
    chan_t *ch = chan_of(A(0));
    if (ch) {
        if (!A(1)) {
            while (ch->qt != ch->qh || ch->playing) { qd_sound_pump(q); qd_yield(q, 0.005); }
        }
        SDL_LockAudioDevice(dev);
        ch->used = 0;
        ch->playing = 0;
        ahead_clear(ch);
        snd_free(&ch->cur);
        snd_free(&ch->installed);
        SDL_UnlockAudioDevice(dev);
    }
    RET(noErr);
}

static void get_cmd(qd_t *q, uint32_t p, cmd_t *c)
{
    c->cmd = qd_r16(q, p);
    c->p1 = (int16_t)qd_r16(q, p + 2);
    c->p2 = qd_r32(q, p + 4);
    if (trace()) { static int n; if (n++ < 60) fprintf(stderr, "qrx-darwin: sound command %u %d %08x\n", c->cmd, c->p1, c->p2); }
}

/* SndDoImmediate(chan, const SndCommand *) */
static void f_SndDoImmediate(qd_t *q)
{
    chan_t *ch = chan_of(A(0));
    if (!ch) { RET(-205); return; }
    cmd_t c;
    get_cmd(q, A(1), &c);
    run_cmd(q, ch, &c, 1);
    RET(noErr);
}

/* SndDoCommand(chan, const SndCommand *, noWait) */
static void f_SndDoCommand(qd_t *q)
{
    chan_t *ch = chan_of(A(0));
    if (!ch) { RET(-205); return; }
    cmd_t c;
    get_cmd(q, A(1), &c);
    if ((ch->qh + 1) % QUEUE == ch->qt) {
        if (A(2)) { RET(-203); return; }  /* queueFull */
        while ((ch->qh + 1) % QUEUE == ch->qt) { qd_sound_pump(q); qd_yield(q, 0.005); }
    }
    ch->q[ch->qh] = c;
    ch->qh = (ch->qh + 1) % QUEUE;
    drain(q, ch, 0);                    /* callbacks never run inside SndDoCommand (as on the Mac) */
    RET(noErr);
}

/* SndChannelStatus(chan, length, SCStatus *) */
static void f_SndChannelStatus(qd_t *q)
{
    chan_t *ch = chan_of(A(0));
    uint32_t st = A(2);
    if (!st) { RET(-50); return; }
    uint32_t len = A(1) < 24 ? A(1) : 24;
    memset(qd_ptr(q, st), 0, len);
    if (ch && len > 12) {
        if (ch->qt != ch->qh) drain(q, ch, 0);
        *qd_ptr(q, st + 12) = (uint8_t)(ch->playing || ch->qt != ch->qh || ch->at != ch->ah);
        if (len > 14) *qd_ptr(q, st + 14) = (uint8_t)ch->paused;
    }
    RET(noErr);
}

/* SndPlay(chan, SndListHandle, async) */
static void f_SndPlay(qd_t *q)
{
    uint32_t p = qd_r32(q, A(1));
    if (!p) { RET(-50); return; }
    uint16_t fmt = qd_r16(q, p);
    uint32_t o = fmt == 1 ? 4 + 6 * qd_r16(q, p + 2) : 4;
    uint16_t ncmds = qd_r16(q, p + o);
    chan_t *ch = chan_of(A(0));
    if (!ch) {
        audio_open();
        for (int i = 0; i < MAX_CHANNELS; i++) if (!chans[i].used) { ch = &chans[i]; break; }
        if (!ch) { RET(noErr); return; }
        SDL_LockAudioDevice(dev);
        memset(ch, 0, sizeof *ch);
        ch->vol_l = ch->vol_r = 0x100; ch->amp = 255; ch->rate_mul = ch->step_mul = 1.0;
        ch->guest = 0xFFFFFFFFu - (uint32_t)(ch - chans);
        ch->used = 1;
        SDL_UnlockAudioDevice(dev);
    }
    for (int i = 0; i < ncmds; i++) {
        cmd_t c;
        get_cmd(q, p + o + 2 + 8 * i, &c);
        if (c.cmd & 0x8000) { c.cmd &= 0x7FFF; c.p2 += p; }   /* dataPointerFlag: offset into the resource */
        run_cmd(q, ch, &c, 1);
    }
    RET(noErr);
}

/* ---- streams ---- */
#ifdef QD_HAVE_AV
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libswresample/swresample.h>

static int decode_thread(void *arg)
{
    stream_t *st = arg;
    AVFormatContext *fc = NULL;
    AVCodecContext *cc = NULL;
    SwrContext *swr = NULL;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *fr = av_frame_alloc();
    int ai;
    if (avformat_open_input(&fc, st->path, NULL, NULL) < 0 || avformat_find_stream_info(fc, NULL) < 0) goto out;
    ai = av_find_best_stream(fc, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    if (ai < 0) goto out;
    const AVCodec *codec = avcodec_find_decoder(fc->streams[ai]->codecpar->codec_id);
    if (!codec || !(cc = avcodec_alloc_context3(codec))) goto out;
    avcodec_parameters_to_context(cc, fc->streams[ai]->codecpar);
    if (avcodec_open2(cc, codec, NULL) < 0) goto out;
    AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    if (swr_alloc_set_opts2(&swr, &stereo, AV_SAMPLE_FMT_S16, OUT_RATE, &cc->ch_layout, cc->sample_fmt,
                            cc->sample_rate, 0, NULL) < 0 || swr_init(swr) < 0) goto out;
    double secs = fc->duration > 0 ? (double)fc->duration / AV_TIME_BASE : 600;
    st->cap = (uint32_t)((secs + 2) * OUT_RATE);
    int16_t *pcm = malloc((size_t)st->cap * 4);
    if (!pcm) goto out;
    SDL_LockAudioDevice(dev);
    st->pcm = pcm;
    SDL_UnlockAudioDevice(dev);
    while (av_read_frame(fc, pkt) >= 0) {
        if (pkt->stream_index == ai && avcodec_send_packet(cc, pkt) >= 0) {
            while (avcodec_receive_frame(cc, fr) >= 0) {
                uint32_t room = st->cap - st->ready;
                uint8_t *o = (uint8_t *)(st->pcm + 2 * (size_t)st->ready);
                int got = swr_convert(swr, &o, (int)room, (const uint8_t **)fr->extended_data, fr->nb_samples);
                if (got > 0) st->ready += (uint32_t)got;
            }
        }
        av_packet_unref(pkt);
        if (!st->used) break;
    }
out:
    if (trace()) fprintf(stderr, "qrx-darwin: stream %s: %u frames\n", st->path, st->ready);
    st->done = 1;
    swr_free(&swr);
    avcodec_free_context(&cc);
    avformat_close_input(&fc);
    av_frame_free(&fr);
    av_packet_free(&pkt);
    return 0;
}
#endif

/* a stream for a movie file, decoded in the background; -1 without decoder or audio */
int qd_stream_open(const char *path)
{
#ifdef QD_HAVE_AV
    if (!audio_open()) return -1;
    for (int i = 0; i < MAX_STREAMS; i++)
        if (!streams[i].used && !streams[i].thread) {
            stream_t *st = &streams[i];
            memset(st, 0, sizeof *st);
            snprintf(st->path, sizeof st->path, "%s", path);
            st->vol = 0x100;
            st->used = 1;
            st->thread = SDL_CreateThread(decode_thread, "qd-decode", st);
            return i;
        }
#else
    (void)path;
#endif
    return -1;
}
void qd_stream_play(int id, int on)
{
    if (id < 0 || id >= MAX_STREAMS || !streams[id].used) return;
    SDL_LockAudioDevice(dev);
    streams[id].playing = on;
    SDL_UnlockAudioDevice(dev);
}
void qd_stream_rewind(int id)
{
    if (id < 0 || id >= MAX_STREAMS || !streams[id].used) return;
    SDL_LockAudioDevice(dev);
    streams[id].pos = 0;
    SDL_UnlockAudioDevice(dev);
}
void qd_stream_volume(int id, int vol)
{
    if (id >= 0 && id < MAX_STREAMS && streams[id].used) streams[id].vol = vol < 0 ? 0 : vol > 0x200 ? 0x200 : vol;
}
void qd_stream_close(int id)
{
    if (id < 0 || id >= MAX_STREAMS || !streams[id].used) return;
    stream_t *st = &streams[id];
    SDL_LockAudioDevice(dev);
    st->playing = 0;
    st->used = 0;
    SDL_UnlockAudioDevice(dev);
    if (st->thread) { SDL_WaitThread(st->thread, NULL); st->thread = NULL; }
    SDL_LockAudioDevice(dev);
    free(st->pcm);
    st->pcm = NULL;
    SDL_UnlockAudioDevice(dev);
}

/* the CoreAudio ring: frames free (-1 without an audio device), and writing frames */
int qd_sound_ring_room(void)
{
    if (!audio_open()) return -1;
    return RING - (int)(ring_w - ring_r);
}
void qd_sound_ring_write(const int16_t *s, int frames)
{
    if (!dev) return;
    for (int i = 0; i < frames; i++) {
        uint32_t f = (ring_w + (uint32_t)i) % RING;
        ring[2 * f] = s[2 * i];
        ring[2 * f + 1] = s[2 * i + 1];
    }
    SDL_LockAudioDevice(dev);
    ring_w += (uint32_t)frames;
    SDL_UnlockAudioDevice(dev);
}

static void f_GetDefaultOutputVolume(qd_t *q) { if (A(0)) qd_w32(q, A(0), 0x01000100u); RET(noErr); }
static void ret0(qd_t *q) { RET(0); }

#define X(n) { "_" #n, f_##n }
const qd_export_t qd_sound[] = {
    X(SndNewChannel), X(SndDisposeChannel), X(SndDoImmediate), X(SndDoCommand), X(SndChannelStatus), X(SndPlay),
    X(GetDefaultOutputVolume), { "_SetDefaultOutputVolume", ret0 },
    { NULL, NULL },
};
