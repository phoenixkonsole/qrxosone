/*
 * QRXMorphOS: Reggae, MorphOS' multimedia framework, our own version of what
 * sound programs use of it (Amplitude of Papio-Music):
 *
 *  - multimedia.class's library functions (MediaNewObjectTagList,
 *    MediaConnectTagList, MediaAllocVec/MediaFreeVec; PPC SysV, base in r3);
 *  - MediaNewObjectTagList() on a file.stream or memory.stream: the sound is
 *    decoded at once (WAV PCM/float/A-law/mu-law/IMA ADPCM, AIFF and AIFC,
 *    8SVX and 16SV, Ogg Vorbis, MP3, FLAC) and the object it gives has one output, port 0,
 *    in MMFC_AUDIO_INT16 (big-endian, interleaved);
 *  - NewObjectA() of "memory.stream", "file.stream", "rawaudio.filter" and
 *    "audio.output", connected with MediaConnectTagList();
 *  - their methods: MMM_Pull, MMM_Seek, MMM_GetPort, MMM_SetPort, MMM_Play,
 *    MMM_Pause, MMM_Stop, MMM_SignalAtEnd, OM_GET/OM_SET (GetAttr, SetAttrsA).
 *
 * audio.output pulls its sound from the objects before it on the host and
 * plays it in the ring that ahi.device plays in (48 kHz stereo), resampled.
 * The objects are guest BOOPSI objects whose class dispatcher is the same gate
 * as Zune's proxies (qrx_mos_boopsi_dispatch asks qrx_mos_reggae_dispatch
 * first).  MP3 and FLAC are not decoded: such a file gives MMERR_NOT_RECOGNIZED.
 */
#include "qrx_mos.h"
#include "qrx_vorbis.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#define DR_MP3_NO_SIMD
#include "third_party/dr_libs/dr_mp3.h"
#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#define DR_FLAC_NO_SIMD
#define DR_FLAC_NO_OGG
#include "third_party/dr_libs/dr_flac.h"

#define RD8(a) qrx_mos_rd8(m, (a))
#define RD32(a) qrx_mos_rd32(m, (a))
#define WR32(a, v) qrx_mos_wr32(m, (a), (v))
#define WR16(a, v) qrx_mos_wr16(m, (a), (uint16_t)(v))

/* classes/multimedia/multimedia.h, sound.h, streams.h */
#define MMA_Dummy 0x8EDA0000u
#define MMA_MediaType (MMA_Dummy + 1)
#define MMA_Stream (MMA_Dummy + 3)
#define MMA_ClassName (MMA_Dummy + 6)
#define MMA_StreamType (MMA_Dummy + 8)
#define MMA_StreamName (MMA_Dummy + 9)
#define MMA_DataFormat (MMA_Dummy + 11)
#define MMA_ErrorCode (MMA_Dummy + 12)
#define MMA_StreamHandle (MMA_Dummy + 13)
#define MMA_StreamMode (MMA_Dummy + 14)
#define MMA_Ports (MMA_Dummy + 16)
#define MMA_StreamSeekable (MMA_Dummy + 17)
#define MMA_StreamPosBytes (MMA_Dummy + 18)
#define MMA_StreamPosFrames (MMA_Dummy + 20)
#define MMA_StreamPosTime (MMA_Dummy + 23)
#define MMA_StreamLength (MMA_Dummy + 24)
#define MMM_GetPort (MMA_Dummy + 73)
#define MMM_Push (MMA_Dummy + 74)
#define MMM_Pull (MMA_Dummy + 75)
#define MMM_SetPort (MMA_Dummy + 76)
#define MMM_Setup (MMA_Dummy + 80)
#define MMM_Play (MMA_Dummy + 82)
#define MMM_Pause (MMA_Dummy + 83)
#define MMM_Stop (MMA_Dummy + 84)
#define MMM_Seek (MMA_Dummy + 85)
#define MMM_GetPortFwd (MMA_Dummy + 87)
#define MMM_SetPortFwd (MMA_Dummy + 88)
#define MMA_Port_Format (MMA_Dummy + 203)
#define MMA_Port_Type (MMA_Dummy + 206)
#define MMA_Sound_Channels (MMA_Dummy + 300)
#define MMA_Sound_SampleRate (MMA_Dummy + 301)
#define MMA_Sound_FrameCount (MMA_Dummy + 302)
#define MMA_Sound_Volume (MMA_Dummy + 303)
#define MMA_Sound_BitsPerSample (MMA_Dummy + 304)
#define MMA_Sound_Loop (MMA_Dummy + 306)   /* (Amplitude's loop playback: 1 plays on from the start) */
#define MMM_Sound_SignalAtEnd (MMA_Dummy + 352)
#define MMM_Sound_ReplyMsgAtEnd (MMA_Dummy + 353)

#define OM_NEW 0x101u
#define OM_DISPOSE 0x102u
#define OM_SET 0x103u
#define OM_GET 0x104u
#define OM_UPDATE 0x106u

#define MMF_STREAM 1u
#define MMFC_AUDIO_INT16 0x10001u
#define MMF_AUDIO_PCM8 0x1001u
#define MMF_AUDIO_PCM16BE 0x1002u
#define MMF_AUDIO_PCM16LE 0x1005u
#define MMF_AUDIO_PCM8U 0x1008u

#define MMERR_END_OF_DATA 1101u
#define MMERR_WRONG_ARGUMENTS 1104u
#define MMERR_NO_STREAM 1105u
#define MMERR_NO_STREAM_CLASS 1107u
#define MMERR_NOT_RECOGNIZED 1109u

#define MMM_SEEK_BYTES 0u
#define MMM_SEEK_FRAMES 1u
#define MMM_SEEK_TIME 2u

#define OUT_HZ 48000u
#define LEAD_FRAMES 9600u     /* audio.output keeps 200 ms in the ring */

enum { K_SOUND = 1, K_FILE, K_MEM, K_RAW, K_OUT, K_CUST };

/* K_CUST: an object of the program's own sub class of multimedia.class (MakeClass(NULL,
 * "multimedia.class", ...): ReggaeTracker's player is such a source).  Its class is a guest IClass
 * with the program's dispatcher and cl_Super = rg_class; what the program passes on with
 * DoSuperMethod comes here like a method on our own objects, and the output asks it for its
 * port format and pulls its sound through its dispatcher (call_cust). */
#define MAX_CCLS 16
static uint32_t ccls[MAX_CCLS];
static int pulling;          /* a K_CUST object's dispatcher runs an MMM_Pull */

typedef struct rg_obj {
    uint32_t guest;          /* the guest object (its class at guest - 4) */
    int kind;
    uint32_t err;
    /* K_SOUND: decoded, host order; pos in frames */
    int16_t *pcm;
    uint64_t frames, pos;
    uint32_t chans, rate;
    /* K_FILE: the file's bytes; K_MEM: a guest buffer; pos in bytes */
    uint8_t *data;
    uint32_t addr;
    uint64_t len;
    /* K_RAW and K_OUT: the object on the input, and the output format */
    struct rg_obj *src;
    uint32_t fmt;
    /* K_OUT */
    int playing, paused, loop;
    uint32_t vol;            /* 0..65536 */
    double frac;             /* resampling: where between two source frames */
    int16_t cur[2], nxt[2];
    int have;                /* cur and nxt hold frames */
    uint64_t t0, sent;       /* no board: when the playback started, frames sent since */
    uint32_t sig_task, sig_bits;
    uint32_t owned_stream;   /* MediaNewObject's own file/memory stream object */
} rg_obj_t;

