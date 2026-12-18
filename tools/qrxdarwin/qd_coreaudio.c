/* qd_coreaudio.c - QRXDarwin: CoreAudio's output side on the host mixer (qd_sound.c).
 *
 * One output device (id 42, one stereo output stream 43, 44.1 kHz) behind the HAL property calls
 * (AudioObjectGetPropertyData and the older AudioHardware/AudioDevice/AudioStream calls), and the
 * output audio units ('auou' 'def ', 'sys ', 'ahal') as AudioComponents - also through the Component
 * Manager calls. A started output unit is pulled by an IO thread of the program, as on the Mac: its
 * render callback fills an AudioBufferList in the stream format the program set (linear PCM: float32
 * or integer, interleaved or not), which goes to the mixer's ring at 44.1 kHz stereo.
 * Not here: AudioConverter, AudioCodec, ExtAudioFile, AUGraph, input. QRX_DARWIN_TRACE_SOUND traces.
 */
#include "qd.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))

#define FOURCC(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))
#define DEV_ID 42u
#define STREAM_ID 43u
#define ERR_UNKNOWN_PROP 0x77686F3Fu        /* 'who?' kAudioHardwareUnknownPropertyError */
#define ERR_BAD_OBJECT 0x216F626Au          /* '!obj' */
#define ERR_AU_INVALID_PROP ((uint32_t)-10879)
#define ERR_AU_INVALID_UNIT ((uint32_t)-10868)   /* kAudioUnitErr_FormatNotSupported, for bad formats */
#define RATE 44100.0
#define MAX_FRAMES 4096
#define LEAD_FRAMES 4096                    /* what the IO thread keeps queued ahead (~93 ms) */

static int trace(void) { static int t = -1; if (t < 0) t = getenv("QRX_DARWIN_TRACE_SOUND") != NULL; return t; }

/* ---- components ---- */
typedef struct { uint32_t type, sub, manu; } comp_t;
static const comp_t comps[] = {
    { FOURCC('a', 'u', 'o', 'u'), FOURCC('d', 'e', 'f', ' '), FOURCC('a', 'p', 'p', 'l') },
    { FOURCC('a', 'u', 'o', 'u'), FOURCC('s', 'y', 's', ' '), FOURCC('a', 'p', 'p', 'l') },
    { FOURCC('a', 'u', 'o', 'u'), FOURCC('a', 'h', 'a', 'l'), FOURCC('a', 'p', 'p', 'l') },
};
#define NCOMPS (int)(sizeof comps / sizeof comps[0])
#define COMP_BASE 0x41430000u               /* component handles */
#define UNIT_BASE 0x41550000u               /* instance handles */

static int comp_index(uint32_t c) { int i = (int)(c - COMP_BASE) - 1; return i >= 0 && i < NCOMPS ? i : -1; }

/* AudioComponentFindNext(inComponent, const AudioComponentDescription *): type, subType, manufacturer
   (0 matches anything), flags, mask; the same for FindNextComponent */
static uint32_t find_next(qd_t *q, uint32_t after, uint32_t desc)
{
    uint32_t t = desc ? qd_r32(q, desc) : 0, s = desc ? qd_r32(q, desc + 4) : 0, m = desc ? qd_r32(q, desc + 8) : 0;
    int i = after ? comp_index(after) + 1 : 0;
    if (after && i == 0) return 0;
    for (; i < NCOMPS; i++)
        if ((!t || t == comps[i].type) && (!s || s == comps[i].sub) && (!m || m == comps[i].manu)) break;
    if (trace()) fprintf(stderr, "qrx-darwin: audio component %.4s %.4s %.4s -> %s\n", (char *)&(uint32_t){ __builtin_bswap32(t) },
                         (char *)&(uint32_t){ __builtin_bswap32(s) }, (char *)&(uint32_t){ __builtin_bswap32(m) }, i < NCOMPS ? "found" : "none");
    return i < NCOMPS ? COMP_BASE + 1 + (uint32_t)i : 0;
}
static void f_AudioComponentFindNext(qd_t *q) { RET(find_next(q, A(0), A(1))); }
static void f_FindNextComponent(qd_t *q) { RET(find_next(q, A(0), A(1))); }
static void f_AudioComponentGetVersion(qd_t *q) { if (A(1)) qd_w32(q, A(1), 0x00010000); RET(comp_index(A(0)) >= 0 ? 0 : -50); }
static void f_CallComponentVersion(qd_t *q) { RET(0x00010000); }
static void f_AudioComponentCopyName(qd_t *q) { if (A(1)) qd_w32(q, A(1), qd_cf_string(q, "Apple: Default Output")); RET(0); }

