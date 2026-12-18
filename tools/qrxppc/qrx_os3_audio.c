/*
 * QRXOS3: the sound chips a (Vampire) Amiga program plays on by itself, mixed into the board's
 * audio ring (48 kHz stereo, 16 bit; qrx_mos_ahi.c), as AHI requests are.
 *
 * Paula: four channels, registers at $DFF0A0 + 16 n (pointer, length in words, period, volume
 * 0-64), started and stopped by DMACON ($DFF096; DMAEN and AUD0-3), 8-bit signed samples, channels
 * 0 and 3 left, 1 and 2 right. Arne (the Vampire's SAGA): sixteen channels at $DFF400 + 16 n
 * (pointer, length in sample pairs, volume left/right 0-$40 as Paula's, control: 16-bit, one-shot, stereo,
 * period), channels 0-3 being Paula's own voices, 4-15 started by DMACON2 ($DFF296). Both run at
 * the PAL colour clock (3546895 Hz / period). As on the chips, a playing channel takes the next
 * pointer and length from its registers when its buffer ends: players double-buffer that way.
 *
 * The registers are the chip area's RAM (qrx_os3.c, chipset_init): writes to DMACON and DMACON2
 * are taken (set/clear) and the word is cleared again, so that the next write shows; DMACONR
 * ($DFF002) and DMACON2R ($DFF202) read the state. A channel 0-3 whose Arne pointer was ever set
 * plays from its Arne registers, otherwise from Paula's.
 */
#include "qrx_mos.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define PAULA_HZ 3546895.0
#define OUT_HZ 48000u
#define LEAD 4800u              /* 100 ms ahead in the ring */
#define CHUNK 4800u

typedef struct {
    int on;
    uint32_t ptr, len_bytes;            /* the buffer playing: start and size in bytes */
    uint64_t frac;                      /* position in samples, 32.32 fixed point */
    uint32_t ctrl;                      /* Arne control (8-bit Paula: 0) */
    int arne;
} chan;

static chan ch[16];
static uint16_t dmacon = 0x0200, dmacon2;   /* DMAEN is on, as the system leaves it */
static uint16_t other_req;                  /* INTREQ's other requests: VERTB (vbl_run), raised by programs */
static uint16_t intena = 0x602C, aud_req;   /* INTENA as AmigaOS leaves it (INTEN EXTER VERTB PORTS SOFT: programs
                                             * save INTENAR and put it back, Maldita Castilla so); AUD0-3 raised, not yet run */
static uint64_t last_us;

static uint64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

static int uses_arne(qrx_mos_t *m, unsigned n)
{
    return n >= 4 || qrx_mos_rd32(m, 0xDFF400u + 16u * n) != 0;
}

/* (re)load channel n's buffer from its registers */
static void load(qrx_mos_t *m, unsigned n)
{
    chan *c = &ch[n];
    c->arne = uses_arne(m, n);
    if (c->arne) {
        uint32_t r = 0xDFF400u + 16u * n, len = qrx_mos_rd32(m, r + 4);
        c->ptr = qrx_mos_rd32(m, r);
        c->ctrl = qrx_mos_rd16(m, r + 0xA);
        /* a count is a pair of samples: 8-bit 2 bytes, 16-bit 4, stereo 16-bit 8 */
        c->len_bytes = len * ((c->ctrl & 4u) ? 8u : (c->ctrl & 1u) ? 4u : 2u);
    } else {
        uint32_t r = 0xDFF0A0u + 16u * n, len = qrx_mos_rd16(m, r + 4);
        c->ptr = qrx_mos_rd32(m, r);
        c->ctrl = 0;
        c->len_bytes = (len ? len : 65536u) * 2u;
    }
    c->frac = 0;
    if (n < 4)
        aud_req |= (uint16_t)(1u << n);         /* Paula asks for the next buffer when it latches one */
    {
        static int dbg = -1;
        static unsigned cnt;
        if (dbg < 0)
            dbg = qrx_mos_env_on("QRX_OS3_AUDIODEBUG");
        if (dbg && cnt++ < 300)
            qrx_mos_log(m, "audio: ch%u %s ptr %08x bytes %u per %u vol %04x ctrl %04x", n, c->arne ? "arne" : "paula", c->ptr,
                        c->len_bytes, c->arne ? qrx_mos_rd16(m, 0xDFF40Cu + 16u * n) : qrx_mos_rd16(m, 0xDFF0A6u + 16u * n),
                        c->arne ? qrx_mos_rd16(m, 0xDFF408u + 16u * n) : qrx_mos_rd16(m, 0xDFF0A8u + 16u * n), c->ctrl);
    }
    if (!c->ptr || c->ptr >= m->mem_size || c->len_bytes > m->mem_size - c->ptr)
        c->len_bytes = 0;
}

