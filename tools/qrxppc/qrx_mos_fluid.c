/*
 * QRXMorphOS: fluidsynth.library, our own SoundFont 2 synthesizer behind the
 * functions of FluidSynth's MorphOS port (PPC SysV, the base in r12).  The
 * offsets were taken from the calls of Papio-Music (Arrangio, Composito,
 * Pulsio, Resonance); they follow FluidSynth 2's headers in order.
 *
 * The synthesizer plays the samples of a SoundFont 2 file the way its zones
 * say (key and velocity ranges, root key, tuning, loops, attenuation, pan,
 * volume envelope), with channel volume, expression, pan, sustain pedal,
 * pitch bend and drum channels.  No filters, LFOs, reverb or chorus: those
 * settings are accepted and do nothing.
 */
#include "qrx_mos.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define FL_OK 0u
#define FL_FAILED 0xffffffffu

/* ------------------------------------------------------------ SoundFont 2 */

enum {
    G_START = 0, G_END = 1, G_LSTART = 2, G_LEND = 3, G_START_C = 4, G_END_C = 12,
    G_PAN = 17, G_DELAY = 33, G_ATTACK = 34, G_HOLD = 35, G_DECAY = 36, G_SUSTAIN = 37,
    G_RELEASE = 38, G_INSTRUMENT = 41, G_KEYRANGE = 43, G_VELRANGE = 44, G_LSTART_C = 45,
    G_KEYNUM = 46, G_VELOCITY = 47, G_ATTEN = 48, G_LEND_C = 50, G_COARSE = 51, G_FINE = 52,
    G_SAMPLE = 53, G_MODES = 54, G_SCALE = 56, G_EXCL = 57, G_ROOT = 58, G_N = 61
};

typedef struct {
    int16_t g[G_N];
    uint64_t set;            /* generators the zone gives */
    uint8_t klo, khi, vlo, vhi;
} fl_zone_t;

typedef struct {
    uint16_t preset, bank;
    int zone0, nzones;       /* into the font's preset zones; zone0 may be a global zone */
    int global;
} fl_preset_t;

typedef struct {
    int zone0, nzones, global;
} fl_inst_t;

typedef struct {
    uint32_t start, end, lstart, lend, rate;
    uint8_t pitch;
    int8_t corr;
} fl_sample_t;

typedef struct {
    int id;
    uint8_t *file;
    const uint8_t *smpl;     /* 16-bit little-endian samples */
    uint32_t nsmpl;
    fl_preset_t *presets;
    int npresets;
    fl_zone_t *pzones;
    int npzones;
    fl_inst_t *insts;
    int ninsts;
    fl_zone_t *izones;
    int nizones;
    fl_sample_t *samples;
    int nsamples;
} fl_font_t;

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

/* a chunk of the RIFF list [p, end) with this id (or LIST of this type) */
static const uint8_t *riff_find(const uint8_t *p, const uint8_t *end, const char *id, const char *list,
                                uint32_t *size)
{
    while (p + 8 <= end) {
        uint32_t n = le32(p + 4);
        if (p + 8 + n > end)
            n = (uint32_t)(end - p - 8);
        if (!list && memcmp(p, id, 4) == 0) {
            *size = n;
            return p + 8;
        }
        if (list && memcmp(p, "LIST", 4) == 0 && n >= 4 && memcmp(p + 8, list, 4) == 0) {
            *size = n - 4;
            return p + 12;
        }
        p += 8 + n + (n & 1);
    }
    return NULL;
}

/* zones of bags [b0, b1): generators from gen records */
static int read_zones(const uint8_t *bag, uint32_t nbag, const uint8_t *gen, uint32_t ngen,
                      fl_zone_t **out)
{
    uint32_t i, k;
    fl_zone_t *z;
    if (nbag < 1)
        return 0;
    z = calloc(nbag, sizeof(*z));
    if (!z)
        return -1;
    for (i = 0; i + 1 < nbag; i++) {
        uint32_t g0 = le16(bag + i * 4), g1 = le16(bag + (i + 1) * 4);
        z[i].khi = z[i].vhi = 127;
        for (k = g0; k < g1 && k < ngen; k++) {
            uint16_t op = le16(gen + k * 4);
            const uint8_t *a = gen + k * 4 + 2;
            if (op == G_KEYRANGE) {
                z[i].klo = a[0];
                z[i].khi = a[1];
            } else if (op == G_VELRANGE) {
                z[i].vlo = a[0];
                z[i].vhi = a[1];
            } else if (op < G_N) {
                z[i].g[op] = (int16_t)le16(a);
                z[i].set |= 1ull << op;
            }
        }
    }
    *out = z;
    return (int)nbag - 1;
}

static void font_free(fl_font_t *f)
{
    if (!f)
        return;
    free(f->file);
    free(f->presets);
    free(f->pzones);
    free(f->insts);
    free(f->izones);
    free(f->samples);
    free(f);
}

