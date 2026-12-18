/*
 * ahi.device for QRXMorphOS: the device interface of AHI (CMD_WRITE of an
 * AHIRequest), what MorphOS programs such as BlueFox (cubeb's AHI backend)
 * play their sound with.
 *
 * In QRX OS One 64 the sound goes to the 68100EC64 board's audio ring
 * (QEC64_AUDIO_*: 48 kHz stereo, 16 bit; the engine plays it on the host or,
 * headless, writes it to --audio-wav).  Elsewhere requests take the time their
 * sound lasts and are silent, so programs pace themselves the same way.
 *
 * A request is resampled to 48 kHz when it is queued, its frames go to the
 * ring as the ring has room, and it is replied once the board has played its
 * last frame.  Requests play one after another, in the order they came
 * (ahir_Link asks for exactly that).  AHI's library interface (AHI_NO_UNIT
 * opens, AHI_AllocAudioA ...) has no sound.
 */
#include "qrx_mos.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))

/* struct AHIRequest: IOStdReq (io_Actual 32, io_Length 36, io_Data 40),
 * ahir_Version 48, ahir_Type 60, ahir_Frequency 64, ahir_Volume 68,
 * ahir_Position 72, ahir_Link 76 */
#define AHIR_TYPE 60
#define AHIR_FREQ 64
#define AHIR_VOLUME 68
#define AHIR_POSITION 72

#define AHIST_M8S 0u          /* devices/ahi.h: M8S 0, M16S 1, S8S 2, S16S 3, M32S 8, S32S 10 */
#define AHIST_M16S 1u
#define AHIST_S8S 2u
#define AHIST_S16S 3u
#define AHIST_M32S 8u
#define AHIST_S32S 10u

#define OUT_HZ 48000u
#define MAX_REQ 64
/* A request comes back while this much of its sound (and what follows) is
 * still ahead in the ring: double-buffering programs (cubeb) then have 100 ms
 * to render the next one, which a guest under emulation needs, or the ring
 * runs dry between requests.  QRX_MOS_AHI_LEAD_MS changes it. */
#define LEAD_MS 100u

#if defined(__AROS__) && defined(__m68k64__)
#define BOARD_Q(off) (*(volatile uint64_t *)(0xFFFFFFFF00000000UL + (off)))
#define BOARD_L(off) (*(volatile uint32_t *)(0xFFFFFFFF00000000UL + (off)))
#define BOARD_MAGIC 0x5152584543363442ULL      /* "QRXEC64B" */
#define AUDIO_ADDR 0x0500u
#define AUDIO_FRAMES 0x0508u
#define AUDIO_GO 0x050Cu
#define AUDIO_QUEUED 0x0510u
#define AUDIO_RATE 0x0514u
#define HAVE_BOARD 1
#endif

typedef struct {
    qrx_mos_t *m;
    uint32_t io;
    uint32_t *frames;        /* 48 kHz, (left << 16) | right, host order */
    uint32_t cap;            /* frames the buffer holds (buffers are reused: see buf_get) */
    uint32_t n, pushed;
    uint64_t end;            /* the stream position after its last frame */
} ahi_req_t;

static ahi_req_t reqs[MAX_REQ];
static unsigned nreqs;
static uint64_t pushed_total;           /* frames handed to the board (or the clock) */
static uint64_t sim_base, sim_ms;       /* no board: frames played by sim_ms */
static int board = -1;                  /* 1: the EC64 audio ring is there */
#ifdef HAVE_BOARD
static uint32_t stage[4096] __attribute__((aligned(16)));
#endif
unsigned long qrx_mos_ahi_frames;       /* (--heartbeat) */

/* buffers of finished requests, for the next ones (a malloc and a free per request cost) */
static struct { uint32_t *p; uint32_t cap; } spare[8];

static uint32_t *buf_get(uint32_t n, uint32_t *cap)
{
    unsigned i, best = 8;
    for (i = 0; i < 8; i++)
        if (spare[i].p && spare[i].cap >= n && (best == 8 || spare[i].cap < spare[best].cap))
            best = i;
    if (best < 8) {
        uint32_t *p = spare[best].p;
        *cap = spare[best].cap;
        spare[best].p = NULL;
        return p;
    }
    *cap = n < 4096u ? 4096u : n;
    return (uint32_t *)malloc(*cap * sizeof(uint32_t));
}