/* DMACON / DMACON2 written since the last look: set or clear, then the word is cleared. Also called
 * after every interrupt handler (qrx_os3.c): players clear a channel's DMA in their music interrupt
 * and set it in a one-shot timer's, and the note starts only if both are seen. */
void qrx_os3_audio_regs(qrx_mos_t *m)
{
    uint16_t w = qrx_mos_rd16(m, 0xDFF096u), w2 = qrx_mos_rd16(m, 0xDFF296u), old = dmacon, old2 = dmacon2;
    unsigned n;
    {
        static int dbg = -1;
        static unsigned cnt;
        if (dbg < 0)
            dbg = qrx_mos_env_on("QRX_OS3_AUDIODEBUG");
        if (dbg && (w || w2) && cnt++ < 300)
            qrx_mos_log(m, "audio: DMACON %04x DMACON2 %04x (state %04x)", w, w2, dmacon);
    }
    if (w) {
        dmacon = (w & 0x8000u) ? (uint16_t)(dmacon | (w & 0x7FFFu)) : (uint16_t)(dmacon & ~w);
        qrx_mos_wr16(m, 0xDFF096u, 0);
    }
    {
        /* INTENA ($DFF09A) and INTREQ ($DFF09C): set/clear words as DMACON; INTENAR/INTREQR read them */
        uint16_t ie = qrx_mos_rd16(m, 0xDFF09Au), ir = qrx_mos_rd16(m, 0xDFF09Cu), core = qrx_mos_rd16(m, 0xDFF01Cu);
        if (core != intena)
            /* the core applied every write to INTENAR already (qrx_amiga_chips.h); $DFF09A holds only
             * the last of them: $7FFF then $C000 in one slice left VERTB on here and the core's
             * INTENAR was overwritten with it (Maldita Castilla's VERTB handler stopped) */
            intena = core;
        else if (ie)
            intena = (ie & 0x8000u) ? (uint16_t)(intena | (ie & 0x7FFFu)) : (uint16_t)(intena & ~ie);
        if (ie)
            qrx_mos_wr16(m, 0xDFF09Au, 0);
        if (ir) {
            if (!(ir & 0x8000u)) {
                aud_req &= (uint16_t)~((ir >> 7) & 0xFu);
                other_req &= (uint16_t)~ir;
            } else
                other_req |= (uint16_t)(ir & 0x387Fu);   /* a program raises one itself (not AUD0-3) */
            qrx_mos_wr16(m, 0xDFF09Cu, 0);
        }
        qrx_mos_wr16(m, 0xDFF01Cu, intena);
        qrx_mos_wr16(m, 0xDFF01Eu, (uint16_t)(other_req | aud_req << 7));
    }
    if (w2) {
        dmacon2 = (w2 & 0x8000u) ? (uint16_t)(dmacon2 | (w2 & 0x7FFFu)) : (uint16_t)(dmacon2 & ~w2);
        qrx_mos_wr16(m, 0xDFF296u, 0);
    }
    for (n = 0; n < 16; n++) {
        int was = n < 4 ? (old & 0x200u) && (old & (1u << n)) : (old2 >> (n - 4)) & 1u;
        int is = n < 4 ? (dmacon & 0x200u) && (dmacon & (1u << n)) : (dmacon2 >> (n - 4)) & 1u;
        if (is && !was)
            load(m, n);                         /* DMA on: the channel starts at its pointer */
        ch[n].on = is;
    }
    qrx_mos_wr16(m, 0xDFF002u, (uint16_t)(dmacon & 0x7FFFu));
    qrx_mos_wr16(m, 0xDFF202u, dmacon2);
}