static fl_font_t *font_load(const char *host)
{
    FILE *fp = fopen(host, "rb");
    long len;
    fl_font_t *f;
    const uint8_t *end, *sdta, *pdta, *c;
    const uint8_t *phdr, *pbag, *pgen, *inst, *ibag, *igen, *shdr;
    uint32_t n, nphdr, npbag, npgen, ninst, nibag, nigen, nshdr, i;

    if (!fp)
        return NULL;
    fseek(fp, 0, SEEK_END);
    len = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    f = calloc(1, sizeof(*f));
    if (!f || len < 12 || !(f->file = malloc((size_t)len)) ||
        fread(f->file, 1, (size_t)len, fp) != (size_t)len) {
        fclose(fp);
        font_free(f);
        return NULL;
    }
    fclose(fp);
    end = f->file + len;
    if (memcmp(f->file, "RIFF", 4) || memcmp(f->file + 8, "sfbk", 4))
        goto bad;
    if (!(sdta = riff_find(f->file + 12, end, NULL, "sdta", &n)) ||
        !(c = riff_find(sdta, sdta + n, "smpl", NULL, &f->nsmpl)))
        goto bad;
    f->smpl = c;
    f->nsmpl /= 2;
    if (!(pdta = riff_find(f->file + 12, end, NULL, "pdta", &n)))
        goto bad;
    end = pdta + n;
    if (!(phdr = riff_find(pdta, end, "phdr", NULL, &n))) goto bad;
    nphdr = n / 38;
    if (!(pbag = riff_find(pdta, end, "pbag", NULL, &n))) goto bad;
    npbag = n / 4;
    if (!(pgen = riff_find(pdta, end, "pgen", NULL, &n))) goto bad;
    npgen = n / 4;
    if (!(inst = riff_find(pdta, end, "inst", NULL, &n))) goto bad;
    ninst = n / 22;
    if (!(ibag = riff_find(pdta, end, "ibag", NULL, &n))) goto bad;
    nibag = n / 4;
    if (!(igen = riff_find(pdta, end, "igen", NULL, &n))) goto bad;
    nigen = n / 4;
    if (!(shdr = riff_find(pdta, end, "shdr", NULL, &n))) goto bad;
    nshdr = n / 46;
    if (nphdr < 2 || ninst < 2 || nshdr < 2)
        goto bad;
    if ((f->npzones = read_zones(pbag, npbag, pgen, npgen, &f->pzones)) < 0 ||
        (f->nizones = read_zones(ibag, nibag, igen, nigen, &f->izones)) < 0)
        goto bad;
    f->npresets = (int)nphdr - 1;
    f->presets = calloc((size_t)f->npresets, sizeof(*f->presets));
    f->ninsts = (int)ninst - 1;
    f->insts = calloc((size_t)f->ninsts, sizeof(*f->insts));
    f->nsamples = (int)nshdr - 1;
    f->samples = calloc((size_t)f->nsamples, sizeof(*f->samples));
    if (!f->presets || !f->insts || !f->samples)
        goto bad;
    for (i = 0; i < (uint32_t)f->npresets; i++) {
        const uint8_t *h = phdr + i * 38;
        fl_preset_t *p = &f->presets[i];
        p->preset = le16(h + 20);
        p->bank = le16(h + 22);
        p->zone0 = le16(h + 24);
        p->nzones = le16(h + 38 + 24) - p->zone0;
        if (p->zone0 + p->nzones > f->npzones || p->nzones < 0)
            p->nzones = 0;
        p->global = p->nzones > 0 && !(f->pzones[p->zone0].set & (1ull << G_INSTRUMENT));
    }
    for (i = 0; i < (uint32_t)f->ninsts; i++) {
        const uint8_t *h = inst + i * 22;
        fl_inst_t *in = &f->insts[i];
        in->zone0 = le16(h + 20);
        in->nzones = le16(h + 22 + 20) - in->zone0;
        if (in->zone0 + in->nzones > f->nizones || in->nzones < 0)
            in->nzones = 0;
        in->global = in->nzones > 0 && !(f->izones[in->zone0].set & (1ull << G_SAMPLE));
    }
    for (i = 0; i < (uint32_t)f->nsamples; i++) {
        const uint8_t *h = shdr + i * 46;
        fl_sample_t *s = &f->samples[i];
        s->start = le32(h + 20);
        s->end = le32(h + 24);
        s->lstart = le32(h + 28);
        s->lend = le32(h + 32);
        s->rate = le32(h + 36);
        s->pitch = h[40];
        s->corr = (int8_t)h[41];
        if (s->end > f->nsmpl)
            s->end = f->nsmpl;
    }
    return f;
bad:
    font_free(f);
    return NULL;
}

/* ------------------------------------------------------------ synthesizer */

#define FL_VOICES 64
#define FL_CHANS 16
#define FL_FONTS 8

enum { ENV_DELAY, ENV_ATTACK, ENV_HOLD, ENV_DECAY, ENV_SUSTAIN, ENV_RELEASE, ENV_OFF };

typedef struct {
    int on;                  /* playing (any stage but off) */
    int chan, key, vel, held, sustained, excl;
    unsigned id, age;
    const fl_font_t *font;
    double pos, step0;       /* sample position; step without pitch bend */
    uint32_t end, lstart, lend, mode;
    float gain, pan_l, pan_r;
    int stage;
    float env, t;            /* amplitude 0..1; time in the stage (s) */
    float delay, attack, hold, decay_rate, sus, release_rate;
} fl_voice_t;

typedef struct {
    int prog, bank, sfont, drum;
    const fl_font_t *font;
    const fl_preset_t *preset;
    uint8_t cc[128];
    int bend, bend_range;    /* 0..16383; semitones */
} fl_chan_t;

typedef struct fl_synth {
    qrx_mos_t *m;
    uint32_t handle, vhandles, settings;
    float rate, gain;
    fl_font_t *fonts[FL_FONTS];
    int nextfont;
    fl_chan_t ch[FL_CHANS];
    fl_voice_t v[FL_VOICES];
    unsigned age;
} fl_synth_t;

typedef struct {
    qrx_mos_t *m;
    uint32_t handle;
    double rate, gain;
    int polyphony;
} fl_settings_t;

#define FL_SYNTHS 8
static fl_synth_t *fl_synths[FL_SYNTHS];
static fl_settings_t *fl_sets[FL_SYNTHS];

static double fpr1(qrx_mos_t *m)
{
    double d;
    memcpy(&d, &m->ppc.cpu.fpr[1], sizeof(d));
    return d;
}

static fl_synth_t *syn(qrx_mos_t *m, uint32_t h)
{
    int i;
    for (i = 0; i < FL_SYNTHS; i++)
        if (fl_synths[i] && fl_synths[i]->m == m && fl_synths[i]->handle == h && h)
            return fl_synths[i];
    return NULL;
}

