/* Service 16: video encoding on the host with libavcodec. See qrx_hostenc.h.
 * Built only with QRX_HOSTENC (libavcodec found); otherwise the service is absent and the guest
 * encodes on its own cores. */
#include "qrx_hostenc.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void put_be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static uint64_t be64w(const uint8_t *p) { return (uint64_t)be32(p) << 32 | be32(p + 4); }
static void put_be64w(uint8_t *p, uint64_t v) { put_be32(p, (uint32_t)(v >> 32)); put_be32(p + 4, (uint32_t)v); }
#define W(i) (q + 4 * (i))

#ifndef QRX_HOSTENC

int qrx_hostenc_available(void) { return 0; }
void qrx_hostenc_call(uint8_t *ram, uint64_t ram_size, uint8_t *q)
{
    (void)ram; (void)ram_size;
    put_be32(W(16), be32(W(3)) == QRX_HOSTENC_OP_ENCODE ? 0xFFFFFFFFu : 0);
}

#else

#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>

#define MAX_ENC 8
typedef struct {
    AVCodecContext *ctx;
    AVFrame *frame;
    AVPacket *pkt;
    int64_t pts_base;
} Enc;
static Enc encs[MAX_ENC];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

/* the encoders in the order tried: hardware first, then x264, then whatever libavcodec has */
static const char *const h264_names[] = {
#ifdef __APPLE__
    "h264_videotoolbox",
#endif
    "h264_v4l2m2m", "libx264", "libopenh264", NULL,
};

int qrx_hostenc_available(void)
{
    for (int i = 0; h264_names[i]; i++)
        if (avcodec_find_encoder_by_name(h264_names[i])) return 1;
    return avcodec_find_encoder(AV_CODEC_ID_H264) != NULL;
}

static const char *const x264_presets[] = {"ultrafast", "superfast", "veryfast", "faster", "fast",
                                           "medium", "slow", "slower", "veryslow", "placebo"};

static AVCodecContext *try_open(const AVCodec *codec, const uint8_t *q)
{
    AVCodecContext *c = avcodec_alloc_context3(codec);
    if (!c) return NULL;
    uint32_t w = be32(W(5)), h = be32(W(6)), num = be32(W(7)), den = be32(W(8)), kbps = be32(W(9));
    uint32_t keyint = be32(W(10)), rc = be32(W(11)), crf = be32(W(12)), preset = be32(W(13));
    if (!num) num = 30;
    if (!den) den = 1;
    c->width = (int)w;
    c->height = (int)h;
    c->time_base = (AVRational){(int)den, (int)num};
    c->framerate = (AVRational){(int)num, (int)den};
    c->pix_fmt = AV_PIX_FMT_NV12;
    c->gop_size = keyint ? (int)keyint : (int)(2 * num / den);
    c->max_b_frames = 0;
    c->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    c->thread_count = 0;
    if (rc != 2) {
        c->bit_rate = (int64_t)kbps * 1000;
        if (rc == 0) {
            c->rc_max_rate = c->bit_rate;
            c->rc_buffer_size = (int)c->bit_rate;
        }
    }
    if (!strcmp(codec->name, "libx264")) {
        av_opt_set(c->priv_data, "preset", x264_presets[preset < 10 ? preset : 2], 0);
        av_opt_set(c->priv_data, "tune", "zerolatency", 0);
        if (rc == 2) av_opt_set_int(c->priv_data, "crf", crf ? crf : 23, 0);
        if (rc == 0) av_opt_set(c->priv_data, "nal-hrd", "cbr", 0);
    } else if (!strcmp(codec->name, "h264_videotoolbox")) {
        av_opt_set_int(c->priv_data, "realtime", 1, 0);
    }
    if (avcodec_open2(c, codec, NULL) < 0) {
        avcodec_free_context(&c);
        return NULL;
    }
    return c;
}

static void op_open(uint8_t *q)
{
    put_be32(W(16), 0);
    if (be32(W(4)) != 1) return;                 /* only H.264 */
    uint32_t w = be32(W(5)), h = be32(W(6));
    if (w < 16 || h < 16 || w > 8192 || h > 8192 || (w & 1) || (h & 1)) return;
    AVCodecContext *c = NULL;
    for (int i = 0; h264_names[i] && !c; i++) {
        const AVCodec *codec = avcodec_find_encoder_by_name(h264_names[i]);
        if (codec) c = try_open(codec, q);
    }
    if (!c) {
        const AVCodec *codec = avcodec_find_encoder(AV_CODEC_ID_H264);
        if (codec) c = try_open(codec, q);
    }
    if (!c) return;
    pthread_mutex_lock(&lock);
    int slot = -1;
    for (int i = 0; i < MAX_ENC; i++) if (!encs[i].ctx) { slot = i; break; }
    if (slot >= 0) {
        encs[slot].ctx = c;
        encs[slot].frame = av_frame_alloc();
        encs[slot].pkt = av_packet_alloc();
        encs[slot].frame->format = AV_PIX_FMT_NV12;
        encs[slot].frame->width = c->width;
        encs[slot].frame->height = c->height;
    }
    pthread_mutex_unlock(&lock);
    if (slot < 0) { avcodec_free_context(&c); return; }
    put_be32(W(16), (uint32_t)slot + 1);
    char name[28];                                /* words 17..23 */
    snprintf(name, sizeof name, "%s", c->codec->name);
    memcpy(W(17), name, sizeof name);
}