/* ---- output units ---- */
typedef struct {
    double rate;
    uint32_t id, flags, bytes_packet, frames_packet, bytes_frame, channels, bits;
} asbd_t;
typedef struct {
    int used, initialized, running;
    uint32_t comp, render_proc, render_ref;
    asbd_t fmt;
    float volume;
    uint32_t abl, data;                     /* guest AudioBufferList and sample memory */
    uint32_t ts, flags_p;                   /* guest AudioTimeStamp, action flags */
    double sample_time;
} unit_t;
#define MAX_UNITS 16
static unit_t units[MAX_UNITS];
static uint32_t io_thread;

static unit_t *unit_of(uint32_t u) { int i = (int)(u - UNIT_BASE) - 1; return i >= 0 && i < MAX_UNITS && units[i].used ? &units[i] : NULL; }

static void asbd_default(asbd_t *f)
{
    /* canonical: native-endian float32, packed, non-interleaved stereo */
    f->rate = RATE; f->id = FOURCC('l', 'p', 'c', 'm'); f->flags = 0x1 | 0x2 | 0x8 | 0x20;
    f->bytes_packet = 4; f->frames_packet = 1; f->bytes_frame = 4; f->channels = 2; f->bits = 32;
}
static void put_f64(qd_t *q, uint32_t a, double d) { uint64_t v; memcpy(&v, &d, 8); qd_w32(q, a, (uint32_t)(v >> 32)); qd_w32(q, a + 4, (uint32_t)v); }
static double get_f64(qd_t *q, uint32_t a) { uint64_t v = (uint64_t)qd_r32(q, a) << 32 | qd_r32(q, a + 4); double d; memcpy(&d, &v, 8); return d; }
static void asbd_put(qd_t *q, uint32_t a, const asbd_t *f)
{
    put_f64(q, a, f->rate);
    qd_w32(q, a + 8, f->id); qd_w32(q, a + 12, f->flags); qd_w32(q, a + 16, f->bytes_packet); qd_w32(q, a + 20, f->frames_packet);
    qd_w32(q, a + 24, f->bytes_frame); qd_w32(q, a + 28, f->channels); qd_w32(q, a + 32, f->bits); qd_w32(q, a + 36, 0);
}
static void asbd_get(qd_t *q, uint32_t a, asbd_t *f)
{
    f->rate = get_f64(q, a);
    f->id = qd_r32(q, a + 8); f->flags = qd_r32(q, a + 12); f->bytes_packet = qd_r32(q, a + 16); f->frames_packet = qd_r32(q, a + 20);
    f->bytes_frame = qd_r32(q, a + 24); f->channels = qd_r32(q, a + 28); f->bits = qd_r32(q, a + 32);
}

static uint32_t unit_new(qd_t *q, uint32_t comp)
{
    for (int i = 0; i < MAX_UNITS; i++)
        if (!units[i].used) {
            unit_t *u = &units[i];
            memset(u, 0, sizeof *u);
            u->used = 1;
            u->comp = comp;
            u->volume = 1;
            asbd_default(&u->fmt);
            if (!u->abl) {
                u->abl = qd_malloc(q, 4 + 12 * 8);
                u->data = qd_malloc(q, MAX_FRAMES * 8 * 4);
                u->ts = qd_malloc(q, 64);
                u->flags_p = qd_malloc(q, 4);
            }
            return UNIT_BASE + 1 + (uint32_t)i;
        }
    return 0;
}
/* AudioComponentInstanceNew(comp, AudioComponentInstance *), OpenAComponent(comp, ComponentInstance *) */
static void f_AudioComponentInstanceNew(qd_t *q)
{
    if (comp_index(A(0)) < 0 || !A(1)) { RET(-50); return; }
    uint32_t u = unit_new(q, A(0));
    qd_w32(q, A(1), u);
    RET(u ? 0 : -108);
}
static void f_OpenAComponent(qd_t *q) { f_AudioComponentInstanceNew(q); }
static void f_AudioComponentInstanceDispose(qd_t *q)
{
    unit_t *u = unit_of(A(0));
    if (u) { u->used = 0; u->running = 0; }   /* guest memory is not given back: few units are ever made */
    RET(0);
}
static void f_CloseComponent(qd_t *q) { f_AudioComponentInstanceDispose(q); }
/* OpenDefaultComponent(type, subType) -> instance; OpenADefaultComponent(type, subType, ComponentInstance *) */
static uint32_t open_default(qd_t *q, uint32_t type, uint32_t sub)
{
    uint32_t d = qd_malloc(q, 20);
    qd_w32(q, d, type); qd_w32(q, d + 4, sub); qd_w32(q, d + 8, 0); qd_w32(q, d + 12, 0); qd_w32(q, d + 16, 0);
    uint32_t c = find_next(q, 0, d);
    qd_free(q, d);
    return c ? unit_new(q, c) : 0;
}
static void f_OpenDefaultComponent(qd_t *q) { RET(open_default(q, A(0), A(1))); }
static void f_OpenADefaultComponent(qd_t *q) { uint32_t u = open_default(q, A(0), A(1)); if (A(2)) qd_w32(q, A(2), u); RET(u ? 0 : -2005); }