static fl_settings_t *sets(qrx_mos_t *m, uint32_t h)
{
    int i;
    for (i = 0; i < FL_SYNTHS; i++)
        if (fl_sets[i] && fl_sets[i]->m == m && fl_sets[i]->handle == h && h)
            return fl_sets[i];
    return NULL;
}

static void gstr(qrx_mos_t *m, uint32_t a, char *out, size_t size)
{
    size_t n;
    for (n = 0; a && n + 1 < size && qrx_mos_valid(m, a + (uint32_t)n, 1) && m->mem[a + n]; n++)
        out[n] = (char)m->mem[a + n];
    out[n] = 0;
}

static float tc_sec(int tc)
{
    if (tc <= -12000)
        return 0.0f;
    return (float)pow(2.0, tc / 1200.0);
}

static const fl_preset_t *find_preset(const fl_synth_t *s, int sfont, int bank, int prog,
                                      const fl_font_t **font)
{
    int i, k;
    for (i = 0; i < FL_FONTS; i++) {
        const fl_font_t *f = s->fonts[i];
        if (!f || (sfont > 0 && f->id != sfont))
            continue;
        for (k = 0; k < f->npresets; k++)
            if (f->presets[k].bank == bank && f->presets[k].preset == prog) {
                *font = f;
                return &f->presets[k];
            }
    }
    return NULL;
}

static void chan_preset(fl_synth_t *s, int c)
{
    fl_chan_t *ch = &s->ch[c];
    const fl_font_t *f = NULL;
    int bank = ch->drum ? 128 : ch->bank;
    ch->preset = find_preset(s, ch->sfont, bank, ch->prog, &f);
    if (!ch->preset)       /* GS fallbacks: the bank's first variation, then the standard kit */
        ch->preset = find_preset(s, ch->sfont, ch->drum ? 128 : 0, ch->drum ? 0 : ch->prog, &f);
    if (!ch->preset && ch->drum)
        ch->preset = find_preset(s, 0, 128, 0, &f);
    ch->font = f;
}

static void chan_reset(fl_synth_t *s, int c)
{
    fl_chan_t *ch = &s->ch[c];
    memset(ch->cc, 0, sizeof(ch->cc));
    ch->cc[7] = 100;
    ch->cc[10] = 64;
    ch->cc[11] = 127;
    ch->bend = 8192;
    ch->bend_range = 2;
    ch->prog = 0;
    ch->bank = 0;
    ch->sfont = 0;
    ch->drum = c == 9;
    chan_preset(s, c);
}

static float chan_gain(const fl_chan_t *ch)
{
    float v = ch->cc[7] / 127.0f, e = ch->cc[11] / 127.0f;
    return v * v * e * e;
}

static void voice_pan(fl_voice_t *v, const fl_chan_t *ch, int gpan)
{
    float p = (gpan + (ch->cc[10] - 64) * 500.0f / 64.0f) / 1000.0f + 0.5f;   /* 0 left .. 1 right */
    if (p < 0)
        p = 0;
    if (p > 1)
        p = 1;
    v->pan_l = (float)cos(p * M_PI / 2);
    v->pan_r = (float)sin(p * M_PI / 2);
}

static double bend_factor(const fl_chan_t *ch)
{
    return pow(2.0, (ch->bend - 8192) / 8192.0 * ch->bend_range / 12.0);
}

static void voice_release(fl_voice_t *v)
{
    if (v->on && v->stage < ENV_RELEASE) {
        v->stage = ENV_RELEASE;
        v->t = 0;
    }
}

static fl_voice_t *voice_alloc(fl_synth_t *s)
{
    int i, best = 0;
    unsigned oldest = ~0u;
    for (i = 0; i < FL_VOICES; i++)
        if (!s->v[i].on)
            return &s->v[i];
    for (i = 0; i < FL_VOICES; i++) {   /* steal the oldest released voice, else the oldest */
        unsigned a = s->v[i].age + (s->v[i].stage == ENV_RELEASE ? 0 : 0x40000000u);
        if (a < oldest) {
            oldest = a;
            best = i;
        }
    }
    return &s->v[best];
}