static void buf_put(uint32_t *p, uint32_t cap)
{
    unsigned i, small = 0;
    if (!p)
        return;
    for (i = 0; i < 8; i++) {
        if (!spare[i].p) {
            spare[i].p = p;
            spare[i].cap = cap;
            return;
        }
        if (spare[i].cap < spare[small].cap)
            small = i;
    }
    if (spare[small].cap < cap) {                   /* keep the larger one */
        free(spare[small].p);
        spare[small].p = p;
        spare[small].cap = cap;
    } else {
        free(p);
    }
}

static int board_there(void)
{
#ifdef HAVE_BOARD
    if (board < 0)
        board = !getenv("QRX_MOS_NOAUDIO") && BOARD_Q(0) == BOARD_MAGIC && BOARD_L(AUDIO_RATE) == OUT_HZ;
#else
    board = 0;
#endif
    return board > 0;
}

/* how far the board (or the clock) has played */
static uint64_t played(void)
{
#ifdef HAVE_BOARD
    if (board > 0) {
        uint32_t q = BOARD_L(AUDIO_QUEUED);
        return pushed_total > q ? pushed_total - q : 0;
    }
#endif
    {
        uint64_t now = qrx_mos_now_ms(), p = sim_base + (now - sim_ms) * (OUT_HZ / 1000u);
        if (p >= pushed_total) {        /* caught up: the clock waits for the next sound */
            sim_base = pushed_total;
            sim_ms = now;
            return pushed_total;
        }
        return p;
    }
}

static uint64_t lead_frames(void)
{
    static long lead = -1;
    if (lead < 0) {
        const char *e = getenv("QRX_MOS_AHI_LEAD_MS");
        lead = e ? atol(e) : (long)LEAD_MS;
        if (lead < 0 || lead > 1000)
            lead = LEAD_MS;
    }
    return (uint64_t)lead * (OUT_HZ / 1000u);
}

/* hands frames to the board; returns how many it took */
static uint32_t push(const uint32_t *f, uint32_t n)
{
#ifdef HAVE_BOARD
    if (board > 0) {
        uint32_t done = 0;
        while (done < n) {
            uint32_t k = n - done < 4096u ? n - done : 4096u, i, took;
            for (i = 0; i < k; i++)
                stage[i] = f[done + i];       /* (big-endian guest: the ring's word as is) */
            BOARD_Q(AUDIO_ADDR) = (uint64_t)(uintptr_t)stage;
            BOARD_L(AUDIO_FRAMES) = k;
            BOARD_L(AUDIO_GO) = 1;
            took = BOARD_L(AUDIO_GO);
            done += took;
            if (took < k)
                break;                          /* the ring is full: later */
        }
        pushed_total += done;
        return done;
    }
#endif
    if (pushed_total == sim_base) {             /* the clock starts with the first frame */
        sim_ms = qrx_mos_now_ms();
    }
    pushed_total += n;
    (void)f;
    return n;
}

/* Frames mixed elsewhere (QRXOS3's Paula and Arne, qrx_os3_audio.c) into the same ring: how many
 * frames are queued and not yet played (-1: no board, the sound goes nowhere), and the push. */
int qrx_mos_ahi_raw_queued(void)
{
    if (!board_there())
        return -1;
    return (int)(pushed_total - played());
}

uint32_t qrx_mos_ahi_raw_push(const uint32_t *f, uint32_t n)
{
    if (!board_there())
        return n;
    return push(f, n);
}

