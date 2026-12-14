/* QRX: a small ProTracker MOD player.
 *
 * Plays 4..32 channel modules (M.K., M!K!, FLT4, FLT8, 4CHN..9CHN, 10CH..32CH and the old
 * 15-sample format) with the ProTracker effects: arpeggio, portamento, tone portamento, vibrato,
 * tremolo, sample offset, volume slide, position jump, pattern break, set volume/speed/tempo and
 * the Exy commands (fine slides, finetune, pattern loop, retrigger, note cut/delay, pattern
 * delay). Output is interleaved stereo 16-bit at the rate given to qrx_mod_open, with the Amiga
 * channel order L R R L slightly blended. The song ends when its order list runs out or a jump
 * comes back to a position already played (the caller then loops it if it wants to). */
#include "qrx_mod.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAXCH 32
#define PAULA 3546894.6                 /* PAL clock / 2 */

static const int base_period[36] = {
    856, 808, 762, 720, 678, 640, 604, 570, 538, 508, 480, 453,
    428, 404, 381, 360, 339, 320, 302, 285, 269, 254, 240, 226,
    214, 202, 190, 180, 170, 160, 151, 143, 135, 127, 120, 113
};
static const uint8_t sine[32] = {
    0, 24, 49, 74, 97, 120, 141, 161, 180, 197, 212, 224, 235, 244, 250, 253,
    255, 253, 250, 244, 235, 224, 212, 197, 180, 161, 141, 120, 97, 74, 49, 24
};

typedef struct {
    const int8_t *d;
    uint32_t len, ls, ll;               /* in bytes */
    int fine, vol;
} smp_t;

typedef struct {
    int smp, on;
    double pos;
    int period, dperiod, vol, dvol, fine;
    int target, pspeed, vibspeed, vibdepth, vibpos, tremspeed, tremdepth, trempos;
    int eff, par, offset, looprow, loopcnt, pan;
    int dl_period, dl_smp;              /* a note held back by EDx */
} ch_t;

struct qrx_mod {
    int rate, nch, nsmp, songlen, npat;
    uint8_t ord[128];
    uint8_t *pat;
    int8_t *sdata;
    smp_t s[32];
    ch_t c[MAXCH];
    int speed, tempo, tick, row, opos, pdelay, pdelaycnt;
    int jump, jump_ord, brk_row, loopjump;
    double left;                        /* frames left in this tick */
    int ended;
    uint8_t seen[128][8];               /* (order, row) where a position was entered */
};

static int fine_period(int note, int fine)
{
    return (int)(base_period[note] * pow(2.0, -fine / 96.0) + 0.5);
}

static int note_of(int period)
{
    int i, best = 0, bd = 1 << 30;
    for (i = 0; i < 36; i++) {
        int d = abs(base_period[i] - period);
        if (d < bd) {
            bd = d;
            best = i;
        }
    }
    return best;
}

static void trigger(qrx_mod_t *p, ch_t *c, int smp, int period, int eff, int par)
{
    if (smp > 0 && smp <= p->nsmp) {
        c->smp = smp;
        c->vol = p->s[smp - 1].vol;
        c->fine = p->s[smp - 1].fine;
    }
    if (period && eff != 3 && eff != 5) {
        c->period = fine_period(note_of(period), c->fine);
        c->pos = 0;
        c->on = c->smp != 0;
        if (eff == 9) {
            if (par)
                c->offset = par << 8;
            c->pos = c->offset;
            if (c->smp && c->pos >= p->s[c->smp - 1].len)
                c->on = 0;
        }
        if (!(c->vibspeed && (eff == 4 || eff == 6)))
            c->vibpos = 0;
    }
}

static void vib(ch_t *c)
{
    int d = sine[c->vibpos & 31] * c->vibdepth / 128;
    c->dperiod = c->period + ((c->vibpos & 32) ? -d : d);
    c->vibpos = (c->vibpos + c->vibspeed) & 63;
}

static void volslide(ch_t *c)
{
    c->vol += (c->par >> 4) ? (c->par >> 4) : -(c->par & 15);
    c->vol = c->vol < 0 ? 0 : c->vol > 64 ? 64 : c->vol;
}