static void note_on(fl_synth_t *s, int c, int key, int vel)
{
    fl_chan_t *ch = &s->ch[c];
    const fl_font_t *f = ch->font;
    const fl_preset_t *p = ch->preset;
    int pz, iz;

    if (!f || !p)
        return;
    for (pz = p->global; pz < p->nzones; pz++) {
        const fl_zone_t *z = &f->pzones[p->zone0 + pz], *pg = p->global ? &f->pzones[p->zone0] : NULL;
        const fl_inst_t *in;
        int ii;
        if (key < z->klo || key > z->khi || vel < z->vlo || vel > z->vhi ||
            !(z->set & (1ull << G_INSTRUMENT)))
            continue;
        ii = z->g[G_INSTRUMENT];
        if (ii < 0 || ii >= f->ninsts)
            continue;
        in = &f->insts[ii];
        for (iz = in->global; iz < in->nzones; iz++) {
            const fl_zone_t *y = &f->izones[in->zone0 + iz], *ig = in->global ? &f->izones[in->zone0] : NULL;
            int g[G_N], k, si;
            const fl_sample_t *sm;
            fl_voice_t *v;
            double cents;
            if (key < y->klo || key > y->khi || vel < y->vlo || vel > y->vhi ||
                !(y->set & (1ull << G_SAMPLE)))
                continue;
            /* instrument: defaults, its global zone, the zone; the preset's zones add to it */
            for (k = 0; k < G_N; k++)
                g[k] = 0;
            g[G_DELAY] = g[G_ATTACK] = g[G_HOLD] = g[G_DECAY] = g[G_RELEASE] = -12000;
            g[G_SCALE] = 100;
            g[G_ROOT] = -1;
            for (k = 0; k < G_N; k++) {
                if (y->set & (1ull << k))
                    g[k] = y->g[k];
                else if (ig && (ig->set & (1ull << k)))
                    g[k] = ig->g[k];
            }
            for (k = 0; k < G_N; k++) {
                if (k == G_SAMPLE || k == G_INSTRUMENT || k == G_MODES || k == G_ROOT ||
                    k == G_EXCL || k == G_KEYNUM || k == G_VELOCITY || k == G_KEYRANGE || k == G_VELRANGE ||
                    k <= G_LEND || k == G_START_C || k == G_END_C || k == G_LSTART_C || k == G_LEND_C)
                    continue;
                if (z->set & (1ull << k))
                    g[k] += z->g[k];
                else if (pg && (pg->set & (1ull << k)))
                    g[k] += pg->g[k];
            }
            si = g[G_SAMPLE];
            if (si < 0 || si >= f->nsamples)
                continue;
            sm = &f->samples[si];
            if (g[G_EXCL])
                for (k = 0; k < FL_VOICES; k++)
                    if (s->v[k].on && s->v[k].chan == c && s->v[k].excl == g[G_EXCL])
                        s->v[k].on = 0;
            v = voice_alloc(s);
            memset(v, 0, sizeof(*v));
            v->font = f;
            v->chan = c;
            v->key = key;
            v->vel = vel;
            v->held = 1;
            v->excl = g[G_EXCL];
            v->id = s->age;
            v->age = s->age++;
            v->pos = (double)sm->start + g[G_START] + 32768.0 * g[G_START_C];
            v->end = (uint32_t)((int64_t)sm->end + g[G_END] + 32768 * g[G_END_C]);
            v->lstart = (uint32_t)((int64_t)sm->lstart + g[G_LSTART] + 32768 * g[G_LSTART_C]);
            v->lend = (uint32_t)((int64_t)sm->lend + g[G_LEND] + 32768 * g[G_LEND_C]);
            v->mode = (uint32_t)g[G_MODES] & 3u;
            if (v->end > f->nsmpl - 1)
                v->end = f->nsmpl - 1;
            if (v->lend > v->end || v->lstart >= v->lend)
                v->mode = 0;
            if (v->pos >= v->end)
                continue;
            cents = (key - (g[G_ROOT] >= 0 ? g[G_ROOT] : sm->pitch)) * (double)g[G_SCALE] +
                    g[G_COARSE] * 100.0 + g[G_FINE] + sm->corr;
            v->step0 = pow(2.0, cents / 1200.0) * (sm->rate ? sm->rate : 44100) / s->rate;
            {
                float att = g[G_ATTEN] < 0 ? 0 : g[G_ATTEN] * 0.4f;          /* EMU: 0.4 cB per unit */
                float vg = vel / 127.0f;
                v->gain = (float)pow(10.0, -att / 200.0) * vg * vg;
            }
            voice_pan(v, ch, g[G_PAN]);
            v->delay = tc_sec(g[G_DELAY]);
            v->attack = tc_sec(g[G_ATTACK]);
            v->hold = tc_sec(g[G_HOLD]);
            /* decay and release: the time for the whole 100 dB */
            v->decay_rate = 100.0f / (tc_sec(g[G_DECAY]) + 1e-4f);
            v->release_rate = 100.0f / (tc_sec(g[G_RELEASE] < -7200 ? -7200 : g[G_RELEASE]) + 1e-4f);
            v->sus = g[G_SUSTAIN] <= 0 ? 0.0f : g[G_SUSTAIN] >= 1000 ? 100.0f : g[G_SUSTAIN] / 10.0f;
            v->stage = ENV_DELAY;
            v->on = 1;
        }
    }
}

static void note_off(fl_synth_t *s, int c, int key)
{
    int i;
    for (i = 0; i < FL_VOICES; i++) {
        fl_voice_t *v = &s->v[i];
        if (v->on && v->chan == c && v->key == key && v->held) {
            v->held = 0;
            if (s->ch[c].cc[64] >= 64)
                v->sustained = 1;
            else
                voice_release(v);
        }
    }
}

static void all_off(fl_synth_t *s, int c, int sound)
{
    int i;
    for (i = 0; i < FL_VOICES; i++)
        if (s->v[i].on && (c < 0 || s->v[i].chan == c)) {
            if (sound)
                s->v[i].on = 0;
            else {
                s->v[i].held = s->v[i].sustained = 0;
                voice_release(&s->v[i]);
            }
        }
}

static void control(fl_synth_t *s, int c, int num, int val)
{
    fl_chan_t *ch = &s->ch[c];
    int i;
    ch->cc[num & 127] = (uint8_t)(val & 127);
    switch (num) {
    case 0:
        ch->bank = val;
        break;
    case 10:
        break;
    case 64:
        if (val < 64)
            for (i = 0; i < FL_VOICES; i++)
                if (s->v[i].on && s->v[i].chan == c && s->v[i].sustained) {
                    s->v[i].sustained = 0;
                    voice_release(&s->v[i]);
                }
        break;
    case 120:
        all_off(s, c, 1);
        break;
    case 121:
        ch->cc[7] = 100, ch->cc[10] = 64, ch->cc[11] = 127, ch->cc[64] = 0;
        ch->bend = 8192;
        break;
    case 123:
        all_off(s, c, 0);
        break;
    }
}

/* amplitude envelope over dt seconds; 0 when the voice ends */
static int env_step(fl_voice_t *v, float dt)
{
    float db;
    v->t += dt;
    switch (v->stage) {
    case ENV_DELAY:
        v->env = 0;
        if (v->t >= v->delay)
            v->stage = ENV_ATTACK, v->t = 0;
        break;
    case ENV_ATTACK:
        v->env = v->attack > 0 ? v->t / v->attack : 1.0f;
        if (v->env >= 1.0f)
            v->env = 1.0f, v->stage = ENV_HOLD, v->t = 0;
        break;
    case ENV_HOLD:
        v->env = 1.0f;
        if (v->t >= v->hold)
            v->stage = ENV_DECAY, v->t = 0;
        break;
    case ENV_DECAY:
        db = v->t * v->decay_rate;
        if (db >= v->sus)
            db = v->sus, v->stage = ENV_SUSTAIN;
        v->env = (float)pow(10.0, -db / 20.0);
        if (db >= 100.0f)
            return 0;
        break;
    case ENV_SUSTAIN:
        if (v->sus >= 100.0f)
            return 0;
        break;
    case ENV_RELEASE:
        v->env *= (float)pow(10.0, -v->release_rate * dt / 20.0);
        if (v->env < 0.00001f)
            return 0;
        break;
    default:
        return 0;
    }
    return 1;
}

