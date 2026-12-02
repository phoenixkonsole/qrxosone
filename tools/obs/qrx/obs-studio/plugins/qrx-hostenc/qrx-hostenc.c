/******************************************************************************
    H.264 encoded by the host: board service 16 of the 68100EC64 (QRX OS One 64)
    Copyright (C) 2026 QRX OS One

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    x264 without SIMD on the 68100EC64 manages about 2 frames per second at 640 x 480 per core. The
    host encodes instead (upstream/armithlon/2.6/engine/full68k/qrx_hostenc.c: libavcodec with a
    hardware encoder where there is one, else libx264 with SIMD). OBS converts each frame to NV12 on
    the GPU and reads it back; this encoder hands the planes' addresses to the board, the host reads
    them straight from guest RAM and writes the packet back. Low latency: one packet per frame, no
    B-frames; SPS and PPS as the extra data (Annex B), as obs-x264 gives them.
******************************************************************************/

#include <obs-module.h>
#include <util/platform.h>
#include <util/dstr.h>
#include <string.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("qrx-hostenc", "en-US")

#define BOARD_Q(off) (*(volatile uint64_t *)(0xFFFFFFFF00000000UL + (off)))
#define BOARD_L(off) (*(volatile uint32_t *)(0xFFFFFFFF00000000UL + (off)))
#define BOARD_MAGIC 0x5152584543363442UL
#define FEATURE_HOSTENC 64u
#define SVC 16u
enum { OP_INFO = 1, OP_OPEN, OP_ENCODE, OP_HEADER, OP_CLOSE };

#define do_log(level, format, ...) blog(level, "[qrx-hostenc: '%s'] " format, obs_encoder_get_name(e->encoder), ##__VA_ARGS__)

struct qrx_henc {
	obs_encoder_t *encoder;
	uint32_t handle;
	uint32_t block[24] __attribute__((aligned(16)));
	uint8_t *packet;
	size_t packet_cap;
	uint8_t header[512];
	size_t header_size;
	uint32_t width, height;
};

static bool host_has_encoder(void)
{
	return BOARD_Q(0) == BOARD_MAGIC && (BOARD_L(0x408) & FEATURE_HOSTENC) != 0;
}

/* the request block is guest memory in big-endian words, which this machine's own words are */
static void call(struct qrx_henc *e, uint32_t op)
{
	e->block[0] = SVC;
	e->block[3] = op;
	__asm__ volatile("" ::: "memory");
	BOARD_Q(0x400) = (uint64_t)(uintptr_t)e->block;
	__asm__ volatile("" ::: "memory");
}

static void put64(uint32_t *w, uint64_t v)
{
	w[0] = (uint32_t)(v >> 32);
	w[1] = (uint32_t)v;
}

static const char *qrx_henc_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("QRXHostH264");
}

static void qrx_henc_defaults(obs_data_t *s)
{
	obs_data_set_default_int(s, "bitrate", 2500);
	obs_data_set_default_string(s, "rate_control", "CBR");
	obs_data_set_default_int(s, "crf", 23);
	obs_data_set_default_int(s, "keyint_sec", 2);
	obs_data_set_default_int(s, "preset", 2); /* veryfast for the host's x264 */
}