/* one channel mixed into acc[] (left, right interleaved) for n output frames; its registers (period,
 * volume) are read once per block, its samples straight from memory */
static void mix(qrx_mos_t *m, unsigned n, int32_t *acc, uint32_t frames)
{
    chan *c = &ch[n];
    uint32_t i, per, step_bytes;
    int32_t vl, vr;
    uint64_t step;
    if (c->arne) {
        uint32_t a = 0xDFF400u + 16u * n, v = qrx_mos_rd16(m, a + 8);
        per = qrx_mos_rd16(m, a + 0xC);
        /* each side as Paula's scale, $40 full (Monster Smash scales its voices to at most $40;
         * read as 0-255 its effects played at a tenth and its music at 1 %); more is full */
        vl = (int32_t)(v >> 8);
        vr = (int32_t)(v & 0xFFu);
        vl = (vl > 64 ? 64 : vl) * 4;
        vr = (vr > 64 ? 64 : vr) * 4;
    } else {
        uint32_t a = 0xDFF0A0u + 16u * n, v = qrx_mos_rd16(m, a + 8) & 0x7Fu;
        per = qrx_mos_rd16(m, a + 6);
        if (v > 64) v = 64;
        vl = (n == 0 || n == 3) ? (int32_t)v * 4 : 0;          /* 0-256, as Arne's 0-255 */
        vr = (n == 1 || n == 2) ? (int32_t)v * 4 : 0;
    }
    if (per < 60u)
        per = 60u;                              /* (Arne's top rate) */
    step = (uint64_t)((PAULA_HZ / per / OUT_HZ) * 4294967296.0);
    for (i = 0; i < frames; i++) {
        const uint8_t *p;
        uint32_t off;
        int32_t sl, sr;
        if (!c->len_bytes)
            return;
        step_bytes = (c->ctrl & 4u) ? 4u : (c->ctrl & 1u) ? 2u : 1u;
        off = (uint32_t)(c->frac >> 32) * step_bytes;
        if (off >= c->len_bytes) {
            if (c->arne && (c->ctrl & 2u)) {    /* one-shot: the channel stops */
                c->len_bytes = 0;
                c->on = 0;
                if (n < 4) dmacon &= (uint16_t)~(1u << n); else dmacon2 &= (uint16_t)~(1u << (n - 4));
                return;
            }
            load(m, n);                         /* the next buffer from the registers */
            if (!c->len_bytes)
                return;
            off = 0;
        }
        p = m->mem + c->ptr + off;
        if (c->ctrl & 4u) {
            sl = (int16_t)(p[0] << 8 | p[1]);
            sr = (int16_t)(p[2] << 8 | p[3]);
        } else if (c->ctrl & 1u) {
            sl = sr = (int16_t)(p[0] << 8 | p[1]);
        } else {
            sl = sr = (int8_t)p[0] * 256;
        }
        acc[2 * i] += sl * vl >> 9;            /* (two voices per side at full volume: no clipping) */
        acc[2 * i + 1] += sr * vr >> 9;
        c->frac += step;
    }
}

static int16_t clip(int32_t v) { return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }

static void aq_pump(qrx_mos_t *m);