/* mix n frames into l/r */
static void render(fl_synth_t *s, float *l, float *r, int n)
{
    int i, k;
    memset(l, 0, sizeof(float) * (size_t)n);
    memset(r, 0, sizeof(float) * (size_t)n);
    for (i = 0; i < FL_VOICES; i++) {
        fl_voice_t *v = &s->v[i];
        const fl_chan_t *ch = &s->ch[v->chan];
        const uint8_t *sm;
        double step;
        float e0, e1, g;
        if (!v->on)
            continue;
        sm = v->font->smpl;
        step = v->step0 * bend_factor(ch);
        e0 = v->env;
        if (!env_step(v, n / s->rate)) {
            v->on = 0;
            continue;
        }
        e1 = v->env;
        g = v->gain * chan_gain(ch);
        for (k = 0; k < n; k++) {
            uint32_t p = (uint32_t)v->pos;
            float fr = (float)(v->pos - p), a, b, x, e;
            if (p >= v->end) {
                v->on = 0;
                break;
            }
            a = (int16_t)le16(sm + p * 2);
            b = (int16_t)le16(sm + (p + 1) * 2);
            e = e0 + (e1 - e0) * k / n;
            x = (a + (b - a) * fr) * (1.0f / 32768.0f) * g * e;
            l[k] += x * v->pan_l;
            r[k] += x * v->pan_r;
            v->pos += step;
            if (v->mode == 1 || (v->mode == 3 && v->stage < ENV_RELEASE)) {
                while (v->pos >= v->lend)
                    v->pos -= v->lend - v->lstart;
            } else if (v->pos >= v->end) {
                v->on = 0;
                break;
            }
        }
    }
}

/* ------------------------------------------------------------ library functions */

static uint32_t fs_new_settings(qrx_mos_t *m)
{
    int i;
    for (i = 0; i < FL_SYNTHS && fl_sets[i]; i++)
        ;
    if (i == FL_SYNTHS || !(fl_sets[i] = calloc(1, sizeof(fl_settings_t))))
        return 0;
    fl_sets[i]->m = m;
    fl_sets[i]->rate = 44100;
    fl_sets[i]->gain = 0.2;
    fl_sets[i]->polyphony = FL_VOICES;
    if (!(fl_sets[i]->handle = qrx_mos_alloc(m, 32, 1u << 16))) {
        free(fl_sets[i]);
        fl_sets[i] = NULL;
        return 0;
    }
    return fl_sets[i]->handle;
}

static uint32_t fs_delete_settings(qrx_mos_t *m)
{
    int i;
    for (i = 0; i < FL_SYNTHS; i++)
        if (fl_sets[i] && fl_sets[i]->m == m && fl_sets[i]->handle == QRX_R(3)) {
            qrx_mos_dealloc(m, fl_sets[i]->handle);
            free(fl_sets[i]);
            fl_sets[i] = NULL;
        }
    return 0;
}

/* -114 fluid_settings_setnum(settings, name, double) */
static uint32_t fs_setnum(qrx_mos_t *m)
{
    fl_settings_t *t = sets(m, QRX_R(3));
    char name[64];
    double d = fpr1(m);
    if (!t)
        return FL_FAILED;
    gstr(m, QRX_R(4), name, sizeof(name));
    if (!strcmp(name, "synth.sample-rate") && d >= 8000 && d <= 192000)
        t->rate = d;
    else if (!strcmp(name, "synth.gain"))
        t->gain = d;
    return FL_OK;
}

/* -138 fluid_settings_setint(settings, name, int) */
static uint32_t fs_setint(qrx_mos_t *m)
{
    fl_settings_t *t = sets(m, QRX_R(3));
    char name[64];
    if (!t)
        return FL_FAILED;
    gstr(m, QRX_R(4), name, sizeof(name));
    if (!strcmp(name, "synth.polyphony"))
        t->polyphony = (int)QRX_R(5);
    return FL_OK;
}

/* -84 setstr and the others that only answer */
static uint32_t fs_ok(qrx_mos_t *m)
{
    (void)m;
    return FL_OK;
}

/* -186 new_fluid_synth(settings) */
static uint32_t fs_new_synth(qrx_mos_t *m)
{
    fl_settings_t *t = sets(m, QRX_R(3));
    fl_synth_t *s;
    int i, c;
    for (i = 0; i < FL_SYNTHS && fl_synths[i]; i++)
        ;
    if (i == FL_SYNTHS || !(s = calloc(1, sizeof(*s))))
        return 0;
    s->m = m;
    s->settings = QRX_R(3);
    s->rate = t ? (float)t->rate : 44100.0f;
    s->gain = t ? (float)t->gain : 0.2f;
    s->handle = qrx_mos_alloc(m, 64, 1u << 16);
    s->vhandles = qrx_mos_alloc(m, FL_VOICES * 4, 1u << 16);
    if (!s->handle || !s->vhandles) {
        if (s->handle)
            qrx_mos_dealloc(m, s->handle);
        free(s);
        return 0;
    }
    for (c = 0; c < FL_CHANS; c++)
        chan_reset(s, c);
    fl_synths[i] = s;
    return s->handle;
}

static uint32_t fs_delete_synth(qrx_mos_t *m)
{
    int i, k;
    for (i = 0; i < FL_SYNTHS; i++) {
        fl_synth_t *s = fl_synths[i];
        if (!s || s->m != m || s->handle != QRX_R(3))
            continue;
        for (k = 0; k < FL_FONTS; k++)
            font_free(s->fonts[k]);
        qrx_mos_dealloc(m, s->handle);
        qrx_mos_dealloc(m, s->vhandles);
        free(s);
        fl_synths[i] = NULL;
    }
    return 0;
}