static obs_properties_t *qrx_henc_properties(void *unused)
{
	UNUSED_PARAMETER(unused);
	obs_properties_t *props = obs_properties_create();
	obs_property_t *p = obs_properties_add_list(props, "rate_control", obs_module_text("RateControl"),
						    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(p, "CBR", "CBR");
	obs_property_list_add_string(p, "VBR", "VBR");
	obs_property_list_add_string(p, "CRF", "CRF");
	p = obs_properties_add_int(props, "bitrate", obs_module_text("Bitrate"), 50, 100000, 50);
	obs_property_int_set_suffix(p, " Kbps");
	obs_properties_add_int(props, "crf", obs_module_text("CRF"), 0, 51, 1);
	obs_properties_add_int(props, "keyint_sec", obs_module_text("KeyframeIntervalSec"), 0, 20, 1);
	p = obs_properties_add_list(props, "preset", obs_module_text("Preset"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	static const char *const names[] = {"ultrafast", "superfast", "veryfast", "faster", "fast", "medium", "slow"};
	for (int i = 0; i < 7; i++)
		obs_property_list_add_int(p, names[i], i);
	return props;
}

static void qrx_henc_destroy(void *data)
{
	struct qrx_henc *e = data;
	if (e->handle) {
		memset(e->block, 0, sizeof e->block);
		e->block[4] = e->handle;
		call(e, OP_CLOSE);
	}
	bfree(e->packet);
	bfree(e);
}

static void *qrx_henc_create(obs_data_t *settings, obs_encoder_t *encoder)
{
	struct qrx_henc *e = bzalloc(sizeof(struct qrx_henc));
	e->encoder = encoder;
	video_t *video = obs_encoder_video(encoder);
	const struct video_output_info *voi = video_output_get_info(video);
	e->width = obs_encoder_get_width(encoder);
	e->height = obs_encoder_get_height(encoder);

	const char *rc = obs_data_get_string(settings, "rate_control");
	int keyint_sec = (int)obs_data_get_int(settings, "keyint_sec");
	uint32_t fps_num = voi->fps_num, fps_den = voi->fps_den;

	memset(e->block, 0, sizeof e->block);
	e->block[4] = 1; /* H.264 */
	e->block[5] = e->width;
	e->block[6] = e->height;
	e->block[7] = fps_num;
	e->block[8] = fps_den;
	e->block[9] = (uint32_t)obs_data_get_int(settings, "bitrate");
	e->block[10] = keyint_sec > 0 ? (uint32_t)(keyint_sec * fps_num / (fps_den ? fps_den : 1)) : 0;
	e->block[11] = !astrcmpi(rc, "VBR") ? 1 : !astrcmpi(rc, "CRF") ? 2 : 0;
	e->block[12] = (uint32_t)obs_data_get_int(settings, "crf");
	e->block[13] = (uint32_t)obs_data_get_int(settings, "preset");
	call(e, OP_OPEN);
	e->handle = e->block[16];
	if (!e->handle) {
		blog(LOG_WARNING, "[qrx-hostenc] the host could not open an H.264 encoder for %ux%u", e->width,
		     e->height);
		bfree(e);
		return NULL;
	}
	char name[29];
	memcpy(name, &e->block[17], 28);
	name[28] = 0;
	do_log(LOG_INFO, "host encoder %s, %ux%u, %u/%u fps, %s %u kbps", name, e->width, e->height, fps_num, fps_den,
	       rc, e->block[9]);

	/* a packet can be large for a keyframe: room for an uncompressed frame */
	e->packet_cap = (size_t)e->width * e->height * 3 / 2 + 65536;
	e->packet = bmalloc(e->packet_cap);

	memset(e->block, 0, sizeof e->block);
	e->block[4] = e->handle;
	put64(&e->block[5], (uint64_t)(uintptr_t)e->header);
	e->block[7] = sizeof e->header;
	call(e, OP_HEADER);
	e->header_size = e->block[16];
	return e;
}

static bool qrx_henc_encode(void *data, struct encoder_frame *frame, struct encoder_packet *packet,
			    bool *received_packet)
{
	struct qrx_henc *e = data;
	memset(e->block, 0, sizeof e->block);
	e->block[4] = e->handle;
	put64(&e->block[5], (uint64_t)(uintptr_t)frame->data[0]);
	e->block[7] = frame->linesize[0];
	put64(&e->block[8], (uint64_t)(uintptr_t)frame->data[1]);
	e->block[10] = frame->linesize[1];
	put64(&e->block[11], (uint64_t)frame->pts);
	e->block[13] = 0;
	put64(&e->block[14], (uint64_t)(uintptr_t)e->packet);
	e->block[16] = (uint32_t)e->packet_cap;
	call(e, OP_ENCODE);

	uint32_t bytes = e->block[16];
	if (bytes == 0xFFFFFFFFu) {
		do_log(LOG_ERROR, "the host failed to encode a frame");
		return false;
	}
	*received_packet = bytes != 0;
	if (!bytes)
		return true;
	packet->data = e->packet;
	packet->size = bytes;
	packet->type = OBS_ENCODER_VIDEO;
	packet->keyframe = e->block[17] != 0;
	packet->pts = (int64_t)((uint64_t)e->block[18] << 32 | e->block[19]);
	packet->dts = (int64_t)((uint64_t)e->block[20] << 32 | e->block[21]);
	return true;
}

static bool qrx_henc_extra_data(void *data, uint8_t **extra_data, size_t *size)
{
	struct qrx_henc *e = data;
	if (!e->header_size)
		return false;
	*extra_data = e->header;
	*size = e->header_size;
	return true;
}

static void qrx_henc_video_info(void *data, struct video_scale_info *info)
{
	UNUSED_PARAMETER(data);
	info->format = VIDEO_FORMAT_NV12;
}

static struct obs_encoder_info qrx_host_h264 = {
	.id = "qrx_host_h264",
	.type = OBS_ENCODER_VIDEO,
	.codec = "h264",
	.get_name = qrx_henc_name,
	.create = qrx_henc_create,
	.destroy = qrx_henc_destroy,
	.encode = qrx_henc_encode,
	.get_defaults = qrx_henc_defaults,
	.get_properties = qrx_henc_properties,
	.get_extra_data = qrx_henc_extra_data,
	.get_video_info = qrx_henc_video_info,
};

MODULE_EXPORT const char *obs_module_description(void)
{
	return "H.264 encoded by the host of QRX OS One 64";
}

bool obs_module_load(void)
{
	if (!host_has_encoder()) {
		blog(LOG_INFO, "[qrx-hostenc] the board has no host video encoder (an engine without libavcodec)");
		return true;
	}
	obs_register_encoder(&qrx_host_h264);
	blog(LOG_INFO, "[qrx-hostenc] H.264 on the host is available");
	return true;
}