typedef struct { uint8_t b[256]; uint32_t n; } val_t;
static uint32_t hal_prop(qd_t *q, uint32_t obj, uint32_t sel, uint32_t scope, val_t *v);

/* AudioUnitGetProperty(unit, id, scope, element, void *out, UInt32 *ioSize); the output unit answers the device's
   properties too (an AUHAL passes them on) */
static void f_AudioUnitGetProperty(qd_t *q)
{
    unit_t *u = unit_of(A(0));
    uint32_t id = A(1), out = A(4), szp = A(5), have = szp ? qd_r32(q, szp) : 0, n = 0;
    if (!u) { RET(ERR_AU_INVALID_UNIT); return; }
    switch (id) {
    case 8:                                 /* StreamFormat */
        if (out && have >= 40) asbd_put(q, out, &u->fmt);
        n = 40;
        break;
    case 2:                                 /* SampleRate */
        if (out && have >= 8) put_f64(q, out, RATE);
        n = 8;
        break;
    case 12: case 13:                       /* Latency, TailTime */
        if (out && have >= 8) put_f64(q, out, 0);
        n = 8;
        break;
    case 14:                                /* MaximumFramesPerSlice */
        if (out && have >= 4) qd_w32(q, out, MAX_FRAMES);
        n = 4;
        break;
    case 11:                                /* ElementCount */
        if (out && have >= 4) qd_w32(q, out, 1);
        n = 4;
        break;
    case 2000:                              /* CurrentDevice */
        if (out && have >= 4) qd_w32(q, out, DEV_ID);
        n = 4;
        break;
    case 2001: case 2003:                   /* IsRunning, EnableIO */
        if (out && have >= 4) qd_w32(q, out, id == 2001 ? (uint32_t)u->running : 1);
        n = 4;
        break;
    case 23:                                /* SetRenderCallback */
        if (out && have >= 8) { qd_w32(q, out, u->render_proc); qd_w32(q, out + 4, u->render_ref); }
        n = 8;
        break;
    default: {
        val_t v;
        if (id > 0xFFFF && !hal_prop(q, DEV_ID, id, FOURCC('o', 'u', 't', 'p'), &v)) {
            n = have < v.n ? have : v.n;
            if (out && n) memcpy(qd_ptr(q, out), v.b, n);
            break;
        }
        if (trace()) fprintf(stderr, "qrx-darwin: AudioUnitGetProperty %u (unknown)\n", id);
        RET(ERR_AU_INVALID_PROP);
        return;
    }
    }
    if (szp) qd_w32(q, szp, n);
    RET(0);
}
/* AudioUnitGetPropertyInfo(unit, id, scope, element, UInt32 *size, Boolean *writable) */
static void f_AudioUnitGetPropertyInfo(qd_t *q)
{
    uint32_t id = A(1), n = id == 8 ? 40 : id == 2 || id == 12 || id == 13 ? 8 : id == 23 ? 8 : 4;
    if (!unit_of(A(0))) { RET(ERR_AU_INVALID_UNIT); return; }
    val_t v;
    if (id > 0xFFFF && !hal_prop(q, DEV_ID, id, FOURCC('o', 'u', 't', 'p'), &v)) n = v.n;
    if (A(4)) qd_w32(q, A(4), n);
    if (A(5)) *qd_ptr(q, A(5)) = 1;
    RET(0);
}
/* AudioUnitSetProperty(unit, id, scope, element, const void *in, UInt32 size) */
static void f_AudioUnitSetProperty(qd_t *q)
{
    unit_t *u = unit_of(A(0));
    uint32_t id = A(1), in = A(4), sz = A(5);
    if (!u) { RET(ERR_AU_INVALID_UNIT); return; }
    if (id == 8 && in && sz >= 40) {
        asbd_t f;
        asbd_get(q, in, &f);
        if (trace()) fprintf(stderr, "qrx-darwin: output unit format %.0f Hz %.4s flags %x %u ch %u bits %u bytes/frame\n", f.rate,
                             (char *)&(uint32_t){ __builtin_bswap32(f.id) }, f.flags, f.channels, f.bits, f.bytes_frame);
        if (f.id != FOURCC('l', 'p', 'c', 'm') || !f.channels || f.channels > 8 || (f.bits != 8 && f.bits != 16 && f.bits != 24 && f.bits != 32 && f.bits != 64)) {
            RET((uint32_t)-10868);
            return;
        }
        u->fmt = f;
    } else if (id == 23 && in && sz >= 8) {
        u->render_proc = qd_r32(q, in);
        u->render_ref = qd_r32(q, in + 4);
        if (trace()) fprintf(stderr, "qrx-darwin: output unit render callback %x (%x)\n", u->render_proc, u->render_ref);
    } else if (trace())
        fprintf(stderr, "qrx-darwin: AudioUnitSetProperty %u (ignored)\n", id);
    RET(0);
}
static void f_AudioUnitInitialize(qd_t *q) { unit_t *u = unit_of(A(0)); if (u) u->initialized = 1; RET(u ? 0 : ERR_AU_INVALID_UNIT); }
static void f_AudioUnitUninitialize(qd_t *q) { unit_t *u = unit_of(A(0)); if (u) { u->initialized = 0; u->running = 0; } RET(0); }
static void f_AudioUnitReset(qd_t *q) { RET(0); }
static void f_AudioUnitAddPropertyListener(qd_t *q) { RET(0); }
static void f_AudioUnitRemovePropertyListenerWithUserData(qd_t *q) { RET(0); }
static void f_AudioUnitRemovePropertyListener(qd_t *q) { RET(0); }
/* AudioUnitSetParameter(unit, id, scope, element, Float32 value, UInt32 offset): the volume (kHALOutputParam_Volume 14) */
static void f_AudioUnitSetParameter(qd_t *q)
{
    unit_t *u = unit_of(A(0));
    if (u && A(1) == 14) { double v = qd_farg(q, 0); u->volume = (float)(v < 0 ? 0 : v > 1 ? 1 : v); }
    RET(0);
}
static void f_AudioUnitGetParameter(qd_t *q)
{
    unit_t *u = unit_of(A(0));
    if (A(4)) { float v = u && A(1) == 14 ? u->volume : 0; uint32_t w; memcpy(&w, &v, 4); qd_w32(q, A(4), w); }
    RET(0);
}