void qrx_os3_audio_tick(qrx_mos_t *m)
{
    static uint32_t buf[CHUNK];
    uint64_t t = now_us();
    int queued;
    uint32_t want, i;
    unsigned n, active = 0;
    aq_pump(m);
    qrx_os3_audio_regs(m);
    for (n = 0; n < 16; n++)
        active |= (unsigned)ch[n].on << n;
    queued = qrx_mos_ahi_raw_queued();
    {
        static int dbg = -1;
        static uint64_t next;
        if (dbg < 0)
            dbg = qrx_mos_env_on("QRX_OS3_AUDIODEBUG");
        if (dbg && t >= next) {
            next = t + 2000000u;
            qrx_mos_log(m, "audio: dmacon %04x dmacon2 %04x active %04x queued %d ch0 ptr %08x len %u per %u vol %u",
                        dmacon, dmacon2, active, queued, ch[0].ptr, ch[0].len_bytes,
                        qrx_mos_rd16(m, 0xDFF0A6u), qrx_mos_rd16(m, 0xDFF0A8u));
            {
                char vb[200];
                size_t o = 0;
                for (n = 0; n < 16 && o < sizeof(vb) - 16; n++)
                    if (ch[n].on)
                        o += (size_t)snprintf(vb + o, sizeof(vb) - o, " %u:%04x", n, ch[n].arne ?
                                              qrx_mos_rd16(m, 0xDFF408u + 16u * n) : qrx_mos_rd16(m, 0xDFF0A8u + 16u * n));
                vb[o] = 0;
                qrx_mos_log(m, "audio: volumes%s", vb);
            }
            extern unsigned long qrx_os3_cia_calls;
            qrx_mos_log(m, "audio: cia calls %lu", qrx_os3_cia_calls);
            qrx_mos_log(m, "audio: ciaa vec %08x %08x able %02x cra %02x crb %02x | ciab vec %08x %08x able %02x cra %02x crb %02x ta %02x%02x",
                        m->cia_vec[0][0], m->cia_vec[0][1], m->cia_able[0], qrx_mos_rd8(m, 0xBFEE01u), qrx_mos_rd8(m, 0xBFEF01u),
                        m->cia_vec[1][0], m->cia_vec[1][1], m->cia_able[1], qrx_mos_rd8(m, 0xBFDE00u), qrx_mos_rd8(m, 0xBFDF00u),
                        qrx_mos_rd8(m, 0xBFD500u), qrx_mos_rd8(m, 0xBFD400u));
        }
    }
    if (queued >= 0)
        want = (uint32_t)queued < LEAD ? LEAD - (uint32_t)queued : 0;   /* keep the ring 100 ms ahead */
    else
        want = last_us ? (uint32_t)((t - last_us) * OUT_HZ / 1000000u) : 0;   /* no board: keep time */
    last_us = t;
    if (!active || !want)
        return;
    if (want > CHUNK)
        want = CHUNK;
    {
        static int32_t acc[2 * CHUNK];
        memset(acc, 0, sizeof(int32_t) * 2 * want);
        for (n = 0; n < 16; n++)
            if (ch[n].on)
                mix(m, n, acc, want);
        for (i = 0; i < want; i++)
            buf[i] = (uint32_t)(uint16_t)clip(acc[2 * i]) << 16 | (uint16_t)clip(acc[2 * i + 1]);
    }
    qrx_mos_ahi_raw_push(buf, want);
}

/* INTENA as the program left it */
unsigned qrx_os3_intena(void)
{
    return intena;
}

/* an interrupt request other than the audio ones (VERTB: the vertical blank of a program's own
 * level 3 handler), in INTREQR at once; the handler clears it in INTREQ */
void qrx_os3_intreq(qrx_mos_t *m, unsigned bits)
{
    other_req |= (uint16_t)(bits & 0x387Fu);
    qrx_mos_wr16(m, 0xDFF01Eu, (uint16_t)(other_req | aud_req << 7));
}

/* the audio interrupts (AUD0-3) that are raised and enabled: the caller runs their handlers
 * (SetIntVector, qrx_os3.c) with INTREQ's bit in D1, each only while its request is still up */