static void toneporta(ch_t *c)
{
    if (!c->target)
        return;
    if (c->period < c->target) {
        c->period += c->pspeed;
        if (c->period > c->target)
            c->period = c->target;
    } else if (c->period > c->target) {
        c->period -= c->pspeed;
        if (c->period < c->target)
            c->period = c->target;
    }
}

static void row_start(qrx_mod_t *p)
{
    const uint8_t *r = p->pat + ((size_t)p->ord[p->opos] * 64 + (size_t)p->row) * (size_t)p->nch * 4;
    int i;
    for (i = 0; i < p->nch; i++, r += 4) {
        ch_t *c = &p->c[i];
        int smp = (r[0] & 0xF0) | (r[2] >> 4), period = ((r[0] & 0x0F) << 8) | r[1];
        int eff = r[2] & 0x0F, par = r[3], x = par >> 4, y = par & 15;
        c->eff = eff;
        c->par = par;
        if (eff == 0xE && x == 0xD && y) {
            c->dl_smp = smp;
            c->dl_period = period;
        } else {
            if (eff == 0xE && x == 5 && period)
                c->fine = y >= 8 ? y - 16 : y;
            trigger(p, c, smp, period, eff, par);
            if ((eff == 3 || eff == 5) && period)
                c->target = fine_period(note_of(period), c->fine);
        }
        switch (eff) {
        case 3:
            if (par)
                c->pspeed = par;
            break;
        case 4:
            if (x)
                c->vibspeed = x;
            if (y)
                c->vibdepth = y;
            break;
        case 7:
            if (x)
                c->tremspeed = x;
            if (y)
                c->tremdepth = y;
            break;
        case 0xB:
            p->jump = 1;
            p->jump_ord = par;
            p->brk_row = 0;
            break;
        case 0xC:
            c->vol = par > 64 ? 64 : par;
            break;
        case 0xD:
            if (!p->jump)
                p->jump_ord = p->opos + 1;
            p->jump = 1;
            p->brk_row = x * 10 + y;
            if (p->brk_row > 63)
                p->brk_row = 0;
            break;
        case 0xE:
            switch (x) {
            case 1: c->period -= y; break;
            case 2: c->period += y; break;
            case 6:
                if (!y)
                    c->looprow = p->row;
                else if (!c->loopcnt) {
                    c->loopcnt = y;
                    p->loopjump = c->looprow + 1;
                } else if (--c->loopcnt)
                    p->loopjump = c->looprow + 1;
                break;
            case 0xA: c->vol = c->vol + y > 64 ? 64 : c->vol + y; break;
            case 0xB: c->vol = c->vol - y < 0 ? 0 : c->vol - y; break;
            case 0xE: if (!p->pdelaycnt) p->pdelay = y; break;
            }
            break;
        case 0xF:
            if (par && par < 32)
                p->speed = par;
            else if (par >= 32)
                p->tempo = par;
            break;
        }
        if (c->period && c->period < 28)
            c->period = 28;
        c->dperiod = c->period;
        c->dvol = c->vol;
    }
}

static void row_tick(qrx_mod_t *p)
{
    int i;
    for (i = 0; i < p->nch; i++) {
        ch_t *c = &p->c[i];
        int x = c->par >> 4, y = c->par & 15;
        c->dperiod = c->period;
        c->dvol = c->vol;
        switch (c->eff) {
        case 0:
            if (c->par && c->period) {
                int k = p->tick % 3, s = k == 1 ? x : k == 2 ? y : 0;
                c->dperiod = (int)(c->period * pow(2.0, -s / 12.0) + 0.5);
            }
            break;
        case 1:
            c->period -= c->par;
            if (c->period < 28)
                c->period = 28;
            c->dperiod = c->period;
            break;
        case 2:
            c->period += c->par;
            if (c->period > 3424)
                c->period = 3424;
            c->dperiod = c->period;
            break;
        case 3: toneporta(c); c->dperiod = c->period; break;
        case 4: vib(c); break;
        case 5: toneporta(c); c->dperiod = c->period; volslide(c); c->dvol = c->vol; break;
        case 6: vib(c); volslide(c); c->dvol = c->vol; break;
        case 7: {
            int d = sine[c->trempos & 31] * c->tremdepth / 64;
            c->dvol = c->vol + ((c->trempos & 32) ? -d : d);
            c->dvol = c->dvol < 0 ? 0 : c->dvol > 64 ? 64 : c->dvol;
            c->trempos = (c->trempos + c->tremspeed) & 63;
            break;
        }
        case 0xA: volslide(c); c->dvol = c->vol; break;
        case 0xE:
            if (x == 9 && y && p->tick % y == 0) {
                c->pos = 0;
                c->on = c->smp != 0;
            } else if (x == 0xC && p->tick == y)
                c->vol = c->dvol = 0;
            else if (x == 0xD && p->tick == y) {
                trigger(p, c, c->dl_smp, c->dl_period, 0, 0);
                c->dperiod = c->period;
                c->dvol = c->vol;
            }
            break;
        }
    }
}