/* one render call: the program's callback fills up to MAX_FRAMES frames, converted to 16-bit stereo */
static int render(qd_t *q, unit_t *u, int frames, int16_t *out)
{
    const asbd_t *f = &u->fmt;
    int inter = !(f->flags & 0x20), nbuf = inter ? 1 : (int)f->channels, ch = (int)f->channels;
    uint32_t bps = f->bits / 8, frame_bytes = inter ? bps * (uint32_t)ch : bps;
    if (!bps || (uint32_t)frames * frame_bytes > MAX_FRAMES * 8u) return 0;
    qd_w32(q, u->abl, (uint32_t)nbuf);
    for (int b = 0; b < nbuf; b++) {
        uint32_t a = u->abl + 4 + 12 * (uint32_t)b;
        qd_w32(q, a, inter ? (uint32_t)ch : 1);
        qd_w32(q, a + 4, (uint32_t)frames * frame_bytes);
        qd_w32(q, a + 8, u->data + (uint32_t)b * (MAX_FRAMES * 8u * 4 / 8));
    }
    memset(qd_ptr(q, u->ts), 0, 64);
    put_f64(q, u->ts, u->sample_time);
    put_f64(q, u->ts + 16, 1.0);
    qd_w32(q, u->ts + 56, 1 | 4);           /* SampleTimeValid | RateScalarValid */
    qd_w32(q, u->flags_p, 0);
    uint32_t args[6] = { u->render_ref, u->flags_p, u->ts, 0, (uint32_t)frames, u->abl };
    uint32_t err = qd_call(q, u->render_proc, 6, args);
    u->sample_time += frames;
    int silent = err || (qd_r32(q, u->flags_p) & 0x10);
    if (silent) { memset(out, 0, (size_t)frames * 4); return frames; }
    int isfloat = f->flags & 1;
    for (int i = 0; i < frames; i++) {
        double s[2] = { 0, 0 };
        for (int c = 0; c < ch && c < 8; c++) {
            int b = inter ? 0 : c;
            uint32_t a = u->abl + 4 + 12 * (uint32_t)b, data = qd_r32(q, a + 8);
            uint32_t p = data + (inter ? (uint32_t)i * frame_bytes + (uint32_t)c * bps : (uint32_t)i * bps);
            double v;
            if (isfloat) {
                if (bps == 4) { uint32_t w = qd_r32(q, p); float fl; memcpy(&fl, &w, 4); v = fl; }
                else v = get_f64(q, p);
            } else if (bps == 2) v = (int16_t)qd_r16(q, p) / 32768.0;
            else if (bps == 4) v = (int32_t)qd_r32(q, p) / 2147483648.0;
            else if (bps == 3) v = ((int32_t)(qd_r16(q, p) << 16 | *qd_ptr(q, p + 2) << 8) >> 8) / 8388608.0;
            else v = (*qd_ptr(q, p) - 128) / 128.0;
            if (ch == 1) s[0] = s[1] = v;
            else if (c < 2) s[c] = v;
        }
        for (int c = 0; c < 2; c++) {
            double v = s[c] * u->volume * 32767.0;
            out[2 * i + c] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
        }
    }
    return frames;
}