unsigned qrx_os3_audio_irq(void)
{
    /* (not taken here: the handler clears its request in INTREQ, as on the chips, and may serve
     * another channel's on the way: OpenLara's AUD0 handler does AUD2's too) */
    return (intena & 0x4000u) ? (unsigned)(aud_req & (intena >> 7) & 0xFu) : 0u;
}

/* audio.device's queue: a CMD_WRITE with ioa_Cycles 1 or more plays for its time (cycles x length x
 * period / the colour clock) and is replied then; the next request of its channel takes over
 * from it, as the device does (programs double-buffer by keeping two in flight and waiting for
 * the older: WWIII's sound task did nothing else, and with requests done at once it never let the
 * game's own task run) */
#define AQ_MAX 16
static struct { qrx_mos_t *m; uint32_t io; uint64_t us; } aq[4][AQ_MAX];
static unsigned aq_n[4];
static uint64_t aq_due[4];              /* when the head of the channel's queue has played */

static uint64_t aq_len_us(qrx_mos_t *m, uint32_t io)
{
    uint32_t len = qrx_mos_rd32(m, io + 38);
    uint16_t per = qrx_mos_rd16(m, io + 42), cycles = qrx_mos_rd16(m, io + 46);
    if (per < 124u)
        per = 124u;
    return (uint64_t)((double)cycles * (len & ~1u) * per * 1e6 / PAULA_HZ);
}

/* Paula's registers for a request's channels, and their DMA on */
static void aq_start(qrx_mos_t *m, uint32_t io)
{
    uint32_t unit = qrx_mos_rd32(m, io + 24) & 0xFu, data = qrx_mos_rd32(m, io + 34), len = qrx_mos_rd32(m, io + 38);
    uint16_t per = qrx_mos_rd16(m, io + 42), vol = qrx_mos_rd16(m, io + 44);
    uint8_t flags = qrx_mos_rd8(m, io + 30);
    unsigned n;
    for (n = 0; n < 4; n++)
        if (unit & (1u << n)) {
            uint32_t r = 0xDFF0A0u + 16u * n;
            qrx_mos_wr32(m, r, data);
            qrx_mos_wr16(m, r + 4, (uint16_t)(len / 2u));
            if (flags & 0x10u) {                    /* ADIOF_PERVOL */
                qrx_mos_wr16(m, r + 6, per);
                qrx_mos_wr16(m, r + 8, vol);
            }
            qrx_mos_wr32(m, 0xDFF400u + 16u * n, 0);   /* Paula's voice, not Arne's */
        }
    qrx_mos_wr16(m, 0xDFF096u, (uint16_t)(0x8200u | unit));
    qrx_os3_audio_regs(m);
}

/* the requests that have played are replied; the next of each channel starts */
static void aq_pump(qrx_mos_t *m)
{
    uint64_t t = now_us();
    unsigned n;
    for (n = 0; n < 4; n++)
        while (aq_n[n] && aq[n][0].m == m && t >= aq_due[n]) {
            uint32_t io = aq[n][0].io;
            memmove(&aq[n][0], &aq[n][1], (aq_n[n] - 1u) * sizeof(aq[n][0]));
            aq_n[n]--;
            qrx_mos_wr8(m, io + 31, 0);
            qrx_mos_reply_io(m, io);
            if (aq_n[n]) {
                aq_due[n] += aq[n][0].us;
                if (aq_due[n] < t)
                    aq_due[n] = t + aq[n][0].us;  /* (late: the program was not running) */
                aq_start(m, aq[n][0].io);
            } else {                                /* nothing more: the channel stops */
                qrx_mos_wr16(m, 0xDFF096u, (uint16_t)(1u << n));
                qrx_os3_audio_regs(m);
            }
        }
}