static int enter(qrx_mod_t *p, int opos, int row)
{
    if (opos >= p->songlen || opos < 0)
        return 0;
    if (p->seen[opos][row >> 3] & (1 << (row & 7)))
        return 0;                       /* the song came round: it is over */
    p->seen[opos][row >> 3] |= (uint8_t)(1 << (row & 7));
    p->opos = opos;
    p->row = row;
    return 1;
}

static void next_tick(qrx_mod_t *p)
{
    if (++p->tick < p->speed * (1 + p->pdelaycnt)) {
        if (p->tick % p->speed)
            row_tick(p);
        return;
    }
    p->tick = 0;
    p->pdelaycnt = 0;
    if (p->loopjump) {
        p->row = p->loopjump - 1;
        p->loopjump = 0;
        p->jump = 0;
    } else if (p->jump) {
        p->jump = 0;
        if (!enter(p, p->jump_ord, p->brk_row)) {
            p->ended = 1;
            return;
        }
    } else if (++p->row >= 64 && !enter(p, p->opos + 1, 0)) {
        p->ended = 1;
        return;
    }
    row_start(p);
    p->pdelaycnt = p->pdelay;
    p->pdelay = 0;
}

void qrx_mod_rewind(qrx_mod_t *p)
{
    int i;
    memset(p->c, 0, sizeof(p->c));
    memset(p->seen, 0, sizeof(p->seen));
    for (i = 0; i < p->nch; i++)
        p->c[i].pan = ((i & 3) == 0 || (i & 3) == 3) ? 64 : 192;
    p->speed = 6;
    p->tempo = 125;
    p->tick = 0;
    p->pdelay = p->pdelaycnt = 0;
    p->jump = p->loopjump = 0;
    p->ended = !enter(p, 0, 0);
    p->left = 0;
    if (!p->ended)
        row_start(p);
}

