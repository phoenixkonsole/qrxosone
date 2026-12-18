/* QRX OS One 22.5.12 - qrx-i386: an OSS /dev/dsp for Linux programs (MPlayer's -ao oss).
 *
 * The program sets rate, sample format and channels with the SNDCTL_DSP_ ioctls and writes
 * PCM. Where it goes:
 *   - QRX OS One 64 (68100EC64 board): resampled to 48 kHz stereo and handed to the board's
 *     sound registers, as qrx-win32's DirectSound (win32/sound_ec64.c);
 *   - elsewhere: into the WAV file named by QRX_I386_DSP (host tests), else nowhere.
 * Either way the device behaves as one with half a second of buffer that drains in real time
 * (GETOSPACE, GETODELAY), so players keep their pace and A/V sync. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/time.h>
#include <unistd.h>
#include "qrx_dsp.h"

#define AFMT_U8      0x08u
#define AFMT_S16_LE  0x10u
#define AFMT_S16_BE  0x20u

#if defined(__m68k64__)
#define BOARD(off) (0xFFFFFFFF00000000ull + (off))
#define BOARD_ID_MAGIC 0x5152584543363442ull
#define R64(off) (*(volatile uint64_t *)BOARD(off))
#define R32(off) (*(volatile uint32_t *)BOARD(off))
#define AUDIO_ADDR 0x500u
#define AUDIO_FRAMES 0x508u
#define AUDIO_GO 0x50Cu
#define AUDIO_QUEUED 0x510u
#define BOARD_RATE 48000u
#define BOARD_TARGET 4096u          /* frames queued on the host at most, as sound_ec64.c */
#define RING 24000u                 /* half a second at 48 kHz */
#endif

struct qdsp {
    uint32_t rate, chans, fmt;
    uint64_t written;               /* bytes taken since the last reset */
    uint64_t t0;                    /* microseconds at the first byte after a reset */
    FILE *wav;
    uint32_t wav_bytes;
#if defined(__m68k64__)
    int board;
    uint64_t pos;                   /* 32.32 position in the source between writes */
    uint32_t *ring;                 /* 48 kHz frames not yet handed to the board */
    uint32_t rhead, rlen;
#endif
};

#if defined(__m68k64__)
static void feed_board(qdsp *d);
static uint32_t board_bytes(qdsp *d, uint32_t frames48);
#endif

static uint64_t now_us(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000000u + (uint64_t)tv.tv_usec;
}

static uint32_t frame_bytes(const qdsp *d)
{
    return d->chans * (d->fmt == AFMT_U8 ? 1u : 2u);
}

static void wr_le32(unsigned char *b, uint32_t v) { b[0] = (unsigned char)v; b[1] = (unsigned char)(v >> 8); b[2] = (unsigned char)(v >> 16); b[3] = (unsigned char)(v >> 24); }
static void wr_le16(unsigned char *b, uint32_t v) { b[0] = (unsigned char)v; b[1] = (unsigned char)(v >> 8); }

static void wav_header(qdsp *d)
{
    unsigned char h[44];
    uint32_t fb = frame_bytes(d);
    if (!d->wav) return;
    memcpy(h, "RIFF", 4); wr_le32(h + 4, 36u + d->wav_bytes); memcpy(h + 8, "WAVEfmt ", 8);
    wr_le32(h + 16, 16); wr_le16(h + 20, 1); wr_le16(h + 22, d->chans); wr_le32(h + 24, d->rate);
    wr_le32(h + 28, d->rate * fb); wr_le16(h + 32, fb); wr_le16(h + 34, d->fmt == AFMT_U8 ? 8u : 16u);
    memcpy(h + 36, "data", 4); wr_le32(h + 40, d->wav_bytes);
    fseek(d->wav, 0, SEEK_SET);
    fwrite(h, 1, sizeof(h), d->wav);
    fseek(d->wav, 0, SEEK_END);
}

qdsp *qdsp_open(void)
{
    qdsp *d = (qdsp *)calloc(1, sizeof(qdsp));
    const char *w = getenv("QRX_I386_DSP");
    if (!d) return NULL;
    d->rate = 8000; d->chans = 1; d->fmt = AFMT_U8;         /* OSS's defaults */
#if defined(__m68k64__)
    d->board = R64(0) == BOARD_ID_MAGIC;
    if (d->board && !(d->ring = (uint32_t *)malloc(RING * sizeof(uint32_t)))) d->board = 0;
#endif
    if (w && *w && (d->wav = fopen(w, "wb")) != NULL)
        wav_header(d);
    return d;
}

void qdsp_close(qdsp *d)
{
    if (!d) return;
    if (d->wav) { wav_header(d); fclose(d->wav); }
#if defined(__m68k64__)
    free(d->ring);
#endif
    free(d);
}

/* bytes still queued: written minus what the device has played since t0 */
static uint64_t queued(qdsp *d)
{
    uint64_t played, bps = (uint64_t)d->rate * frame_bytes(d);
    if (!d->written) return 0;
    played = (now_us() - d->t0) * bps / 1000000u;
    if (played >= d->written) {                 /* ran dry: the clock starts again */
        d->written = 0;
        return 0;
    }
    return d->written - played;
}

uint32_t qdsp_capacity(const qdsp *d)
{
#if defined(__m68k64__)
    if (d->board) return (uint32_t)((uint64_t)RING * d->rate / BOARD_RATE) * frame_bytes(d);
#endif
    uint32_t c = d->rate * frame_bytes(d) / 2u;   /* half a second */
    return c < 4096u ? 4096u : c & ~3u;
}