/* the request's place in the queues: channel in *n, index returned (-1: not queued) */
static int aq_find(qrx_mos_t *m, uint32_t io, unsigned *n)
{
    unsigned c, i;
    for (c = 0; c < 4; c++)
        for (i = 0; i < aq_n[c]; i++)
            if (aq[c][i].m == m && aq[c][i].io == io) {
                *n = c;
                return (int)i;
            }
    return -1;
}

/* audio.device's CMD_WRITE (struct IOAudio: ioa_Data 34, ioa_Length 38, ioa_Period 42, ioa_Volume 44,
 * ioa_Cycles 46) on the channels in io_Unit, as the device does it: Paula's registers and DMA. With
 * ioa_Cycles 0 the sample loops until AbortIO (GLQuake's sound: a ring it tracks by the channel's
 * interrupt); returns 1 then (the request stays in progress). Other requests go into their
 * channel's queue (above) and return 1 too; 0 when the request is done.
 * abort 1: AbortIO or CMD_FLUSH/ADCMD_FINISH/CMD_RESET, the channels stop (queued requests are
 * replied, IOERR_ABORTED). abort 2: 1 while the request is in a queue (CheckIO, WaitIO). */
int qrx_os3_audio_io(qrx_mos_t *m, uint32_t io, int abort)
{
    uint32_t unit = qrx_mos_rd32(m, io + 24) & 0xFu, data = qrx_mos_rd32(m, io + 34), len = qrx_mos_rd32(m, io + 38);
    uint16_t cmd = qrx_mos_rd16(m, io + 28);
    uint16_t cycles = qrx_mos_rd16(m, io + 46);
    unsigned n, c;
    int i;
    if (abort == 2) {
        aq_pump(m);
        return aq_find(m, io, &c) >= 0;
    }
    if (abort && (i = aq_find(m, io, &c)) >= 0) {   /* AbortIO of a queued request: that one */
        memmove(&aq[c][i], &aq[c][i + 1], (aq_n[c] - (unsigned)i - 1u) * sizeof(aq[c][0]));
        aq_n[c]--;
        qrx_mos_wr8(m, io + 31, (uint8_t)-2);       /* IOERR_ABORTED */
        qrx_mos_reply_io(m, io);
        if (i == 0) {
            if (aq_n[c]) {
                aq_due[c] = now_us() + aq[c][0].us;
                aq_start(m, aq[c][0].io);
            } else {
                qrx_mos_wr16(m, 0xDFF096u, (uint16_t)(1u << c));
                qrx_os3_audio_regs(m);
            }
        }
        return 0;
    }
    if (abort || cmd == 1 || cmd == 4 || cmd == 8 || cmd == 9) {   /* RESET, FLUSH, ADCMD_FINISH, STOP */
        if (!abort && (cmd == 1 || cmd == 4))
            for (n = 0; n < 4; n++)
                while ((unit & (1u << n)) && aq_n[n]) {
                    uint32_t q = aq[n][--aq_n[n]].io;
                    qrx_mos_wr8(m, q + 31, (uint8_t)-2);
                    qrx_mos_reply_io(m, q);
                }
        if (unit) {
            qrx_mos_wr16(m, 0xDFF096u, (uint16_t)unit);
            qrx_os3_audio_regs(m);
        }
        return 0;
    }
    if (cmd != 3 || !unit || !data || len < 2)       /* CMD_WRITE */
        return 0;
    if (cycles) {
        for (c = 0; c < 4 && !(unit & (1u << c)); c++)
            ;
        aq_pump(m);
        if (aq_n[c] < AQ_MAX) {
            aq[c][aq_n[c]].m = m;
            aq[c][aq_n[c]].io = io;
            aq[c][aq_n[c]].us = aq_len_us(m, io);
            if (aq_n[c]++ == 0) {
                aq_due[c] = now_us() + aq[c][0].us;
                aq_start(m, io);
            }
            return 1;
        }
    }
    aq_start(m, io);
    return cycles == 0;
}