/* the IO thread: keeps LEAD_FRAMES queued in the mixer's ring for every running unit with a render callback
   (several units add up in the ring) */
static void io_entry(qd_t *q)
{
    static int16_t buf[512 * 2];
    for (;;) {
        int any = 0;
        int room = qd_sound_ring_room();
        int queued = room < 0 ? LEAD_FRAMES : 16384 - room;
        for (int i = 0; i < MAX_UNITS; i++) {
            unit_t *u = &units[i];
            if (!u->used || !u->running || !u->render_proc) continue;
            any = 1;
            if (room < 0) { u->sample_time += 512; continue; }   /* no audio device: time passes */
        }
        if (any && room >= 0 && queued < LEAD_FRAMES) {
            int n = 512;
            int first = 1;
            for (int i = 0; i < MAX_UNITS; i++) {
                unit_t *u = &units[i];
                if (!u->used || !u->running || !u->render_proc) continue;
                if (first) { render(q, u, n, buf); first = 0; }
                else {
                    static int16_t b2[512 * 2];
                    render(q, u, n, b2);
                    for (int k = 0; k < 2 * n; k++) { int v = buf[k] + b2[k]; buf[k] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); }
                }
            }
            qd_sound_ring_write(buf, n);
            continue;                       /* fill up to the lead without sleeping */
        }
        qd_yield(q, any ? 0.01 : 0.05);
    }
}
static void f_AudioOutputUnitStart(qd_t *q)
{
    unit_t *u = unit_of(A(0));
    if (!u) { RET(ERR_AU_INVALID_UNIT); return; }
    u->running = 1;
    if (trace()) fprintf(stderr, "qrx-darwin: output unit %x started\n", A(0));
    if (!io_thread) {
        uint32_t entry = qd_stub_for(q, "CoreAudio IO thread", io_entry);
        io_thread = qd_thread_create(q, entry, 0);
    }
    RET(0);
}
static void f_AudioOutputUnitStop(qd_t *q) { unit_t *u = unit_of(A(0)); if (u) u->running = 0; RET(0); }

/* ---- the HAL: system object 1, device 42, stream 43 ---- */
static void v32(val_t *v, uint32_t x) { if (v->n + 4 <= sizeof v->b) { v->b[v->n] = (uint8_t)(x >> 24); v->b[v->n + 1] = (uint8_t)(x >> 16); v->b[v->n + 2] = (uint8_t)(x >> 8); v->b[v->n + 3] = (uint8_t)x; v->n += 4; } }
static void v64f(val_t *v, double d) { uint64_t x; memcpy(&x, &d, 8); v32(v, (uint32_t)(x >> 32)); v32(v, (uint32_t)x); }
static void vstr(val_t *v, const char *s) { size_t n = strlen(s) + 1; if (v->n + n <= sizeof v->b) { memcpy(v->b + v->n, s, n); v->n += (uint32_t)n; } }
static void vasbd(val_t *v)
{
    asbd_t f;
    asbd_default(&f);
    f.flags = 0x1 | 0x2 | 0x8;               /* the device's own format: interleaved float32 */
    f.bytes_packet = f.bytes_frame = 8;
    v64f(v, f.rate); v32(v, f.id); v32(v, f.flags); v32(v, f.bytes_packet); v32(v, f.frames_packet);
    v32(v, f.bytes_frame); v32(v, f.channels); v32(v, f.bits); v32(v, 0);
}