qrx_mod_t *qrx_mod_open(const uint8_t *d, size_t size, int rate)
{
    static const struct { const char *tag; int nch; } tags[] = {
        { "M.K.", 4 }, { "M!K!", 4 }, { "FLT4", 4 }, { "4CHN", 4 }, { "FLT8", 8 }, { "CD81", 8 }, { "OKTA", 8 }
    };
    qrx_mod_t *p;
    int nsmp = 15, nch = 4, i, npat = 0;
    size_t hdr, pos, slen = 0;
    if (size < 600 || rate <= 0)
        return NULL;
    if (size >= 1084) {
        const uint8_t *t = d + 1080;
        for (i = 0; i < (int)(sizeof(tags) / sizeof(tags[0])); i++)
            if (!memcmp(t, tags[i].tag, 4)) {
                nsmp = 31;
                nch = tags[i].nch;
            }
        if (nsmp == 15 && t[0] >= '1' && t[0] <= '9' && !memcmp(t + 1, "CHN", 3)) {
            nsmp = 31;
            nch = t[0] - '0';
        }
        if (nsmp == 15 && t[0] >= '1' && t[0] <= '3' && t[1] >= '0' && t[1] <= '9' && !memcmp(t + 2, "CH", 2)) {
            nsmp = 31;
            nch = (t[0] - '0') * 10 + t[1] - '0';
        }
    }
    if (nch < 1 || nch > MAXCH)
        return NULL;
    hdr = nsmp == 31 ? 1084 : 600;
    pos = 20 + (size_t)nsmp * 30;
    if (!(p = (qrx_mod_t *)calloc(1, sizeof(*p))))
        return NULL;
    p->rate = rate;
    p->nch = nch;
    p->nsmp = nsmp;
    p->songlen = d[pos] > 128 ? 128 : d[pos];
    memcpy(p->ord, d + pos + 2, 128);
    for (i = 0; i < 128; i++) {
        if (nsmp == 15 && p->ord[i] > 63)
            goto bad;                   /* (not a module) */
        if (p->ord[i] + 1 > npat)
            npat = p->ord[i] + 1;
    }
    if (!p->songlen || hdr + (size_t)npat * 256 * nch > size)
        goto bad;
    p->npat = npat;
    for (i = 0; i < nsmp; i++) {
        const uint8_t *s = d + 20 + i * 30;
        smp_t *m = &p->s[i];
        m->len = (uint32_t)((s[22] << 8) | s[23]) * 2;
        m->fine = s[24] & 15;
        m->fine = m->fine >= 8 ? m->fine - 16 : m->fine;
        m->vol = s[25] > 64 ? 64 : s[25];
        m->ls = (uint32_t)((s[26] << 8) | s[27]) * 2;
        m->ll = (uint32_t)((s[28] << 8) | s[29]) * 2;
        slen += m->len;
    }
    if (!(p->pat = (uint8_t *)malloc((size_t)npat * 256 * nch)) || !(p->sdata = (int8_t *)calloc(1, slen + 1)))
        goto bad;
    memcpy(p->pat, d + hdr, (size_t)npat * 256 * nch);
    pos = hdr + (size_t)npat * 256 * nch;
    {
        size_t at = 0;
        for (i = 0; i < nsmp; i++) {
            smp_t *m = &p->s[i];
            size_t have = pos < size ? size - pos : 0;
            memcpy(p->sdata + at, d + pos, m->len < have ? m->len : have);
            m->d = p->sdata + at;
            if (m->len > have)
                m->len = (uint32_t)have;
            if (m->ls >= m->len)
                m->ll = 0;
            else if (m->ls + m->ll > m->len)
                m->ll = m->len - m->ls;
            at += m->len;
            pos += m->len;
        }
    }
    qrx_mod_rewind(p);
    return p;
bad:
    qrx_mod_close(p);
    return NULL;
}

int qrx_mod_read(qrx_mod_t *p, int16_t *out, int max)
{
    int n = 0, i;
    double scale = 1.5 * 4.0 / (p->nch < 4 ? 4 : p->nch);
    while (n < max && !p->ended) {
        int run;
        if (p->left < 1.0)
            p->left += p->rate * 2.5 / p->tempo;
        run = (int)p->left;
        if (run > max - n)
            run = max - n;
        for (i = 0; i < run; i++, n++) {
            double l = 0, r = 0;
            int k;
            for (k = 0; k < p->nch; k++) {
                ch_t *c = &p->c[k];
                const smp_t *s;
                uint32_t end, ip;
                double v, fr;
                if (!c->on || !c->smp || c->dperiod <= 0)
                    continue;
                s = &p->s[c->smp - 1];
                end = s->ll > 2 ? s->ls + s->ll : s->len;
                if (c->pos >= end) {
                    if (s->ll > 2)
                        c->pos = s->ls + fmod(c->pos - s->ls, (double)s->ll);
                    else {
                        c->on = 0;
                        continue;
                    }
                }
                ip = (uint32_t)c->pos;
                fr = c->pos - ip;
                v = s->d[ip];
                if (ip + 1 < end)
                    v += (s->d[ip + 1] - v) * fr;
                else if (s->ll > 2)
                    v += (s->d[s->ls] - v) * fr;
                v *= c->dvol;
                l += v * (256 - c->pan) / 256.0;
                r += v * c->pan / 256.0;
                c->pos += PAULA / c->dperiod / p->rate;
            }
            l *= scale;
            r *= scale;
            out[n * 2] = (int16_t)(l > 32767 ? 32767 : l < -32768 ? -32768 : l);
            out[n * 2 + 1] = (int16_t)(r > 32767 ? 32767 : r < -32768 ? -32768 : r);
        }
        p->left -= run;
        if (p->left < 1.0)
            next_tick(p);
    }
    return n;
}

void qrx_mod_close(qrx_mod_t *p)
{
    if (!p)
        return;
    free(p->pat);
    free(p->sdata);
    free(p);
}