#define SYN_CHAN(s, c)                                                         \
    fl_synth_t *s = syn(m, QRX_R(3));                                          \
    int c = (int)QRX_R(4);                                                     \
    if (!s || c < 0 || c >= FL_CHANS)                                          \
        return FL_FAILED

/* -210 noteon(synth, chan, key, vel) */
static uint32_t fs_noteon(qrx_mos_t *m)
{
    SYN_CHAN(s, c);
    if ((QRX_R(5) & 127) != QRX_R(5) || QRX_R(6) > 127)
        return FL_FAILED;
    if (QRX_R(6) == 0)
        note_off(s, c, (int)QRX_R(5));
    else
        note_on(s, c, (int)QRX_R(5), (int)QRX_R(6));
    return FL_OK;
}

/* -216 noteoff(synth, chan, key) */
static uint32_t fs_noteoff(qrx_mos_t *m)
{
    SYN_CHAN(s, c);
    note_off(s, c, (int)QRX_R(5));
    return FL_OK;
}

/* -222 cc(synth, chan, num, val) */
static uint32_t fs_cc(qrx_mos_t *m)
{
    SYN_CHAN(s, c);
    if (QRX_R(5) > 127 || QRX_R(6) > 127)
        return FL_FAILED;
    control(s, c, (int)QRX_R(5), (int)QRX_R(6));
    return FL_OK;
}

/* -228 get_cc(synth, chan, num, int *pval) */
static uint32_t fs_get_cc(qrx_mos_t *m)
{
    SYN_CHAN(s, c);
    if (QRX_R(5) > 127 || !qrx_mos_valid(m, QRX_R(6), 4))
        return FL_FAILED;
    qrx_mos_wr32(m, QRX_R(6), s->ch[c].cc[QRX_R(5)]);
    return FL_OK;
}

/* -240 pitch_bend(synth, chan, val) */
static uint32_t fs_bend(qrx_mos_t *m)
{
    SYN_CHAN(s, c);
    s->ch[c].bend = (int)(QRX_R(5) & 16383);
    return FL_OK;
}

/* -252 pitch_wheel_sens(synth, chan, semitones) */
static uint32_t fs_bend_range(qrx_mos_t *m)
{
    SYN_CHAN(s, c);
    s->ch[c].bend_range = (int)(QRX_R(5) & 127);
    return FL_OK;
}

/* -264 program_change(synth, chan, prog) */
static uint32_t fs_progchange(qrx_mos_t *m)
{
    SYN_CHAN(s, c);
    s->ch[c].prog = (int)(QRX_R(5) & 127);
    chan_preset(s, c);
    return FL_OK;
}

/* -282 bank_select(synth, chan, bank) */
static uint32_t fs_bank(qrx_mos_t *m)
{
    SYN_CHAN(s, c);
    s->ch[c].bank = (int)QRX_R(5);
    return FL_OK;
}

/* -288 sfont_select(synth, chan, sfont_id) */
static uint32_t fs_sfont_select(qrx_mos_t *m)
{
    SYN_CHAN(s, c);
    s->ch[c].sfont = (int)QRX_R(5);
    return FL_OK;
}

/* -294 program_select(synth, chan, sfont_id, bank, preset) */
static uint32_t fs_progselect(qrx_mos_t *m)
{
    const fl_font_t *f = NULL;
    SYN_CHAN(s, c);
    s->ch[c].sfont = (int)QRX_R(5);
    s->ch[c].bank = (int)QRX_R(6);
    s->ch[c].prog = (int)QRX_R(7);
    s->ch[c].preset = find_preset(s, (int)QRX_R(5), (int)QRX_R(6), (int)QRX_R(7), &f);
    s->ch[c].font = f;
    return s->ch[c].preset ? FL_OK : FL_FAILED;
}

/* -306 get_program(synth, chan, *sfont_id, *bank, *preset) */
static uint32_t fs_get_program(qrx_mos_t *m)
{
    SYN_CHAN(s, c);
    if (qrx_mos_valid(m, QRX_R(5), 4))
        qrx_mos_wr32(m, QRX_R(5), (uint32_t)(s->ch[c].font ? s->ch[c].font->id : 0));
    if (qrx_mos_valid(m, QRX_R(6), 4))
        qrx_mos_wr32(m, QRX_R(6), (uint32_t)s->ch[c].bank);
    if (qrx_mos_valid(m, QRX_R(7), 4))
        qrx_mos_wr32(m, QRX_R(7), (uint32_t)s->ch[c].prog);
    return FL_OK;
}

/* -324 system_reset(synth) */
static uint32_t fs_reset(qrx_mos_t *m)
{
    fl_synth_t *s = syn(m, QRX_R(3));
    int c;
    if (!s)
        return FL_FAILED;
    all_off(s, -1, 1);
    for (c = 0; c < FL_CHANS; c++)
        chan_reset(s, c);
    return FL_OK;
}

/* -330 all_notes_off(synth, chan), -336 all_sounds_off(synth, chan); chan -1: all */
static uint32_t fs_notes_off(qrx_mos_t *m)
{
    fl_synth_t *s = syn(m, QRX_R(3));
    if (!s)
        return FL_FAILED;
    all_off(s, (int)QRX_R(4), 0);
    return FL_OK;
}

static uint32_t fs_sounds_off(qrx_mos_t *m)
{
    fl_synth_t *s = syn(m, QRX_R(3));
    if (!s)
        return FL_FAILED;
    all_off(s, (int)QRX_R(4), 1);
    return FL_OK;
}