static int16_t clamp16(int32_t v)
{
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

/* the request's sound at 48 kHz */
static int convert(qrx_mos_t *m, uint32_t io, ahi_req_t *r)
{
    uint32_t type = RD32(io + AHIR_TYPE), freq = RD32(io + AHIR_FREQ);
    uint32_t data = RD32(io + 40), len = RD32(io + 36);
    int32_t vol = (int32_t)RD32(io + AHIR_VOLUME), pos = (int32_t)RD32(io + AHIR_POSITION);
    unsigned ch = (type == AHIST_S8S || type == AHIST_S16S || type == AHIST_S32S) ? 2u : 1u;
    unsigned bps = (type == AHIST_M8S || type == AHIST_S8S) ? 1u
                 : (type == AHIST_M16S || type == AHIST_S16S) ? 2u : 4u;
    uint32_t in, out, i;
    int32_t lvol, rvol;
    if (type != AHIST_M8S && type != AHIST_S8S && type != AHIST_M16S && type != AHIST_S16S &&
        type != AHIST_M32S && type != AHIST_S32S)
        return -3;                              /* AHIE_BADSAMPLETYPE */
    if (freq < 1000u || freq > 192000u)
        freq = OUT_HZ;
    static int ahi_debug = -1;
    if (ahi_debug < 0)
        ahi_debug = qrx_mos_env_on("QRX_AHI_DEBUG");
    if (ahi_debug) {
        static unsigned shown;
        if (shown++ < 8 || shown % 100 == 0)
            qrx_mos_log(m, "[ahi] %llu ms: CMD_WRITE %u, type %u, %u Hz, %u bytes, volume %08x, position %08x, link %08x",
                    (unsigned long long)qrx_mos_now_ms() % 1000000u, shown, type, freq, len, (unsigned)vol,
                    (unsigned)pos, RD32(io + 76));
    }
    in = len / (ch * bps);
    if (in && !qrx_mos_valid(m, data, in * ch * bps))
        return -3;
    out = (uint32_t)(((uint64_t)in * OUT_HZ + freq - 1u) / freq);
    r->frames = out ? buf_get(out, &r->cap) : NULL;
    if (out && !r->frames)
        return -1;
    r->n = out;
    if (vol < 0)
        vol = -vol;
    if (vol > 0x40000)
        vol = 0x40000;
    if (pos < 0)
        pos = 0;
    if (pos > 0x10000)
        pos = 0x10000;
    /* mono: the position pans (0x8000 is the middle, both sides full) */
    lvol = ch == 1 ? (int32_t)((int64_t)vol * (pos <= 0x8000 ? 0x10000 : 2 * (0x10000 - pos)) >> 16) : vol;
    rvol = ch == 1 ? (int32_t)((int64_t)vol * (pos >= 0x8000 ? 0x10000 : 2 * pos) >> 16) : vol;
    for (i = 0; i < out; i++) {
        /* linear interpolation between the two nearest input frames */
        uint64_t fp = (uint64_t)i * freq * 65536u / OUT_HZ;
        uint32_t k = (uint32_t)(fp >> 16), frac = (uint32_t)(fp & 0xFFFFu), c;
        int32_t s[2][2];
        for (c = 0; c < 2; c++) {
            uint32_t idx = k + c < in ? k + c : in - 1u, chn;
            for (chn = 0; chn < 2; chn++) {
                /* (the whole range was checked above: big-endian samples read in place) */
                const uint8_t *a = m->mem + data + (idx * ch + (ch == 2 ? chn : 0u)) * bps;
                int32_t v = bps == 1 ? (int32_t)(int8_t)a[0] << 8
                          : bps == 2 ? (int32_t)(int16_t)(uint16_t)(a[0] << 8 | a[1])
                          : (int32_t)((uint32_t)a[0] << 24 | (uint32_t)a[1] << 16 |
                                      (uint32_t)a[2] << 8 | a[3]) >> 16;
                s[c][chn] = v;
            }
        }
        {
            int32_t l = s[0][0] + (int32_t)(((int64_t)(s[1][0] - s[0][0]) * frac) >> 16);
            int32_t rr = s[0][1] + (int32_t)(((int64_t)(s[1][1] - s[0][1]) * frac) >> 16);
            l = (int32_t)(((int64_t)l * lvol) >> 16);
            rr = (int32_t)(((int64_t)rr * rvol) >> 16);
            r->frames[i] = (uint32_t)(uint16_t)clamp16(l) << 16 | (uint16_t)clamp16(rr);
        }
    }
    return 0;
}

/* replies the last request of the queue (the callers move it there) */
static void finish_last(int err)
{
    ahi_req_t r = reqs[--nreqs];
    qrx_mos_t *m = r.m;
    WR32(r.io + 32, err ? 0 : RD32(r.io + 36));  /* io_Actual */
    qrx_mos_wr8(m, r.io + 31, (uint8_t)err);
    buf_put(r.frames, r.cap);
    qrx_mos_reply_io(m, r.io);
}

/* takes request i out of the queue, keeping the order of the others */
static void unqueue(unsigned i, int err)
{
    ahi_req_t gone = reqs[i];
    memmove(&reqs[i], &reqs[i + 1], (nreqs - i - 1) * sizeof(reqs[0]));
    reqs[nreqs - 1] = gone;
    finish_last(err);
}

/* moves frames to the board and replies the requests that have been played;
 * returns when to look again (0: nothing playing) */
uint64_t qrx_mos_ahi_pump(qrx_mos_t *m)
{
    unsigned i;
    uint64_t p;
    if (!nreqs)
        return 0;
    /* the queue is in order: push the first ones that are not all out yet */
    for (i = 0; i < nreqs; i++) {
        ahi_req_t *r = &reqs[i];
        if (r->m != m || r->pushed == r->n)
            continue;
        r->pushed += push(r->frames + r->pushed, r->n - r->pushed);
        if (r->pushed < r->n)
            break;
        r->end = pushed_total;
        qrx_mos_ahi_frames += r->n;
    }
    p = played() + lead_frames();
    for (i = 0; i < nreqs;) {
        ahi_req_t *r = &reqs[i];
        if (r->m == m && r->pushed == r->n && r->end <= p) {
            unqueue(i, 0);
        } else {
            i++;
        }
    }
    return nreqs ? qrx_mos_now_ms() + 5u : 0;
}

/* CMD_WRITE (and the commands that only answer): 1 when queued, 0 when done at once */
int qrx_mos_ahi_begin(qrx_mos_t *m, uint32_t io)
{
    uint16_t cmd = qrx_mos_rd16(m, io + 28);
    ahi_req_t *r;
    int err;
    qrx_mos_wr8(m, io + 31, 0);
    WR32(io + 32, 0);
    if (qrx_mos_env_on("QRX_AHI_DEBUG")) {
        static unsigned said;
        if (said++ < 16)
            qrx_mos_log(m, "[ahi] request 0x%08x: command %u, %u bytes", io, cmd, RD32(io + 36));
    }
    if (cmd == 1 || cmd == 6 || cmd == 7 || cmd == 8)   /* CMD_RESET STOP START FLUSH */
        return 0;
    if (cmd != 3) {                                     /* CMD_WRITE */
        if (qrx_mos_env_on("QRX_AHI_DEBUG"))
            qrx_mos_log(m, "[ahi] command %u not known", cmd);
        qrx_mos_wr8(m, io + 31, (uint8_t)-3);           /* IOERR_NOCMD */
        return 0;
    }
    if (nreqs == MAX_REQ) {
        qrx_mos_wr8(m, io + 31, (uint8_t)-4);           /* IOERR_BADLENGTH: no room */
        return 0;
    }
    board_there();
    r = &reqs[nreqs];
    memset(r, 0, sizeof(*r));
    r->m = m;
    r->io = io;
    err = convert(m, io, r);
    if (err) {
        if (qrx_mos_env_on("QRX_AHI_DEBUG"))
            qrx_mos_log(m, "[ahi] CMD_WRITE refused: error %d", err);
        qrx_mos_wr8(m, io + 31, (uint8_t)err);
        return 0;
    }
    nreqs++;
    qrx_mos_wr8(m, io + 8, 5);                          /* NT_MESSAGE: in progress */
    qrx_mos_ahi_pump(m);
    return qrx_mos_ahi_pending(m, io);
}

int qrx_mos_ahi_pending(qrx_mos_t *m, uint32_t io)
{
    unsigned i;
    for (i = 0; i < nreqs; i++)
        if (reqs[i].m == m && reqs[i].io == io)
            return 1;
    return 0;
}

/* AbortIO: what was not played yet is dropped (frames already in the ring play out) */
int qrx_mos_ahi_abort(qrx_mos_t *m, uint32_t io)
{
    unsigned i;
    for (i = 0; i < nreqs; i++)
        if (reqs[i].m == m && reqs[i].io == io) {
            unqueue(i, -2);                             /* IOERR_ABORTED */
            return 1;
        }
    return 0;
}

/* CloseDevice: nothing of this program plays on */
void qrx_mos_ahi_close(qrx_mos_t *m, uint32_t io)
{
    qrx_mos_ahi_abort(m, io);
}

int qrx_mos_ahi_board(void)
{
    return board_there();
}