/* a property's value into v; scope 'inpt' asks for the input side, which the device does not have */
static uint32_t hal_prop(qd_t *q, uint32_t obj, uint32_t sel, uint32_t scope, val_t *v)
{
    int input = scope == FOURCC('i', 'n', 'p', 't');
    v->n = 0;
    if (sel == FOURCC('c', 'l', 'a', 's')) { v32(v, obj == 1 ? FOURCC('a', 's', 'y', 's') : obj == DEV_ID ? FOURCC('a', 'd', 'e', 'v') : FOURCC('a', 's', 't', 'r')); return 0; }
    if (sel == FOURCC('o', 'w', 'n', 'r')) { v32(v, obj == STREAM_ID ? DEV_ID : obj == DEV_ID ? 1 : 0); return 0; }
    if (obj == 1) {
        switch (sel) {
        case FOURCC('d', 'O', 'u', 't'): case FOURCC('s', 'O', 'u', 't'): v32(v, DEV_ID); return 0;
        case FOURCC('d', 'I', 'n', ' '): v32(v, 0); return 0;
        case FOURCC('d', 'e', 'v', '#'): v32(v, DEV_ID); return 0;
        case FOURCC('o', 'w', 'n', 'd'): v32(v, DEV_ID); return 0;
        case FOURCC('h', 'o', 'g', 'r'): case FOURCC('m', 'i', 'x', 'd'): v32(v, 0); return 0;
        case FOURCC('s', 'l', 'e', 'p'): case FOURCC('u', 'n', 'l', 'd'): v32(v, 0); return 0;
        case FOURCC('r', 'u', 'n', 'l'): v32(v, 0); return 0;   /* RunLoop: none */
        }
        return ERR_UNKNOWN_PROP;
    }
    if (obj == DEV_ID) {
        switch (sel) {
        case FOURCC('n', 'a', 'm', 'e'): vstr(v, "QRX Audio"); return 0;
        case FOURCC('m', 'a', 'k', 'r'): vstr(v, "QRX"); return 0;
        case FOURCC('l', 'n', 'a', 'm'): { uint32_t s = qd_cf_string(q, "QRX Audio"); v32(v, s); return 0; }
        case FOURCC('l', 'm', 'a', 'k'): { uint32_t s = qd_cf_string(q, "QRX"); v32(v, s); return 0; }
        case FOURCC('u', 'i', 'd', ' '): { uint32_t s = qd_cf_string(q, "QRXAudioOutput"); v32(v, s); return 0; }
        case FOURCC('m', 'u', 'i', 'd'): { uint32_t s = qd_cf_string(q, "QRXAudioModel"); v32(v, s); return 0; }
        case FOURCC('n', 's', 'r', 't'): v64f(v, RATE); return 0;
        case FOURCC('n', 's', 'r', '#'): v64f(v, RATE); v64f(v, RATE); return 0;
        case FOURCC('f', 's', 'i', 'z'): v32(v, 512); return 0;
        case FOURCC('f', 's', 'z', '#'): v64f(v, 64); v64f(v, MAX_FRAMES); return 0;
        case FOURCC('s', 't', 'm', '#'): if (!input) v32(v, STREAM_ID); return 0;
        case FOURCC('s', 'l', 't', 'c'): case FOURCC('s', 'a', 'f', 't'): case FOURCC('l', 't', 'n', 'c'): v32(v, input ? 0 : 512); return 0;
        case FOURCC('s', 'c', 'f', 'g'):     /* StreamConfiguration: an AudioBufferList */
            if (input) v32(v, 0);
            else { v32(v, 1); v32(v, 2); v32(v, 0); v32(v, 0); }
            return 0;
        case FOURCC('l', 'i', 'v', 'n'): v32(v, 1); return 0;
        case FOURCC('g', 'o', 'i', 'n'): case FOURCC('g', 'o', 'n', 'e'): {
            int run = 0;
            for (int i = 0; i < MAX_UNITS; i++) if (units[i].used && units[i].running) run = 1;
            v32(v, (uint32_t)run);
            return 0;
        }
        case FOURCC('t', 'r', 'a', 'n'): v32(v, FOURCC('b', 'l', 't', 'n')); return 0;
        case FOURCC('h', 'o', 'g', ' '): v32(v, 0xFFFFFFFFu); return 0;
        case FOURCC('d', 'c', 'h', '2'): v32(v, 1); v32(v, 2); return 0;
        case FOURCC('v', 'm', 'v', 'c'): case FOURCC('v', 'o', 'l', 'm'): { float f = 1; uint32_t w; memcpy(&w, &f, 4); v32(v, w); return 0; }
        case FOURCC('m', 'u', 't', 'e'): v32(v, 0); return 0;
        case FOURCC('d', 'f', 'l', 't'): case FOURCC('s', 'f', 'l', 't'): v32(v, input ? 0 : 1); return 0;   /* can be default */
        case FOURCC('c', 'l', 'k', 'd'): v32(v, 0); return 0;
        case FOURCC('s', 'f', 'm', 't'): case FOURCC('p', 'f', 't', ' '): if (input) return ERR_UNKNOWN_PROP; vasbd(v); return 0;
        case FOURCC('i', 's', 'f', 'm'): case FOURCC('h', 'g', 'f', 'm'): v32(v, 0); return 0;
        case FOURCC('r', 'e', 'l', 'p'): case FOURCC('a', 'k', 'n', 'd'): v32(v, 0); return 0;
        case FOURCC('p', 'l', 'u', 'g'): v32(v, 0); return 0;
        }
        return ERR_UNKNOWN_PROP;
    }
    if (obj == STREAM_ID) {
        switch (sel) {
        case FOURCC('s', 'd', 'i', 'r'): v32(v, 0); return 0;      /* output */
        case FOURCC('s', 't', 'r', 'm'): case FOURCC('s', 'f', 'm', 't'): case FOURCC('p', 'f', 't', ' '): vasbd(v); return 0;
        case FOURCC('s', 'c', 'h', 'n'): v32(v, 1); return 0;      /* StartingChannel */
        case FOURCC('t', 'e', 'r', 'm'): v32(v, FOURCC('s', 'p', 'k', 'r')); return 0;
        case FOURCC('l', 't', 'n', 'c'): v32(v, 0); return 0;
        case FOURCC('s', 'f', 'm', 'a'): case FOURCC('p', 'f', 't', 'a'): vasbd(v); v64f(v, RATE); v64f(v, RATE); return 0;
        case FOURCC('s', 'f', 't', '#'): case FOURCC('p', 'f', 't', '#'): vasbd(v); return 0;
        }
        return ERR_UNKNOWN_PROP;
    }
    return ERR_BAD_OBJECT;
}
static uint32_t hal_get(qd_t *q, uint32_t obj, uint32_t sel, uint32_t scope, uint32_t szp, uint32_t out)
{
    val_t v;
    uint32_t e = hal_prop(q, obj, sel, scope, &v);
    if (trace()) fprintf(stderr, "qrx-darwin: audio property %u %.4s %.4s -> %s (%u bytes)\n", obj, (char *)&(uint32_t){ __builtin_bswap32(sel) },
                         (char *)&(uint32_t){ __builtin_bswap32(scope) }, e ? "error" : "ok", v.n);
    if (e) return e;
    uint32_t have = szp ? qd_r32(q, szp) : v.n, n = have < v.n ? have : v.n;
    if (out && n) memcpy(qd_ptr(q, out), v.b, n);
    if (szp) qd_w32(q, szp, n);
    return 0;
}
static uint32_t hal_size(qd_t *q, uint32_t obj, uint32_t sel, uint32_t scope, uint32_t szp, uint32_t wrp)
{
    val_t v;
    uint32_t e = hal_prop(q, obj, sel, scope, &v);
    if (e) return e;
    if (szp) qd_w32(q, szp, v.n);
    if (wrp) *qd_ptr(q, wrp) = 0;
    return 0;
}
/* AudioObjectGetPropertyData(obj, const AudioObjectPropertyAddress * {selector, scope, element}, qualSize, qual, UInt32 *ioSize, void *out) */
static void f_AudioObjectGetPropertyData(qd_t *q) { uint32_t a = A(1); RET(a ? hal_get(q, A(0), qd_r32(q, a), qd_r32(q, a + 4), A(4), A(5)) : -50); }
static void f_AudioObjectGetPropertyDataSize(qd_t *q) { uint32_t a = A(1); RET(a ? hal_size(q, A(0), qd_r32(q, a), qd_r32(q, a + 4), A(4), 0) : -50); }
static void f_AudioObjectHasProperty(qd_t *q) { uint32_t a = A(1); val_t v; RET(a && !hal_prop(q, A(0), qd_r32(q, a), qd_r32(q, a + 4), &v)); }
static void f_AudioObjectIsPropertySettable(qd_t *q) { if (A(2)) *qd_ptr(q, A(2)) = 0; RET(0); }
static void f_AudioObjectSetPropertyData(qd_t *q) { RET(0); }
static void f_AudioObjectAddPropertyListener(qd_t *q) { RET(0); }
static void f_AudioObjectRemovePropertyListener(qd_t *q) { RET(0); }
/* the older calls: AudioHardwareGetProperty(id, UInt32 *ioSize, void *out), ...Info(id, UInt32 *size, Boolean *writable) */
static void f_AudioHardwareGetProperty(qd_t *q) { RET(hal_get(q, 1, A(0), FOURCC('g', 'l', 'o', 'b'), A(1), A(2))); }
static void f_AudioHardwareGetPropertyInfo(qd_t *q) { RET(hal_size(q, 1, A(0), FOURCC('g', 'l', 'o', 'b'), A(1), A(2))); }
static void f_AudioHardwareSetProperty(qd_t *q) { RET(0); }
static void f_AudioHardwareAddPropertyListener(qd_t *q) { RET(0); }
static void f_AudioHardwareRemovePropertyListener(qd_t *q) { RET(0); }
/* AudioDeviceGetProperty(dev, channel, isInput, id, UInt32 *ioSize, void *out), ...Info(dev, ch, isInput, id, UInt32 *, Boolean *) */
static uint32_t dev_scope(qd_t *q, uint32_t is_input) { (void)q; return (is_input & 0xFF) ? FOURCC('i', 'n', 'p', 't') : FOURCC('o', 'u', 't', 'p'); }
static void f_AudioDeviceGetProperty(qd_t *q) { RET(hal_get(q, A(0), A(3), dev_scope(q, A(2)), A(4), A(5))); }
static void f_AudioDeviceGetPropertyInfo(qd_t *q) { RET(hal_size(q, A(0), A(3), dev_scope(q, A(2)), A(4), A(5))); }
static void f_AudioDeviceSetProperty(qd_t *q) { RET(0); }
static void f_AudioDeviceAddPropertyListener(qd_t *q) { RET(0); }
static void f_AudioDeviceRemovePropertyListener(qd_t *q) { RET(0); }
/* AudioStreamGetProperty(stream, channel, id, UInt32 *ioSize, void *out), ...Info(stream, ch, id, UInt32 *, Boolean *) */
static void f_AudioStreamGetProperty(qd_t *q) { RET(hal_get(q, A(0), A(2), FOURCC('g', 'l', 'o', 'b'), A(3), A(4))); }
static void f_AudioStreamGetPropertyInfo(qd_t *q) { RET(hal_size(q, A(0), A(2), FOURCC('g', 'l', 'o', 'b'), A(3), A(4))); }