/* -378 get_voicelist(synth, voice **buf, bufsize, id) */
static uint32_t fs_voicelist(qrx_mos_t *m)
{
    fl_synth_t *s = syn(m, QRX_R(3));
    uint32_t buf = QRX_R(4), size = QRX_R(5), n = 0;
    int i;
    if (!s || !buf || !qrx_mos_valid(m, buf, size * 4))
        return 0;
    for (i = 0; i < FL_VOICES && n + 1 < size; i++)
        if (s->v[i].on && ((int32_t)QRX_R(6) < 0 || s->v[i].id == QRX_R(6)))
            qrx_mos_wr32(m, buf + 4 * n++, s->vhandles + (uint32_t)i * 4);
    if (n < size)
        qrx_mos_wr32(m, buf + 4 * n, 0);
    return 0;
}

/* -384 sfload(synth, filename, reset): the font's id */
static uint32_t fs_sfload(qrx_mos_t *m)
{
    fl_synth_t *s = syn(m, QRX_R(3));
    char name[512], host[1024];
    struct stat st;
    fl_font_t *f;
    int i, c;
    if (!s)
        return FL_FAILED;
    gstr(m, QRX_R(4), name, sizeof(name));
    for (i = 0; i < FL_FONTS && s->fonts[i]; i++)
        ;
    if (i == FL_FONTS || !qrx_mos_dos_host_path(m, name, host, sizeof(host)) || stat(host, &st) != 0 ||
        !(f = font_load(host))) {
        qrx_mos_log(m, "fluidsynth.library: cannot load the SoundFont \"%s\"", name);
        return FL_FAILED;
    }
    f->id = ++s->nextfont;
    /* the newest font comes first */
    memmove(&s->fonts[1], &s->fonts[0], sizeof(s->fonts[0]) * (size_t)i);
    s->fonts[0] = f;
    if (QRX_R(5))
        for (c = 0; c < FL_CHANS; c++)
            chan_preset(s, c);
    return (uint32_t)f->id;
}

/* -390 sfunload(synth, id, reset) */
static uint32_t fs_sfunload(qrx_mos_t *m)
{
    fl_synth_t *s = syn(m, QRX_R(3));
    int i, c;
    if (!s)
        return FL_FAILED;
    for (i = 0; i < FL_FONTS; i++)
        if (s->fonts[i] && s->fonts[i]->id == (int)QRX_R(4)) {
            for (c = 0; c < FL_VOICES; c++)
                if (s->v[c].font == s->fonts[i])
                    s->v[c].on = 0;
            font_free(s->fonts[i]);
            memmove(&s->fonts[i], &s->fonts[i + 1], sizeof(s->fonts[0]) * (size_t)(FL_FONTS - 1 - i));
            s->fonts[FL_FONTS - 1] = NULL;
            for (c = 0; c < FL_CHANS; c++)
                chan_preset(s, c);
            return FL_OK;
        }
    return FL_FAILED;
}

/* -762 get_active_voice_count(synth) */
static uint32_t fs_active(qrx_mos_t *m)
{
    fl_synth_t *s = syn(m, QRX_R(3));
    uint32_t n = 0;
    int i;
    if (!s)
        return 0;
    for (i = 0; i < FL_VOICES; i++)
        n += s->v[i].on != 0;
    return n;
}

/* -738 set_gain(synth, float) */
static uint32_t fs_set_gain(qrx_mos_t *m)
{
    fl_synth_t *s = syn(m, QRX_R(3));
    double g = fpr1(m);
    if (s && g >= 0 && g <= 10)
        s->gain = (float)g;
    return 0;
}

/* -882 set_channel_type(synth, chan, type): 1 drums */
static uint32_t fs_chantype(qrx_mos_t *m)
{
    SYN_CHAN(s, c);
    s->ch[c].drum = QRX_R(5) == 1;
    chan_preset(s, c);
    return FL_OK;
}

/* -840 write_s16(synth, len, lout, loff, lincr, rout, roff, rincr) and -858 write_float */
static uint32_t write_out(qrx_mos_t *m, int fl)
{
    fl_synth_t *s = syn(m, QRX_R(3));
    int len = (int)QRX_R(4), done = 0, k;
    uint32_t lout = QRX_R(5), loff = QRX_R(6), linc = QRX_R(7);
    uint32_t rout = QRX_R(8), roff = QRX_R(9), rinc = QRX_R(10);
    uint32_t bps = fl ? 4 : 2;
    float l[256], r[256];
    if (!s || len < 0 || !lout || !rout)
        return FL_FAILED;
    if (len && (!qrx_mos_valid(m, lout + (loff + (uint32_t)(len - 1) * linc) * bps, bps) ||
                !qrx_mos_valid(m, rout + (roff + (uint32_t)(len - 1) * rinc) * bps, bps) ||
                !qrx_mos_valid(m, lout + loff * bps, bps) || !qrx_mos_valid(m, rout + roff * bps, bps)))
        return FL_FAILED;
    while (done < len) {
        int n = len - done > 256 ? 256 : len - done;
        render(s, l, r, n);
        for (k = 0; k < n; k++) {
            float a = l[k] * s->gain, b = r[k] * s->gain;
            uint32_t pl = lout + (loff + (uint32_t)(done + k) * linc) * bps;
            uint32_t pr = rout + (roff + (uint32_t)(done + k) * rinc) * bps;
            if (fl) {
                uint32_t u;
                memcpy(&u, &a, 4);
                qrx_mos_wr32(m, pl, u);
                memcpy(&u, &b, 4);
                qrx_mos_wr32(m, pr, u);
            } else {
                int x = (int)(a * 32767.0f), y = (int)(b * 32767.0f);
                x = x < -32768 ? -32768 : x > 32767 ? 32767 : x;
                y = y < -32768 ? -32768 : y > 32767 ? 32767 : y;
                m->mem[pl] = (uint8_t)((unsigned)x >> 8);
                m->mem[pl + 1] = (uint8_t)x;
                m->mem[pr] = (uint8_t)((unsigned)y >> 8);
                m->mem[pr + 1] = (uint8_t)y;
            }
        }
        done += n;
    }
    return FL_OK;
}