static Enc *handle(const uint8_t *q)
{
    uint32_t h = be32(W(4));
    return h >= 1 && h <= MAX_ENC && encs[h - 1].ctx ? &encs[h - 1] : NULL;
}

static int in_ram(uint64_t addr, uint64_t len, uint64_t ram_size) { return addr < ram_size && len <= ram_size - addr; }

static void op_encode(uint8_t *ram, uint64_t ram_size, uint8_t *q)
{
    Enc *e = handle(q);
    uint64_t y = be64w(W(5)), uv = be64w(W(8)), out = be64w(W(14));
    uint32_t ys = be32(W(7)), uvs = be32(W(10)), flags = be32(W(13)), cap = be32(W(16));
    put_be32(W(16), 0xFFFFFFFFu);
    put_be32(W(17), 0);
    if (!e || !in_ram(out, cap, ram_size)) return;
    AVCodecContext *c = e->ctx;
    int ret;
    if (flags & 2) {
        ret = avcodec_send_frame(c, NULL);
    } else {
        if (!in_ram(y, (uint64_t)ys * c->height, ram_size) || !in_ram(uv, (uint64_t)uvs * (c->height / 2), ram_size))
            return;
        AVFrame *f = e->frame;
        /* the planes stay in guest RAM: the encoder reads them where they are */
        f->data[0] = ram + y;
        f->linesize[0] = (int)ys;
        f->data[1] = ram + uv;
        f->linesize[1] = (int)uvs;
        f->pts = (int64_t)be64w(W(11));
        f->pict_type = (flags & 1) ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
#if LIBAVUTIL_VERSION_MAJOR >= 58
        if (flags & 1) f->flags |= AV_FRAME_FLAG_KEY; else f->flags &= ~AV_FRAME_FLAG_KEY;
#endif
        ret = avcodec_send_frame(c, f);
        f->data[0] = f->data[1] = NULL;
    }
    if (ret < 0 && ret != AVERROR_EOF && ret != AVERROR(EAGAIN)) return;
    ret = avcodec_receive_packet(c, e->pkt);
    if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) { put_be32(W(16), 0); return; }
    if (ret < 0) return;
    if ((uint32_t)e->pkt->size <= cap) {
        memcpy(ram + out, e->pkt->data, (size_t)e->pkt->size);
        put_be32(W(16), (uint32_t)e->pkt->size);
        put_be32(W(17), (e->pkt->flags & AV_PKT_FLAG_KEY) ? 1 : 0);
        put_be64w(W(18), (uint64_t)e->pkt->pts);
        put_be64w(W(20), (uint64_t)e->pkt->dts);
    }
    av_packet_unref(e->pkt);
}

static void op_header(uint8_t *ram, uint64_t ram_size, uint8_t *q)
{
    Enc *e = handle(q);
    uint64_t out = be64w(W(5));
    uint32_t cap = be32(W(7));
    put_be32(W(16), 0);
    if (!e || !in_ram(out, cap, ram_size) || !e->ctx->extradata || (uint32_t)e->ctx->extradata_size > cap) return;
    memcpy(ram + out, e->ctx->extradata, (size_t)e->ctx->extradata_size);
    put_be32(W(16), (uint32_t)e->ctx->extradata_size);
}

static void op_close(uint8_t *q)
{
    Enc *e = handle(q);
    if (!e) return;
    pthread_mutex_lock(&lock);
    avcodec_free_context(&e->ctx);
    av_frame_free(&e->frame);
    av_packet_free(&e->pkt);
    memset(e, 0, sizeof *e);
    pthread_mutex_unlock(&lock);
}

void qrx_hostenc_call(uint8_t *ram, uint64_t ram_size, uint8_t *q)
{
    switch (be32(W(3))) {
    case QRX_HOSTENC_OP_INFO:
        put_be32(W(16), 1);
        put_be32(W(17), qrx_hostenc_available() ? 1 : 0);
        break;
    case QRX_HOSTENC_OP_OPEN: op_open(q); break;
    case QRX_HOSTENC_OP_ENCODE: op_encode(ram, ram_size, q); break;
    case QRX_HOSTENC_OP_HEADER: op_header(ram, ram_size, q); break;
    case QRX_HOSTENC_OP_CLOSE: op_close(q); break;
    default: break;
    }
}

#endif