#define MAX_RG 64
static rg_obj_t *objs[MAX_RG];
static uint32_t rg_class;    /* the guest IClass: cl_Dispatcher's h_Entry is the BOOPSI gate */

static int rg_log(qrx_mos_t *m)
{
    static int on = -1;
    if (on < 0)
        on = qrx_mos_env_on("QRX_REGGAE_LOG");
    return on || m->trace;
}

static rg_obj_t *rg_find(uint32_t g)
{
    int i;
    if (!g)
        return NULL;
    for (i = 0; i < MAX_RG; i++)
        if (objs[i] && objs[i]->guest == g)
            return objs[i];
    return NULL;
}

static int rg_class_make(qrx_mos_t *m)
{
    if (!rg_class) {
        uint32_t gate = qrx_mos_alloc(m, 16, 1u << 16);
        rg_class = qrx_mos_alloc(m, 64, 1u << 16);
        if (!gate || !rg_class)
            return 0;
        WR16(gate, 0xFF00);                                   /* TRAP_LIB */
        WR32(gate + 4, QRX_MOS_MAGIC_LIB(QRX_MOS_BOOPSI_LIB, 0));
        WR32(rg_class + 8, gate);                             /* h_Entry */
        WR32(rg_class + 12, QRX_MOS_MAGIC_LIB(QRX_MOS_BOOPSI_LIB, 0));
    }
    return 1;
}

static rg_obj_t *rg_make_inst(qrx_mos_t *m, int kind, uint32_t inst)
{
    int i;
    uint32_t b;
    rg_obj_t *o;
    for (i = 0; i < MAX_RG && objs[i]; i++)
        ;
    if (i == MAX_RG || !rg_class_make(m))
        return NULL;
    if (!(o = calloc(1, sizeof(*o))) || !(b = qrx_mos_alloc(m, 12 + 32 + inst, 1u << 16))) {
        free(o);
        return NULL;
    }
    WR32(b + 8, rg_class);
    o->guest = b + 12;
    o->kind = kind;
    o->vol = 65536;
    o->chans = 1;
    o->rate = 8000;
    o->fmt = kind == K_SOUND || kind == K_OUT ? MMFC_AUDIO_INT16 : kind == K_RAW ? MMFC_AUDIO_INT16 : MMF_STREAM;
    objs[i] = o;
    return o;
}

static rg_obj_t *rg_make(qrx_mos_t *m, int kind)
{
    return rg_make_inst(m, kind, 0);
}

static int is_ccls(uint32_t c)
{
    int i;
    for (i = 0; c && i < MAX_CCLS; i++)
        if (ccls[i] == c)
            return 1;
    return 0;
}

/* a method on a K_CUST object through the program's dispatcher (its class's hook) */
static uint32_t call_cust(qrx_mos_t *m, rg_obj_t *o, const uint32_t *w, unsigned n)
{
    uint32_t msg = qrx_mos_alloc(m, 4u * n, 0), r;
    unsigned i;
    if (!msg)
        return 0;
    for (i = 0; i < n; i++)
        WR32(msg + 4u * i, w[i]);
    r = qrx_mos_call_hook(m, RD32(o->guest - 4), o->guest, msg);
    qrx_mos_dealloc(m, msg);
    return r;
}

/* MMM_GetPort(port 0, attr) of a K_CUST object; def when it does not answer */
static uint32_t cust_port(qrx_mos_t *m, rg_obj_t *o, uint32_t attr, uint32_t def)
{
    uint32_t st = qrx_mos_alloc(m, 8, 1u << 16), v = def;
    if (!st)
        return def;
    {
        uint32_t w[4] = { 0x8EDA0000u + 73u, 0, attr, st };     /* MMM_GetPort */
        if (call_cust(m, o, w, 4))
            v = RD32(st);
    }
    qrx_mos_dealloc(m, st);
    return v;
}

static void rg_free(qrx_mos_t *m, rg_obj_t *o)
{
    int i;
    for (i = 0; i < MAX_RG; i++)
        if (objs[i] == o)
            objs[i] = NULL;
    if (o->owned_stream) {
        rg_obj_t *s = rg_find(o->owned_stream);
        if (s)
            rg_free(m, s);
    }
    for (i = 0; i < MAX_RG; i++)
        if (objs[i] && objs[i]->src == o) {
            objs[i]->src = NULL;
            objs[i]->playing = 0;
        }
    qrx_mos_dealloc(m, o->guest - 12);
    free(o->pcm);
    free(o->data);
    free(o);
}

/* ---------------------------------------------------------------- decoding */