static uint32_t fs_write_s16(qrx_mos_t *m) { return write_out(m, 0); }
static uint32_t fs_write_float(qrx_mos_t *m) { return write_out(m, 1); }

/* voices: handles are vhandles + 4 * index */
static fl_voice_t *voice(qrx_mos_t *m, uint32_t h)
{
    int i;
    for (i = 0; i < FL_SYNTHS; i++) {
        fl_synth_t *s = fl_synths[i];
        if (s && s->m == m && h >= s->vhandles && h < s->vhandles + FL_VOICES * 4)
            return &s->v[(h - s->vhandles) / 4];
    }
    return NULL;
}

static uint32_t fv_id(qrx_mos_t *m) { fl_voice_t *v = voice(m, QRX_R(3)); return v ? v->id : 0; }
static uint32_t fv_chan(qrx_mos_t *m) { fl_voice_t *v = voice(m, QRX_R(3)); return v ? (uint32_t)v->chan : 0; }
static uint32_t fv_key(qrx_mos_t *m) { fl_voice_t *v = voice(m, QRX_R(3)); return v ? (uint32_t)v->key : 0; }
static uint32_t fv_vel(qrx_mos_t *m) { fl_voice_t *v = voice(m, QRX_R(3)); return v ? (uint32_t)v->vel : 0; }
static uint32_t fv_playing(qrx_mos_t *m) { fl_voice_t *v = voice(m, QRX_R(3)); return v && v->on; }
static uint32_t fv_on(qrx_mos_t *m)
{
    fl_voice_t *v = voice(m, QRX_R(3));
    return v && v->on && v->stage < ENV_RELEASE && !v->sustained;
}
static uint32_t fv_sustained(qrx_mos_t *m) { fl_voice_t *v = voice(m, QRX_R(3)); return v && v->on && v->sustained; }

static const qrx_mos_func_t fl_funcs[] = {
    { -54, "new_fluid_settings", fs_new_settings, 1 },
    { -60, "delete_fluid_settings", fs_delete_settings, 1 },
    { -84, "fluid_settings_setstr", fs_ok, 1 },
    { -114, "fluid_settings_setnum", fs_setnum, 1 },
    { -138, "fluid_settings_setint", fs_setint, 1 },
    { -186, "new_fluid_synth", fs_new_synth, 1 },
    { -192, "delete_fluid_synth", fs_delete_synth, 1 },
    { -210, "fluid_synth_noteon", fs_noteon, 1 },
    { -216, "fluid_synth_noteoff", fs_noteoff, 1 },
    { -222, "fluid_synth_cc", fs_cc, 1 },
    { -228, "fluid_synth_get_cc", fs_get_cc, 1 },
    { -240, "fluid_synth_pitch_bend", fs_bend, 1 },
    { -252, "fluid_synth_pitch_wheel_sens", fs_bend_range, 1 },
    { -264, "fluid_synth_program_change", fs_progchange, 1 },
    { -282, "fluid_synth_bank_select", fs_bank, 1 },
    { -288, "fluid_synth_sfont_select", fs_sfont_select, 1 },
    { -294, "fluid_synth_program_select", fs_progselect, 1 },
    { -306, "fluid_synth_get_program", fs_get_program, 1 },
    { -324, "fluid_synth_system_reset", fs_reset, 1 },
    { -330, "fluid_synth_all_notes_off", fs_notes_off, 1 },
    { -336, "fluid_synth_all_sounds_off", fs_sounds_off, 1 },
    { -378, "fluid_synth_get_voicelist", fs_voicelist, 1 },
    { -384, "fluid_synth_sfload", fs_sfload, 1 },
    { -390, "fluid_synth_sfunload", fs_sfunload, 1 },
    /* reverb, chorus and the other effect and mode settings (-426 .. -660, as far as
     * Papio-Music calls them): accepted, no effect */
    { -510, "fluid_synth_set_reverb_on", fs_ok, 1 },
    { -516, "fluid_synth_set_reverb_group_roomsize", fs_ok, 1 },
    { -522, "fluid_synth_set_reverb_group_damp", fs_ok, 1 },
    { -528, "fluid_synth_set_reverb_group_width", fs_ok, 1 },
    { -534, "fluid_synth_set_reverb_group_level", fs_ok, 1 },
    { -426, "", fs_ok, 1 },
    { -456, "", fs_ok, 1 },
    { -570, "", fs_ok, 1 },
    { -648, "", fs_ok, 1 },
    { -654, "", fs_ok, 1 },
    { -660, "", fs_ok, 1 },
    { -738, "fluid_synth_set_gain", fs_set_gain, 1 },
    { -762, "fluid_synth_get_active_voice_count", fs_active, 1 },
    { -840, "fluid_synth_write_s16", fs_write_s16, 1 },
    { -858, "fluid_synth_write_float", fs_write_float, 1 },
    { -882, "fluid_synth_set_channel_type", fs_chantype, 1 },
    { -2232, "fluid_voice_get_id", fv_id, 1 },
    { -2238, "fluid_voice_get_channel", fv_chan, 1 },
    { -2244, "fluid_voice_get_key", fv_key, 1 },
    { -2250, "fluid_voice_get_actual_key", fv_key, 1 },
    { -2256, "fluid_voice_get_velocity", fv_vel, 1 },
    { -2262, "fluid_voice_get_actual_velocity", fv_vel, 1 },
    { -2268, "fluid_voice_is_playing", fv_playing, 1 },
    { -2274, "fluid_voice_is_on", fv_on, 1 },
    { -2280, "fluid_voice_is_sustained", fv_sustained, 1 },
    { -2400, "", 0, 0 },
};

const qrx_mos_libdef_t qrx_mos_fluidsynth_lib = {
    "fluidsynth.library", 2, 0, 256, fl_funcs, sizeof(fl_funcs) / sizeof(fl_funcs[0])
};