uint32_t qdsp_space(qdsp *d)
{
#if defined(__m68k64__)
    if (d->board) { feed_board(d); return (board_bytes(d, RING - d->rlen) / frame_bytes(d)) * frame_bytes(d); }
#endif
    uint64_t q = queued(d), c = qdsp_capacity(d);
    return q >= c ? 0u : (uint32_t)(c - q);
}

uint32_t qdsp_delay(qdsp *d)
{
#if defined(__m68k64__)
    if (d->board) { uint32_t q; feed_board(d); q = R32(AUDIO_QUEUED); return board_bytes(d, d->rlen + (q < BOARD_TARGET * 4u ? q : 0u)); }
#endif
    return (uint32_t)queued(d);
}

void qdsp_reset(qdsp *d)
{
    d->written = 0;
#if defined(__m68k64__)
    d->pos = 0; d->rlen = 0;
#endif
}

/* SNDCTL_DSP_SPEED/SETFMT/CHANNELS: what the device takes, the value it gives back */
uint32_t qdsp_set_rate(qdsp *d, uint32_t r)
{
    if (r < 4000u) r = 4000u;
    if (r > 96000u) r = 96000u;
    if (r != d->rate) { qdsp_reset(d); d->rate = r; if (d->wav) wav_header(d); }
    return d->rate;
}
uint32_t qdsp_set_fmt(qdsp *d, uint32_t f)
{
    if (f == 0xFFFFFFFFu || f == 0) return d->fmt;          /* AFMT_QUERY */
    f = f == AFMT_U8 ? AFMT_U8 : f == AFMT_S16_BE ? AFMT_S16_BE : AFMT_S16_LE;
    if (f != d->fmt) { qdsp_reset(d); d->fmt = f; if (d->wav) wav_header(d); }
    return d->fmt;
}
uint32_t qdsp_set_chans(qdsp *d, uint32_t c)
{
    c = c >= 2u ? 2u : 1u;
    if (c != d->chans) { qdsp_reset(d); d->chans = c; if (d->wav) wav_header(d); }
    return d->chans;
}
uint32_t qdsp_formats(void) { return AFMT_U8 | AFMT_S16_LE | AFMT_S16_BE; }

static int32_t sample_at(const qdsp *d, const uint8_t *b, uint32_t frame, uint32_t ch)
{
    const uint8_t *p = b + frame * frame_bytes(d) + (d->chans == 2u ? ch : 0u) * (d->fmt == AFMT_U8 ? 1u : 2u);
    if (d->fmt == AFMT_U8) return ((int32_t)p[0] - 128) * 256;
    if (d->fmt == AFMT_S16_BE) return (int16_t)(p[0] << 8 | p[1]);
    return (int16_t)(p[0] | p[1] << 8);
}

#if defined(__m68k64__)
/* hands the ring's frames to the board as far as its queue takes them */
static void feed_board(qdsp *d)
{
    static uint32_t out[BOARD_TARGET];
    uint32_t q = R32(AUDIO_QUEUED), n = 0;
    if (q >= BOARD_TARGET || !d->rlen) return;
    while (n < BOARD_TARGET - q && d->rlen) {
        out[n++] = d->ring[d->rhead];
        d->rhead = (d->rhead + 1) % RING; d->rlen--;
    }
    R64(AUDIO_ADDR) = (uint64_t)(uintptr_t)out;
    R32(AUDIO_FRAMES) = n;
    R32(AUDIO_GO) = 1;
}
/* the source's frames, at d->rate, resampled into the ring at 48 kHz stereo */
static void to_ring(qdsp *d, const uint8_t *b, uint32_t frames)
{
    uint64_t step = ((uint64_t)d->rate << 32) / BOARD_RATE, end = (uint64_t)frames << 32;
    while (d->pos < end && d->rlen < RING) {
        uint32_t f = (uint32_t)(d->pos >> 32);
        int32_t l = sample_at(d, b, f, 0), r = sample_at(d, b, f, 1);
        d->ring[(d->rhead + d->rlen) % RING] = (uint32_t)(uint16_t)l << 16 | (uint16_t)r;
        d->rlen++;
        d->pos += step;
    }
    d->pos = d->pos >= end ? d->pos - end : 0;
    feed_board(d);
}
/* 48 kHz frames still to be played, as source bytes */
static uint32_t board_bytes(qdsp *d, uint32_t frames48)
{
    return (uint32_t)((uint64_t)frames48 * d->rate / BOARD_RATE) * frame_bytes(d);
}
#endif

/* write(): takes what fits (all of it when the program asked GETOSPACE first), 0 when full */
uint32_t qdsp_write(qdsp *d, const uint8_t *b, uint32_t n)
{
    uint32_t fb = frame_bytes(d), sp = qdsp_space(d), frames;
    if (n > sp) n = sp;
    n -= n % fb;
    if (!n) return 0;
    frames = n / fb;
    if (!d->written) d->t0 = now_us();
    d->written += n;
    if (d->wav) { fwrite(b, 1, n, d->wav); d->wav_bytes += n; }
#if defined(__m68k64__)
    if (d->board) to_ring(d, b, frames);
#else
    (void)frames; (void)sample_at;
#endif
    return n;
}
