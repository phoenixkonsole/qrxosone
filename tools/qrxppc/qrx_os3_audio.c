/*
 * QRXOS3: the sound chips a (Vampire) Amiga program plays on by itself, mixed into the board's
 * audio ring (48 kHz stereo, 16 bit; qrx_mos_ahi.c), as AHI requests are.
 *
 * Paula: four channels, registers at $DFF0A0 + 16 n (pointer, length in words, period, volume
 * 0-64), started and stopped by DMACON ($DFF096; DMAEN and AUD0-3), 8-bit signed samples, channels
 * 0 and 3 left, 1 and 2 right. Arne (the Vampire's SAGA): sixteen channels at $DFF400 + 16 n
 * (pointer, length in sample pairs, volume left/right 0-255, control: 16-bit, one-shot, stereo,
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
static unsigned irq_pend;   /* Paula channels whose interrupt is due (raised outside the mixer) */
static int in_irq;
static uint16_t dmacon = 0x0200, dmacon2;   /* DMAEN is on, as the system leaves it */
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
    if (n < 4 && !c->arne)
        irq_pend |= 1u << n;        /* Paula: the buffer is latched, the registers are free again */
}

/* the due audio interrupts (not nested: a handler that starts DMA gets its next one later) */
static void irq_run(qrx_mos_t *m)
{
    unsigned n;
    if (in_irq || !irq_pend)
        return;
    in_irq = 1;
    for (n = 0; n < 4; n++)
        if (irq_pend & (1u << n)) {
            int r = qrx_os3_paula_irq(m, n);
            if (r < 0)
                break;                          /* not now: still due */
            irq_pend &= ~(1u << n);
            if (r)
                qrx_os3_audio_regs(m);
        }
    in_irq = 0;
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
        vl = (int32_t)(v >> 8);
        vr = (int32_t)(v & 0xFFu);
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
            irq_run(m);                         /* (its interrupt queues the one after) */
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

void qrx_os3_audio_tick(qrx_mos_t *m)
{
    static uint32_t buf[CHUNK];
    uint64_t t = now_us();
    int queued;
    uint32_t want, i;
    unsigned n, active = 0;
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
    if (!active || !want) {
        irq_run(m);                             /* (a channel started: its first interrupt) */
        return;
    }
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
    irq_run(m);
}