static uint32_t le16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t be16(const uint8_t *p) { return p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static int16_t ulaw(uint8_t u)
{
    int t;
    u = ~u;
    t = ((u & 0x0F) << 3) + 0x84;
    t <<= (u & 0x70) >> 4;
    return (int16_t)(u & 0x80 ? 0x84 - t : t - 0x84);
}

static int16_t alaw(uint8_t a)
{
    int t, seg;
    a ^= 0x55;
    t = (a & 0x0F) << 4;
    seg = (a & 0x70) >> 4;
    if (seg == 0)
        t += 8;
    else if (seg == 1)
        t += 0x108;
    else
        t = (t + 0x108) << (seg - 1);
    return (int16_t)(a & 0x80 ? t : -t);
}

static int16_t fl2s(double v)
{
    v *= 32768.0;
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

/* frames of n samples per channel, each `bytes` wide, into s->pcm */
static int sound_alloc(rg_obj_t *s, uint64_t frames)
{
    if (!frames || frames > (1u << 30) / (s->chans ? s->chans : 1))
        return 0;
    s->pcm = malloc((size_t)frames * s->chans * 2);
    s->frames = frames;
    return s->pcm != NULL;
}

/* integer or float PCM in any byte order */
static int decode_pcm(rg_obj_t *s, const uint8_t *d, uint64_t size, uint32_t bits, int le, int fl, int uns)
{
    uint32_t bps = (bits + 7) / 8, i;
    uint64_t f, n;
    if (!bps || bps > 8 || !s->chans)
        return 0;
    n = size / (bps * s->chans);
    if (!sound_alloc(s, n))
        return 0;
    for (f = 0; f < n; f++)
        for (i = 0; i < s->chans; i++) {
            const uint8_t *p = d + (f * s->chans + i) * bps;
            int16_t v;
            if (fl && bps == 4) {
                union { uint32_t u; float f; } c;
                c.u = le ? le32(p) : be32(p);
                v = fl2s(c.f);
            } else if (fl && bps == 8) {
                union { uint64_t u; double d; } c;
                c.u = le ? ((uint64_t)le32(p + 4) << 32 | le32(p)) : ((uint64_t)be32(p) << 32 | be32(p + 4));
                v = fl2s(c.d);
            } else if (bps == 1) {
                v = (int16_t)(uns ? (p[0] - 128) << 8 : (int8_t)p[0] << 8);
            } else {
                v = (int16_t)(le ? p[bps - 1] << 8 | p[bps - 2] : p[0] << 8 | p[1]);
            }
            s->pcm[f * s->chans + i] = v;
        }
    return 1;
}

static int decode_law(rg_obj_t *s, const uint8_t *d, uint64_t size, int is_alaw)
{
    uint64_t i;
    if (!sound_alloc(s, size / s->chans))
        return 0;
    for (i = 0; i < s->frames * s->chans; i++)
        s->pcm[i] = is_alaw ? alaw(d[i]) : ulaw(d[i]);
    return 1;
}

/* IMA ADPCM (WAVE format 0x11): blocks of `align` bytes */
static int decode_ima(rg_obj_t *s, const uint8_t *d, uint64_t size, uint32_t align)
{
    static const int steps[89] = {
        7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
        73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408,
        449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
        2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630,
        9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
    };
    static const int idx_tab[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };
    uint32_t ch = s->chans, per, b, nb;
    uint64_t out = 0;
    if (ch < 1 || ch > 2 || align < 4 * ch + 1)
        return 0;
    per = (align - 4 * ch) * 2 / ch + 1;      /* frames per block */
    nb = (uint32_t)(size / align);
    if (!sound_alloc(s, (uint64_t)nb * per))
        return 0;
    for (b = 0; b < nb; b++) {
        const uint8_t *p = d + (uint64_t)b * align;
        int pred[2], idx[2];
        uint32_t c, k;
        for (c = 0; c < ch; c++) {
            pred[c] = (int16_t)le16(p + 4 * c);
            idx[c] = p[4 * c + 2] > 88 ? 88 : p[4 * c + 2];
            s->pcm[(out) * ch + c] = (int16_t)pred[c];
        }
        p += 4 * ch;
        /* then groups of 4 bytes (8 samples) per channel in turn */
        for (k = 0; k + 1 < per; k += 8) {
            for (c = 0; c < ch; c++) {
                uint32_t j;
                for (j = 0; j < 8; j++) {
                    uint8_t byte = p[j / 2];
                    int nib = j & 1 ? byte >> 4 : byte & 15, st = steps[idx[c]], diff = st >> 3;
                    if (nib & 4) diff += st;
                    if (nib & 2) diff += st >> 1;
                    if (nib & 1) diff += st >> 2;
                    pred[c] += nib & 8 ? -diff : diff;
                    pred[c] = pred[c] > 32767 ? 32767 : pred[c] < -32768 ? -32768 : pred[c];
                    idx[c] += idx_tab[nib];
                    idx[c] = idx[c] < 0 ? 0 : idx[c] > 88 ? 88 : idx[c];
                    if (k + 1 + j < per)
                        s->pcm[(out + 1 + k + j) * ch + c] = (int16_t)pred[c];
                }
                p += 4;
            }
        }
        out += per;
    }
    return 1;
}

static int decode_wav(rg_obj_t *s, const uint8_t *d, uint64_t size)
{
    uint64_t p = 12;
    uint32_t fmt = 0, bits = 0, align = 0;
    const uint8_t *data = NULL;
    uint64_t dlen = 0;
    while (p + 8 <= size) {
        uint32_t len = le32(d + p + 4);
        const uint8_t *c = d + p + 8;
        uint64_t have = size - p - 8 < len ? size - p - 8 : len;
        if (!memcmp(d + p, "fmt ", 4) && have >= 16) {
            fmt = le16(c);
            s->chans = le16(c + 2);
            s->rate = le32(c + 4);
            align = le16(c + 12);
            bits = le16(c + 14);
            if (fmt == 0xFFFE && have >= 26)
                fmt = le16(c + 24);       /* WAVE_FORMAT_EXTENSIBLE: the sub-format's tag */
        } else if (!memcmp(d + p, "data", 4)) {
            data = c;
            dlen = have;
        }
        p += 8 + (uint64_t)len + (len & 1);
    }
    if (!data || !s->chans || !s->rate)
        return 0;
    switch (fmt) {
    case 1: return decode_pcm(s, data, dlen, bits, 1, 0, bits <= 8);
    case 3: return decode_pcm(s, data, dlen, bits, 1, 1, 0);
    case 6: return decode_law(s, data, dlen, 1);
    case 7: return decode_law(s, data, dlen, 0);
    case 0x11: return decode_ima(s, data, dlen, align);
    }
    return 0;
}

/* an 80-bit IEEE extended number (AIFF's sample rate) */
static uint32_t ext80(const uint8_t *p)
{
    int e = ((p[0] & 0x7F) << 8 | p[1]) - 16383 - 31;
    uint32_t mant = be32(p + 2);
    if (e > 0 || e < -31)
        return e > 0 ? 0 : 0;
    return mant >> -e;
}

static int decode_aiff(rg_obj_t *s, const uint8_t *d, uint64_t size)
{
    int aifc = !memcmp(d + 8, "AIFC", 4);
    uint64_t p = 12, dlen = 0;
    uint32_t bits = 16, comp = 0x4E4F4E45;   /* 'NONE' */
    const uint8_t *data = NULL;
    while (p + 8 <= size) {
        uint32_t len = be32(d + p + 4);
        const uint8_t *c = d + p + 8;
        uint64_t have = size - p - 8 < len ? size - p - 8 : len;
        if (!memcmp(d + p, "COMM", 4) && have >= 18) {
            s->chans = be16(c);
            bits = be16(c + 6);
            s->rate = ext80(c + 8);
            if (aifc && have >= 22)
                comp = be32(c + 18);
        } else if (!memcmp(d + p, "SSND", 4) && have >= 8) {
            uint32_t off = be32(c);
            if (off <= have - 8) {
                data = c + 8 + off;
                dlen = have - 8 - off;
            }
        }
        p += 8 + (uint64_t)len + (len & 1);
    }
    if (!data || !s->chans || !s->rate)
        return 0;
    switch (comp) {
    case 0x4E4F4E45:                           /* NONE */
    case 0x74776F73:                           /* twos */
        return decode_pcm(s, data, dlen, bits, 0, 0, 0);
    case 0x736F7774:                           /* sowt */
        return decode_pcm(s, data, dlen, bits, 1, 0, 0);
    case 0x666C3332: case 0x464C3332:          /* fl32 FL32 */
        return decode_pcm(s, data, dlen, 32, 0, 1, 0);
    case 0x666C3634: case 0x464C3634:          /* fl64 FL64 */
        return decode_pcm(s, data, dlen, 64, 0, 1, 0);
    case 0x72617720:                           /* 'raw ': unsigned 8 bit */
        return decode_pcm(s, data, dlen, 8, 0, 0, 1);
    case 0x616C6177: case 0x414C4157:          /* alaw */
        return decode_law(s, data, dlen, 1);
    case 0x756C6177: case 0x554C4157:          /* ulaw */
        return decode_law(s, data, dlen, 0);
    }
    return 0;
}

/* IFF 8SVX (signed 8 bit) and 16SV (signed 16 bit, big-endian); CHAN 6 is stereo, the left
 * channel's samples first, then the right's */
static int decode_svx(rg_obj_t *s, const uint8_t *d, uint64_t size)
{
    int is16 = !memcmp(d + 8, "16SV", 4);
    uint64_t p = 12, dlen = 0, n, f;
    uint32_t chan = 2, compr = 0, bps = is16 ? 2 : 1;
    const uint8_t *data = NULL;
    s->rate = 0;
    while (p + 8 <= size) {
        uint32_t len = be32(d + p + 4);
        const uint8_t *c = d + p + 8;
        uint64_t have = size - p - 8 < len ? size - p - 8 : len;
        if (!memcmp(d + p, "VHDR", 4) && have >= 16) {
            s->rate = be16(c + 12);
            compr = c[15];
        } else if (!memcmp(d + p, "CHAN", 4) && have >= 4) {
            chan = be32(c);
        } else if (!memcmp(d + p, "BODY", 4)) {
            data = c;
            dlen = have;
        }
        p += 8 + (uint64_t)len + (len & 1);
    }
    if (!data || !s->rate || compr)
        return 0;
    s->chans = chan == 6 ? 2 : 1;
    n = dlen / bps / s->chans;
    if (!sound_alloc(s, n))
        return 0;
    for (f = 0; f < n; f++) {
        uint32_t c;
        for (c = 0; c < s->chans; c++) {
            const uint8_t *q = data + (c * n + f) * bps;
            s->pcm[f * s->chans + c] = (int16_t)(is16 ? q[0] << 8 | q[1] : (int8_t)q[0] << 8);
        }
    }
    return 1;
}

static int decode_ogg(rg_obj_t *s, const uint8_t *d, uint64_t size)
{
    qrx_vorbis_t *v = qrx_vorbis_open(d, (size_t)size);
    int ch = 0, rate = 0, k;
    uint64_t cap = 0;
    if (!v)
        return 0;
    qrx_vorbis_info(v, &ch, &rate);
    s->chans = 2;           /* (qrx_vorbis_read gives stereo frames) */
    s->rate = (uint32_t)rate;
    s->frames = 0;
    for (;;) {
        if (s->frames + 4096 > cap) {
            int16_t *n;
            cap = cap ? cap * 2 : 1u << 18;
            if (!(n = realloc(s->pcm, (size_t)cap * 4))) {
                qrx_vorbis_close(v);
                return 0;
            }
            s->pcm = n;
        }
        if ((k = qrx_vorbis_read(v, s->pcm + s->frames * 2, 4096)) <= 0)
            break;
        s->frames += (uint64_t)k;
    }
    qrx_vorbis_close(v);
    (void)ch;
    return s->frames > 0 && s->rate > 0;
}

/* dr_mp3/dr_flac's whole sound, interleaved int16 in host order (their malloc) */
static int take_pcm(rg_obj_t *s, int16_t *p, uint64_t frames, uint32_t ch, uint32_t rate)
{
    if (!p || !frames || !ch || !rate) {
        free(p);
        return 0;
    }
    free(s->pcm);
    s->pcm = p;
    s->frames = frames;
    s->chans = ch;
    s->rate = rate;
    return 1;
}

static int decode_mp3(rg_obj_t *s, const uint8_t *d, uint64_t size)
{
    drmp3_config c = { 0, 0 };
    drmp3_uint64 n = 0;
    int16_t *p = drmp3_open_memory_and_read_pcm_frames_s16(d, (size_t)size, &c, &n, NULL);
    return take_pcm(s, p, n, c.channels, c.sampleRate);
}

static int decode_flac(rg_obj_t *s, const uint8_t *d, uint64_t size)
{
    unsigned ch = 0, rate = 0;
    drflac_uint64 n = 0;
    int16_t *p = drflac_open_memory_and_read_pcm_frames_s16(d, (size_t)size, &ch, &rate, &n, NULL);
    return take_pcm(s, p, n, ch, rate);
}

/* an MP3 file: an ID3v2 tag, or an MPEG audio layer I-III frame header */
static int is_mp3(const uint8_t *d, uint64_t size)
{
    if (!memcmp(d, "ID3", 3))
        return 1;
    return size >= 4 && d[0] == 0xff && (d[1] & 0xe0) == 0xe0 && (d[1] & 0x06) != 0 &&
           (d[2] & 0xf0) != 0xf0 && (d[2] & 0x0c) != 0x0c;
}

static int decode(rg_obj_t *s, const uint8_t *d, uint64_t size)
{
    if (size < 12)
        return 0;
    if (!memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WAVE", 4))
        return decode_wav(s, d, size);
    if (!memcmp(d, "FORM", 4) && (!memcmp(d + 8, "AIFF", 4) || !memcmp(d + 8, "AIFC", 4)))
        return decode_aiff(s, d, size);
    if (!memcmp(d, "FORM", 4) && (!memcmp(d + 8, "8SVX", 4) || !memcmp(d + 8, "16SV", 4)))
        return decode_svx(s, d, size);
    if (!memcmp(d, "OggS", 4))
        return decode_ogg(s, d, size);
    if (!memcmp(d, "fLaC", 4))
        return decode_flac(s, d, size);
    if (is_mp3(d, size))
        return decode_mp3(s, d, size);
    return 0;
}

static uint8_t *load_file(qrx_mos_t *m, uint32_t name, uint64_t *len)
{
    char amiga[512], host[1024];
    FILE *f;
    long n;
    uint8_t *d;
    qrx_mos_str(m, name, amiga, sizeof(amiga));
    if (!qrx_mos_dos_host_path(m, amiga, host, sizeof(host)) || !(f = fopen(host, "rb"))) {
        if (rg_log(m))
            qrx_mos_log(m, "Reggae: cannot open \"%s\"", amiga);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    d = n > 0 ? malloc((size_t)n) : NULL;
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) {
        free(d);
        d = NULL;
    }
    fclose(f);
    *len = d ? (uint64_t)n : 0;
    return d;
}

/* ---------------------------------------------------------------- pulling */

static uint32_t frame_bytes(rg_obj_t *o)
{
    uint32_t b = o->fmt == MMF_AUDIO_PCM8 || o->fmt == MMF_AUDIO_PCM8U ? 1 : 2;
    return b * (o->chans ? o->chans : 1);
}

/* up to len bytes of the object's output into dst (guest byte order); the count */
static uint64_t rg_pull(qrx_mos_t *m, rg_obj_t *o, uint8_t *dst, uint64_t len)
{
    uint64_t n = 0;
    if (!o)
        return 0;
    switch (o->kind) {
    case K_SOUND: {
        uint64_t f = len / (2u * o->chans), i;
        if (f > o->frames - o->pos)
            f = o->frames - o->pos;
        for (i = 0; i < f * o->chans; i++) {
            int16_t v = o->pcm[o->pos * o->chans + i];
            dst[2 * i] = (uint8_t)((uint16_t)v >> 8);
            dst[2 * i + 1] = (uint8_t)v;
        }
        o->pos += f;
        return f * 2u * o->chans;
    }
    case K_FILE:
    case K_MEM:
        n = o->len - o->pos < len ? o->len - o->pos : len;
        if (o->kind == K_FILE)
            memcpy(dst, o->data + o->pos, (size_t)n);
        else if (qrx_mos_valid(m, o->addr + (uint32_t)o->pos, (uint32_t)n))
            memcpy(dst, m->mem + o->addr + o->pos, (size_t)n);
        else
            n = 0;
        o->pos += n;
        return n;
    case K_RAW:
        return rg_pull(m, o->src, dst, len);
    case K_CUST: {
        /* MMM_Pull(port 0, buffer, length) of the program's object, 8 KB at a time into o->data
         * (len, pos: what is in there); never while such a pull runs already (the dispatcher may
         * wait, and the scheduler pumps the outputs meanwhile) */
        while (n < len) {
            if (o->pos >= o->len) {
                uint32_t gb, r;
                if (pulling)
                    break;
                if (!o->data && !(o->data = malloc(8192)))
                    break;
                if (!(gb = qrx_mos_alloc(m, 8192, 0)))
                    break;
                pulling = 1;
                {
                    uint32_t w[4] = { MMM_Pull, 0, gb, 8192 };
                    r = call_cust(m, o, w, 4);
                }
                pulling = 0;
                if (r > 8192)
                    r = 8192;
                memcpy(o->data, m->mem + gb, r);
                qrx_mos_dealloc(m, gb);
                o->len = r;
                o->pos = 0;
                if (rg_log(m) && !o->sent++)
                    qrx_mos_log(m, "Reggae: first MMM_Pull of 0x%08x: %u bytes", o->guest, r);
                if (!r) {
                    o->err = MMERR_END_OF_DATA;
                    break;
                }
            }
            {
                uint64_t k = o->len - o->pos < len - n ? o->len - o->pos : len - n;
                memcpy(dst + n, o->data + o->pos, (size_t)k);
                o->pos += k;
                n += k;
            }
        }
        return n;
    }
    }
    return 0;
}

/* seek in frames (bytes for a stream) along the chain */
static int rg_seek(rg_obj_t *o, uint64_t frames)
{
    if (!o)
        return 0;
    switch (o->kind) {
    case K_SOUND:
        o->pos = frames < o->frames ? frames : o->frames;
        return 1;
    case K_FILE:
    case K_MEM:
        o->pos = frames < o->len ? frames : o->len;
        return 1;
    case K_RAW:
        return rg_seek(o->src, frames * frame_bytes(o));
    case K_OUT:
        o->have = 0;
        o->frac = 0;
        return rg_seek(o->src, frames);
    }
    return 0;
}

/* what an object knows of its sound (or what the one before it knows) */
static int rg_info(rg_obj_t *o, uint32_t *chans, uint32_t *rate, uint64_t *frames)
{
    int k;
    for (k = 0; o && k < 8; k++, o = o->src) {
        if (o->kind == K_SOUND) {
            *chans = o->chans;
            *rate = o->rate;
            *frames = o->frames;
            return 1;
        }
        if (o->kind == K_CUST) {
            *chans = o->chans;
            *rate = o->rate;
            *frames = 0;
            return 1;
        }
        if (o->kind == K_RAW) {
            rg_obj_t *s = o->src;
            *chans = o->chans;
            *rate = o->rate;
            *frames = s && (s->kind == K_MEM || s->kind == K_FILE) ? s->len / frame_bytes(o) : 0;
            return 1;
        }
    }
    return 0;
}

/* the format of the sound the output pulls: from rawaudio.filter's output port */
static uint32_t src_fmt(rg_obj_t *o)
{
    return o && (o->kind == K_RAW || o->kind == K_CUST) ? o->fmt : MMFC_AUDIO_INT16;
}

/* one source frame as stereo; 0 at the end */
static int next_frame(qrx_mos_t *m, rg_obj_t *o, uint32_t ch, int16_t out[2])
{
    uint8_t b[16];
    uint32_t fmt = src_fmt(o->src), bps = fmt == MMF_AUDIO_PCM8 || fmt == MMF_AUDIO_PCM8U ? 1 : 2, i;
    int16_t v[2] = { 0, 0 };
    if (ch < 1 || ch > 8)
        return 0;
    if (rg_pull(m, o->src, b, (uint64_t)bps * ch) < (uint64_t)bps * ch)
        return 0;
    for (i = 0; i < ch && i < 2; i++) {
        const uint8_t *p = b + i * bps;
        v[i] = (int16_t)(fmt == MMF_AUDIO_PCM8 ? (int8_t)p[0] << 8
                         : fmt == MMF_AUDIO_PCM8U ? (p[0] - 128) << 8
                         : fmt == MMF_AUDIO_PCM16LE ? p[1] << 8 | p[0] : p[0] << 8 | p[1]);
    }
    out[0] = v[0];
    out[1] = ch > 1 ? v[1] : v[0];
    return 1;
}

static void out_end(qrx_mos_t *m, rg_obj_t *o)
{
    o->playing = 0;
    o->paused = 0;
    rg_seek(o, 0);             /* the end of the stream rewinds it, as MMM_Stop does */
    if (o->sig_task && o->sig_bits)
        qrx_mos_signal(m, o->sig_task, o->sig_bits);
}

/* the next source frame, from the start again when the output loops; 0 at the end */
static int fetch(qrx_mos_t *m, rg_obj_t *o, uint32_t ch, int16_t f[2])
{
    if (next_frame(m, o, ch, f))
        return 1;
    return o->loop && rg_seek(o->src, 0) && next_frame(m, o, ch, f);
}

/* audio.output: tops the ring up; when to look again (0: nothing plays) */
static int rg_maybe_playing;   /* an output may play: the pump looks (it runs after every call) */

uint64_t qrx_mos_reggae_pump(qrx_mos_t *m)
{
    static uint32_t buf[2048];
    int i, any = 0;
    if (!rg_maybe_playing)
        return 0;
    for (i = 0; i < MAX_RG; i++) {
        rg_obj_t *o = objs[i];
        uint32_t ch = 1, rate = 8000, n, k;
        uint64_t fr = 0, now;
        int q, ended = 0;
        if (!o || o->kind != K_OUT || !o->playing || o->paused)
            continue;
        if (pulling && o->src && o->src->kind == K_CUST)
            continue;                /* (pumped from inside its own pull: next time) */
        any = 1;
        if (!rg_info(o->src, &ch, &rate, &fr) || !rate) {
            out_end(m, o);
            continue;
        }
        if (o->chans)
            ch = o->chans;
        if (o->rate)
            rate = o->rate;
        q = qrx_mos_ahi_raw_queued();
        now = qrx_mos_now_ms();
        if (q < 0) {
            /* no board: the sound goes nowhere, at its own pace */
            uint64_t due = (now - o->t0) * (OUT_HZ / 1000u) + LEAD_FRAMES;
            q = due > o->sent ? (int)(LEAD_FRAMES - (due - o->sent < LEAD_FRAMES ? due - o->sent : LEAD_FRAMES))
                              : (int)LEAD_FRAMES;
        }
        if ((uint32_t)q >= LEAD_FRAMES)
            continue;
        n = LEAD_FRAMES - (uint32_t)q;
        if (n > 2048)
            n = 2048;
        for (k = 0; k < n; k++) {
            int32_t l, r;
            while (!o->have || o->frac >= 1.0) {
                if (!o->have) {
                    if (!fetch(m, o, ch, o->cur)) {
                        ended = 1;
                        break;
                    }
                    if (!fetch(m, o, ch, o->nxt))
                        o->nxt[0] = o->cur[0], o->nxt[1] = o->cur[1];
                    o->have = 1;
                    o->frac = 0;
                    continue;
                }
                o->cur[0] = o->nxt[0];
                o->cur[1] = o->nxt[1];
                o->frac -= 1.0;
                if (!fetch(m, o, ch, o->nxt)) {
                    ended = 1;
                    break;
                }
            }
            if (ended)
                break;
            l = o->cur[0] + (int32_t)((o->nxt[0] - o->cur[0]) * o->frac);
            r = o->cur[1] + (int32_t)((o->nxt[1] - o->cur[1]) * o->frac);
            l = (int32_t)((int64_t)l * o->vol >> 16);
            r = (int32_t)((int64_t)r * o->vol >> 16);
            buf[k] = (uint32_t)(uint16_t)l << 16 | (uint16_t)r;
            o->frac += (double)rate / OUT_HZ;
        }
        if (k) {
            qrx_mos_ahi_raw_push(buf, k);
            o->sent += k;
        }
        if (ended)
            out_end(m, o);
    }
    if (!any)
        rg_maybe_playing = 0;
    return any ? qrx_mos_now_ms() + 10u : 0;
}

/* ---------------------------------------------------------------- attributes */

/* MMM_GetPort and GetAttr: 1 when known */
static int get_attr(qrx_mos_t *m, rg_obj_t *o, uint32_t attr, uint32_t store)
{
    uint32_t ch = 1, rate = 8000, v;
    uint64_t fr = 0;
    int known = rg_info(o, &ch, &rate, &fr);
    if (o->kind == K_OUT && o->chans)
        ch = o->chans;
    switch (attr) {
    case MMA_Sound_Channels: v = ch; break;
    case MMA_Sound_SampleRate: v = rate; break;
    case MMA_Sound_BitsPerSample: v = 16; break;
    case MMA_Sound_Volume: v = o->vol; break;
    case MMA_Sound_Loop: v = (uint32_t)o->loop; break;
    case MMA_ErrorCode: v = o->err; break;
    case MMA_Port_Format: case MMA_DataFormat: v = o->fmt; break;
    case MMA_StreamSeekable: v = 1; break;
    case MMA_Ports: v = o->kind == K_RAW ? 2 : 1; break;
    case MMA_Sound_FrameCount:
    case MMA_StreamLength:
    case MMA_StreamPosBytes:
    case MMA_StreamPosFrames: {
        uint64_t q = attr == MMA_Sound_FrameCount ? fr
                     : attr == MMA_StreamLength ? (o->kind == K_MEM || o->kind == K_FILE ? o->len : fr * ch * 2)
                     : o->pos;
        if (attr == MMA_Sound_FrameCount && !known)
            return 0;
        if (store && qrx_mos_valid(m, store, 8)) {
            WR32(store, (uint32_t)(q >> 32));
            WR32(store + 4, (uint32_t)q);
        }
        return 1;
    }
    default:
        return 0;
    }
    if (store && qrx_mos_valid(m, store, 4))
        WR32(store, v);
    return 1;
}

static int set_attr(rg_obj_t *o, uint32_t attr, uint32_t v)
{
    switch (attr) {
    case MMA_Sound_Channels: o->chans = v; return 1;
    case MMA_Sound_SampleRate: o->rate = v; return 1;
    case MMA_Sound_Volume: o->vol = v > 65536 ? 65536 : v; return 1;
    case MMA_Sound_Loop: o->loop = v != 0; return 1;
    case MMA_Port_Format: o->fmt = v; return 1;
    }
    return 0;
}

static void set_tags(qrx_mos_t *m, rg_obj_t *o, uint32_t tags)
{
    int k;
    for (k = 0; tags && k < 64 && qrx_mos_valid(m, tags, 8); k++, tags += 8) {
        uint32_t t = RD32(tags), d = RD32(tags + 4);
        if (t == 0)
            break;
        if (t == 2) {                       /* TAG_MORE */
            tags = d - 8;
            continue;
        }
        if (t == 1 || t == 3)               /* TAG_IGNORE, TAG_SKIP (rare here) */
            continue;
        switch (t) {
        case MMA_StreamHandle: o->addr = d; break;
        case MMA_StreamLength:
            if (d && qrx_mos_valid(m, d, 8))
                o->len = (uint64_t)RD32(d) << 32 | RD32(d + 4);
            break;
        default: set_attr(o, t, d); break;
        }
    }
}

static uint32_t tag_data(qrx_mos_t *m, uint32_t tags, uint32_t want, uint32_t def)
{
    int k;
    for (k = 0; tags && k < 64 && qrx_mos_valid(m, tags, 8); k++, tags += 8) {
        uint32_t t = RD32(tags);
        if (t == 0)
            break;
        if (t == 2) {
            tags = RD32(tags + 4) - 8;
            continue;
        }
        if (t == want)
            return RD32(tags + 4);
    }
    return def;
}

/* ---------------------------------------------------------------- BOOPSI side */

static int class_kind(const char *cls)
{
    const char *b = strrchr(cls, '/');
    b = b ? b + 1 : cls;
    if (!strcmp(b, "memory.stream")) return K_MEM;
    if (!strcmp(b, "file.stream")) return K_FILE;
    if (!strcmp(b, "rawaudio.filter")) return K_RAW;
    if (!strcmp(b, "audio.output")) return K_OUT;
    return 0;
}

int qrx_mos_reggae_new(qrx_mos_t *m, const char *cls, uint32_t tags, uint32_t *out)
{
    int kind = class_kind(cls);
    rg_obj_t *o;
    if (!kind)
        return 0;
    *out = 0;
    if (!(o = rg_make(m, kind)))
        return 1;
    set_tags(m, o, tags);
    if (kind == K_FILE) {
        uint32_t name = tag_data(m, tags, MMA_StreamName, 0);
        if (!name || !(o->data = load_file(m, name, &o->len))) {
            rg_free(m, o);
            return 1;
        }
    } else if (kind == K_MEM) {
        uint32_t name = tag_data(m, tags, MMA_StreamName, 0);
        if (name) {                         /* the address as a hexadecimal number */
            char s[24];
            qrx_mos_str(m, name, s, sizeof(s));
            o->addr = (uint32_t)strtoul(s, NULL, 16);
        }
        if (!o->addr || !o->len || !qrx_mos_valid(m, o->addr, (uint32_t)o->len)) {
            rg_free(m, o);
            return 1;
        }
    } else if (kind == K_RAW && !tag_data(m, tags, MMA_Sound_SampleRate, 0)) {
        o->rate = 8000;
    }
    if (rg_log(m))
        qrx_mos_log(m, "Reggae: NewObject(\"%s\") -> 0x%08x", cls, o->guest);
    *out = o->guest;
    return 1;
}

/* MakeClass(id A0, superid A1, superclass A2, instsize D0, flags D1) with multimedia.class as
 * the super class: a guest IClass for the program's dispatcher; 0 when the super class is
 * another one */
uint32_t qrx_mos_reggae_makeclass(qrx_mos_t *m)
{
    char sup[64] = "";
    const char *b;
    uint32_t c;
    int i;
    if (QRX_A(1))
        qrx_mos_str(m, QRX_A(1), sup, sizeof(sup));
    b = strrchr(sup, '/');
    b = b ? b + 1 : sup;
    if (!(QRX_A(2) && QRX_A(2) == rg_class) && strcmp(b, "multimedia.class") != 0)
        return 0;
    for (i = 0; i < MAX_CCLS && ccls[i]; i++)
        ;
    if (i == MAX_CCLS || !rg_class_make(m) || !(c = qrx_mos_alloc(m, 64, 1u << 16)))
        return 0;
    /* struct IClass: cl_Dispatcher (Hook, 20), cl_Reserved 20, cl_Super 24, cl_ID 28,
     * cl_InstOffset 32, cl_InstSize 34, cl_UserData 36, cl_SubclassCount 40, cl_ObjectCount 44 */
    WR32(c + 24, rg_class);
    WR32(c + 28, QRX_A(0));
    WR16(c + 32, 32);                    /* after the 32 bytes every Reggae object of ours has */
    WR16(c + 34, QRX_D(0));
    ccls[i] = c;
    if (rg_log(m))
        qrx_mos_log(m, "Reggae: MakeClass(\"%s\", %u bytes) -> 0x%08x", sup, QRX_D(0), c);
    return c;
}

int qrx_mos_reggae_is_class(uint32_t cls)
{
    return is_ccls(cls);
}

/* NewObjectA(cls A0, NULL, tags A2) of such a class: OM_NEW through its dispatcher */
uint32_t qrx_mos_reggae_newcustom(qrx_mos_t *m, uint32_t cls, uint32_t tags)
{
    uint32_t msg = qrx_mos_alloc(m, 12, 1u << 16), r;
    if (!msg)
        return 0;
    WR32(msg, OM_NEW);
    WR32(msg + 4, tags);
    r = qrx_mos_call_hook(m, cls, cls, msg);
    qrx_mos_dealloc(m, msg);
    return rg_find(r) ? r : 0;
}

int qrx_mos_reggae_owns(uint32_t obj)
{
    return rg_find(obj) != NULL;
}

uint32_t qrx_mos_reggae_getattr(qrx_mos_t *m, uint32_t attr, uint32_t obj, uint32_t store)
{
    rg_obj_t *o = rg_find(obj);
    if (o && rg_log(m))
        qrx_mos_log(m, "Reggae: GetAttr(0x%08x, %08x)", o->guest, attr);
    return o ? (uint32_t)get_attr(m, o, attr, store) : 0;
}

uint32_t qrx_mos_reggae_setattrs(qrx_mos_t *m, uint32_t obj, uint32_t tags)
{
    rg_obj_t *o = rg_find(obj);
    if (o)
        set_tags(m, o, tags);
    return 0;
}

void qrx_mos_reggae_dispose(qrx_mos_t *m, uint32_t obj)
{
    rg_obj_t *o = rg_find(obj);
    if (o && o->kind == K_CUST) {
        uint32_t w[1] = { OM_DISPOSE };
        call_cust(m, o, w, 1);
        if ((o = rg_find(obj)) != NULL)   /* (a dispatcher that did not pass it on) */
            rg_free(m, o);
        return;
    }
    if (o)
        rg_free(m, o);
}

/* DoMethod on a Reggae object: 1 when it is one (*ret: the method's result) */
int qrx_mos_reggae_dispatch(qrx_mos_t *m, uint32_t obj, uint32_t msg, uint32_t *ret)
{
    rg_obj_t *o = rg_find(obj);
    uint32_t id, a1, a2, a3;
    if (!o && is_ccls(obj) && qrx_mos_valid(m, msg, 8) && RD32(msg) == OM_NEW) {
        /* DoSuperMethod(OM_NEW) of the program's class: the object, its instance data after ours */
        uint32_t inst = (uint32_t)qrx_mos_rd16(m, obj + 32) + qrx_mos_rd16(m, obj + 34);
        rg_obj_t *n = rg_make_inst(m, K_CUST, inst);
        *ret = 0;
        if (!n)
            return 1;
        WR32(n->guest - 4, obj);         /* o_Class: the true class */
        n->fmt = MMFC_AUDIO_INT16;
        n->chans = 2;
        n->rate = 44100;
        set_tags(m, n, RD32(msg + 4));
        if (rg_log(m))
            qrx_mos_log(m, "Reggae: object 0x%08x of the program's class 0x%08x", n->guest, obj);
        *ret = n->guest;
        return 1;
    }
    if (!o)
        return 0;
    *ret = 0;
    if (!qrx_mos_valid(m, msg, 16))
        return 1;
    id = RD32(msg);
    a1 = RD32(msg + 4);
    a2 = RD32(msg + 8);
    a3 = RD32(msg + 12);
    if (rg_log(m) && id != MMM_Pull)
        qrx_mos_log(m, "Reggae: DoMethod(0x%08x, %08x %08x %08x %08x)", obj, id, a1, a2, a3);
    switch (id) {
    case MMM_Pull: {
        uint64_t n;
        if (!qrx_mos_valid(m, a2, a3))
            return 1;
        n = rg_pull(m, o, m->mem + a2, a3);
        if (!n)
            o->err = MMERR_END_OF_DATA;
        *ret = (uint32_t)n;
        return 1;
    }
    case MMM_GetPort:
    case MMM_GetPortFwd:
        *ret = (uint32_t)get_attr(m, o, a2, a3);
        return 1;
    case MMM_SetPort:
    case MMM_SetPortFwd:
        *ret = (uint32_t)set_attr(o, a2, a3);
        return 1;
    case MMM_Seek: {
        uint64_t pos = 0;
        uint32_t ch = 1, rate = 0;
        uint64_t fr = 0;
        if (a3 && qrx_mos_valid(m, a3, 8))
            pos = (uint64_t)RD32(a3) << 32 | RD32(a3 + 4);
        if (a2 == MMM_SEEK_TIME && rg_info(o, &ch, &rate, &fr))
            pos = pos * rate / 1000000u;
        *ret = (uint32_t)rg_seek(o, pos);
        return 1;
    }
    case MMM_Play:
        if (o->kind == K_OUT && o->src) {
            rg_maybe_playing = 1;
            if (o->paused)
                o->paused = 0;
            else if (!o->playing) {
                o->playing = 1;
                rg_maybe_playing = 1;
                o->have = 0;
                o->frac = 0;
                o->t0 = qrx_mos_now_ms();
                o->sent = 0;
            }
            *ret = 1;
            if (o->src->kind != K_CUST)   /* (the program's source is pulled by the scheduler, not
                                           * inside its own DoMethod) */
                qrx_mos_reggae_pump(m);
        }
        return 1;
    case MMM_Pause:
        if (o->kind == K_OUT && o->playing)
            o->paused = 1;
        *ret = 1;
        return 1;
    case MMM_Stop:
        if (o->kind == K_OUT && (o->playing || o->paused))
            out_end(m, o);
        *ret = 1;
        return 1;
    case MMM_Sound_SignalAtEnd:
        o->sig_task = a1;
        o->sig_bits = a2 < 32 ? 1u << a2 : 0;
        *ret = 1;
        return 1;
    case MMM_Setup:
        *ret = 1;
        return 1;
    case MMA_Dummy + 77u:
        /* MMM_AddPort(port, tags): a custom class's OM_NEW makes its ports (MMA_Port_Type,
         * MMA_Port_Format...); our objects have their port 0 already */
        if (a2 && qrx_mos_valid(m, a2, 8))
            set_tags(m, o, a2);
        *ret = 1;
        return 1;
    case OM_GET:
        if (rg_log(m))
            qrx_mos_log(m, "Reggae: OM_GET(0x%08x, %08x)", o->guest, a1);
        *ret = (uint32_t)get_attr(m, o, a1, a2);
        return 1;
    case OM_SET:
    case OM_UPDATE:
        set_tags(m, o, a1);
        return 1;
    case OM_DISPOSE:
        rg_free(m, o);
        return 1;
    }
    return 1;
}

/* ---------------------------------------------------------------- multimedia.class */

/* -36 MediaLog(base, level, cl, fun, event, ...) */
static uint32_t mm_log(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

/* -42 MediaConnectTagList(base, obj1, port1, obj2, port2, tags) */
static uint32_t mm_connect(qrx_mos_t *m)
{
    rg_obj_t *a = rg_find(QRX_R(4)), *b = rg_find(QRX_R(6));
    if (!a || !b || a == b)
        return 0;
    b->src = a;
    if (a->kind == K_CUST) {
        a->fmt = cust_port(m, a, MMA_Port_Format, MMFC_AUDIO_INT16);
        a->chans = cust_port(m, a, MMA_Sound_Channels, 2);
        a->rate = cust_port(m, a, MMA_Sound_SampleRate, 44100);
        if (rg_log(m))
            qrx_mos_log(m, "Reggae: source 0x%08x: format %08x, %u channels, %u Hz", a->guest, a->fmt, a->chans, a->rate);
    }
    if (b->kind == K_OUT) {
        uint32_t ch = 1, rate = 8000;
        uint64_t fr;
        if (rg_info(a, &ch, &rate, &fr))
            b->chans = ch, b->rate = rate;
    }
    if (rg_log(m))
        qrx_mos_log(m, "Reggae: connect 0x%08x/%u -> 0x%08x/%u", a->guest, QRX_R(5), b->guest, QRX_R(7));
    return 1;
}

/* -48 MediaNewObjectTagList(base, tags): the sound decoded, behind one output port */
static uint32_t mm_newobject(qrx_mos_t *m)
{
    uint32_t tags = QRX_R(4), errp = tag_data(m, tags, MMA_ErrorCode, 0), err = 0;
    uint32_t stream = tag_data(m, tags, MMA_Stream, 0), name = tag_data(m, tags, MMA_StreamName, 0);
    uint32_t type = tag_data(m, tags, MMA_StreamType, 0), handle = tag_data(m, tags, MMA_StreamHandle, 0);
    rg_obj_t *s = NULL, *o = NULL;
    uint8_t *data = NULL;
    uint64_t len = 0;
    int own = 0;
    char cls[64] = "file.stream";
    if (type)
        qrx_mos_str(m, type, cls, sizeof(cls));
    if (stream)
        s = rg_find(stream);
    if (s && s->kind == K_FILE) {
        data = s->data;
        len = s->len;
    } else if (s && s->kind == K_MEM) {
        data = qrx_mos_valid(m, s->addr, (uint32_t)s->len) ? m->mem + s->addr : NULL;
        len = s->len;
    } else if (!stream && class_kind(cls) == K_FILE && name) {
        data = load_file(m, name, &len);
        own = 1;
        if (!data)
            err = MMERR_NO_STREAM;
    } else if (!stream && class_kind(cls) == K_MEM && handle) {
        uint32_t l = tag_data(m, tags, MMA_StreamLength, 0);
        len = l && qrx_mos_valid(m, l, 8) ? ((uint64_t)RD32(l) << 32 | RD32(l + 4)) : 0;
        data = len && qrx_mos_valid(m, handle, (uint32_t)len) ? m->mem + handle : NULL;
        if (!data)
            err = MMERR_NO_STREAM;
    } else {
        err = stream || name || handle ? MMERR_NO_STREAM_CLASS : MMERR_NO_STREAM;
    }
    if (data && (o = rg_make(m, K_SOUND)) != NULL && !decode(o, data, len)) {
        rg_free(m, o);
        o = NULL;
        err = MMERR_NOT_RECOGNIZED;
    }
    if (own)
        free(data);
    if (rg_log(m)) {
        char n[256] = "";
        if (name)
            qrx_mos_str(m, name, n, sizeof(n));
        if (o)
            qrx_mos_log(m, "Reggae: MediaNewObject(\"%s\") -> 0x%08x: %u ch, %u Hz, %llu frames",
                        n, o->guest, o->chans, o->rate, (unsigned long long)o->frames);
        else
            qrx_mos_log(m, "Reggae: MediaNewObject(\"%s\") failed, error %u", n, err);
    }
    if (errp && qrx_mos_valid(m, errp, 4))
        WR32(errp, o ? 0 : err);
    return o ? o->guest : 0;
}

/* -54 MediaFindClassTagList: no class database */
static uint32_t mm_findclass(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

/* -60 MediaGetClassAttr(base, clname, attr, storage) */
static uint32_t mm_getclassattr(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

/* -66 MediaAllocVec(base, size), -72 MediaFreeVec(base, mem) */
static uint32_t mm_allocvec(qrx_mos_t *m)
{
    return qrx_mos_alloc(m, QRX_R(4) ? QRX_R(4) : 1, 0);
}

static uint32_t mm_freevec(qrx_mos_t *m)
{
    if (QRX_R(4))
        qrx_mos_dealloc(m, QRX_R(4));
    return 0;
}

/* -78 MediaSetLogLevel(base, level): the old level */
static uint32_t mm_setloglevel(qrx_mos_t *m)
{
    (void)m;
    return 0;
}

static const qrx_mos_func_t mm_funcs[] = {
    { -36, "MediaLog", mm_log, 1 },
    { -42, "MediaConnectTagList", mm_connect, 1 },
    { -48, "MediaNewObjectTagList", mm_newobject, 1 },
    { -54, "MediaFindClassTagList", mm_findclass, 1 },
    { -60, "MediaGetClassAttr", mm_getclassattr, 1 },
    { -66, "MediaAllocVec", mm_allocvec, 1 },
    { -72, "MediaFreeVec", mm_freevec, 1 },
    { -78, "MediaSetLogLevel", mm_setloglevel, 1 },
    { -600, "", 0, 0 },
};

const qrx_mos_libdef_t qrx_mos_multimedia_lib = {
    "multimedia.class", 53, 0, 256, mm_funcs, sizeof(mm_funcs) / sizeof(mm_funcs[0])
};

/* the classes the program opens as libraries (their objects come from NewObjectA) */
static const qrx_mos_func_t cls_funcs[] = { { -60, "", 0, 0 } };
const qrx_mos_libdef_t qrx_mos_reggae_audio_output_lib = { "audio.output", 53, 0, 256, cls_funcs, 1 };
const qrx_mos_libdef_t qrx_mos_reggae_memory_stream_lib = { "memory.stream", 53, 0, 256, cls_funcs, 1 };
const qrx_mos_libdef_t qrx_mos_reggae_file_stream_lib = { "file.stream", 53, 0, 256, cls_funcs, 1 };
const qrx_mos_libdef_t qrx_mos_reggae_rawaudio_lib = { "rawaudio.filter", 53, 0, 256, cls_funcs, 1 };
/* rawvideo.filter and file.output: open as libraries (MorphUAE needs them at start for its video
 * recording); NewObjectA of them gives no object, so recording is not there */
const qrx_mos_libdef_t qrx_mos_reggae_rawvideo_lib = { "rawvideo.filter", 53, 0, 256, cls_funcs, 1 };
const qrx_mos_libdef_t qrx_mos_reggae_file_output_lib = { "file.output", 53, 0, 256, cls_funcs, 1 };

void qrx_mos_reggae_cleanup(qrx_mos_t *m)
{
    int i;
    for (i = 0; i < MAX_RG; i++)
        if (objs[i]) {
            free(objs[i]->pcm);
            free(objs[i]->data);
            free(objs[i]);
            objs[i] = NULL;
        }
    rg_class = 0;
    (void)m;
}