/* ---- system sounds: accepted, not played ---- */
static uint32_t next_sound_id = 4096;
static void f_AudioServicesCreateSystemSoundID(qd_t *q) { if (A(1)) qd_w32(q, A(1), next_sound_id++); RET(0); }
static void f_AudioServicesDisposeSystemSoundID(qd_t *q) { RET(0); }
static void f_AudioServicesPlayAlertSound(qd_t *q) { (void)q; }
static void f_AudioServicesPlaySystemSound(qd_t *q) { (void)q; }
static void f_AudioServicesSetProperty(qd_t *q) { RET(0); }
static void f_AudioServicesGetProperty(qd_t *q) { RET(ERR_UNKNOWN_PROP); }

#define X(n) { "_" #n, f_##n }
const qd_export_t qd_coreaudio[] = {
    X(AudioComponentFindNext), X(FindNextComponent), X(AudioComponentGetVersion), X(CallComponentVersion), X(AudioComponentCopyName),
    X(AudioComponentInstanceNew), X(OpenAComponent), X(AudioComponentInstanceDispose), X(CloseComponent),
    X(OpenDefaultComponent), X(OpenADefaultComponent),
    X(AudioUnitGetProperty), X(AudioUnitGetPropertyInfo), X(AudioUnitSetProperty), X(AudioUnitInitialize), X(AudioUnitUninitialize),
    X(AudioUnitReset), X(AudioUnitAddPropertyListener), X(AudioUnitRemovePropertyListenerWithUserData), X(AudioUnitRemovePropertyListener),
    X(AudioUnitSetParameter), X(AudioUnitGetParameter), X(AudioOutputUnitStart), X(AudioOutputUnitStop),
    X(AudioObjectGetPropertyData), X(AudioObjectGetPropertyDataSize), X(AudioObjectHasProperty), X(AudioObjectIsPropertySettable),
    X(AudioObjectSetPropertyData), X(AudioObjectAddPropertyListener), X(AudioObjectRemovePropertyListener),
    X(AudioHardwareGetProperty), X(AudioHardwareGetPropertyInfo), X(AudioHardwareSetProperty),
    X(AudioHardwareAddPropertyListener), X(AudioHardwareRemovePropertyListener),
    X(AudioDeviceGetProperty), X(AudioDeviceGetPropertyInfo), X(AudioDeviceSetProperty),
    X(AudioDeviceAddPropertyListener), X(AudioDeviceRemovePropertyListener),
    X(AudioStreamGetProperty), X(AudioStreamGetPropertyInfo),
    X(AudioServicesCreateSystemSoundID), X(AudioServicesDisposeSystemSoundID), X(AudioServicesPlayAlertSound),
    X(AudioServicesPlaySystemSound), X(AudioServicesSetProperty), X(AudioServicesGetProperty),
    { NULL, NULL }
};
