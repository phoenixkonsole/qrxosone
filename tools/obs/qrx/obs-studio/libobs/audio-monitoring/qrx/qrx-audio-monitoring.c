/******************************************************************************
    Audio monitoring on QRX OS One 64: the 68100EC64 board's sound ring
    Copyright (C) 2026 QRX OS One

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    The board plays one stream (48 kHz stereo, a frame is the big-endian word left << 16 | right,
    util/qrx-board.h). Every monitored source is resampled to 16-bit stereo at the board's rate by
    libobs' resampler and added into one mixing ring at its own write position; what every active
    monitor has written goes to the board, saturated to 16 bits. A monitor that sent nothing for
    200 ms does not hold the others back. At most QRX_MON_LATENCY_MS are queued at the host, so
    turning monitoring off is heard at once.
******************************************************************************/

#include <obs-internal.h>
#include <util/qrx-board.h>
#include <util/platform.h>

#define blog(level, msg, ...) blog(level, "qrx-monitor: " msg, ##__VA_ARGS__)

#define MIX_FRAMES 16384u /* power of two; 340 ms at 48 kHz */
#define QRX_MON_LATENCY_MS 60
#define QRX_MON_IDLE_NS 200000000ULL

struct audio_monitor {
	obs_source_t *source;
	audio_resampler_t *resampler;
	uint64_t pos;     /* absolute frame where the next sample goes */
	uint64_t last_ns; /* when data came last */
	bool started;
	bool ignore;
	pthread_mutex_t playback_mutex;
};

static struct {
	pthread_mutex_t lock;
	bool init;
	int32_t mix[MIX_FRAMES][2];
	uint32_t out[MIX_FRAMES];
	uint64_t flushed; /* frames handed to the board */
	uint32_t rate;
	/* the monitors that mix (own list: the audio callback must not take obs' monitoring mutex,
	 * which audio_monitor_reset holds while it removes callbacks) */
	struct audio_monitor *mons[64];
	size_t nmons;
} qm = {.lock = PTHREAD_MUTEX_INITIALIZER};

bool obs_audio_monitoring_available(void)
{
	return qrx_board_present();
}

void obs_enum_audio_monitoring_devices(obs_enum_audio_device_cb cb, void *data)
{
	if (qrx_board_present())
		cb(data, "QRX OS One 64 (68100EC64 board)", "qrx-board");
}

bool devices_match(const char *id1, const char *id2)
{
	if (!id1 || !id2)
		return false;
	/* "default" is the board, the only device */
	bool d1 = strcmp(id1, "default") == 0 || strcmp(id1, "qrx-board") == 0;
	bool d2 = strcmp(id2, "default") == 0 || strcmp(id2, "qrx-board") == 0;
	return d1 && d2;
}

static inline int16_t sat16(int32_t v)
{
	return v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)v;
}

/* qm.lock held: hands frames [flushed, upto) to the board */
static void flush_to(uint64_t upto)
{
	while (qm.flushed < upto) {
		uint64_t f = qm.flushed;
		unsigned idx = (unsigned)(f & (MIX_FRAMES - 1));
		unsigned n = (unsigned)(upto - f);
		if (n > MIX_FRAMES - idx)
			n = MIX_FRAMES - idx;
		unsigned queued = QRX_BOARD_L(QRX_SND_QUEUED);
		unsigned room = queued < QRX_SND_RING - 4096 ? QRX_SND_RING - 4096 - queued : 0;
		if (n > room)
			n = room;
		if (n == 0) /* the host plays behind: drop instead of blocking the audio thread */
		{
			for (uint64_t g = f; g < upto; g++)
				qm.mix[g & (MIX_FRAMES - 1)][0] = qm.mix[g & (MIX_FRAMES - 1)][1] = 0;
			qm.flushed = upto;
			return;
		}
		for (unsigned i = 0; i < n; i++) {
			int32_t *m = qm.mix[idx + i];
			qm.out[idx + i] = (uint32_t)(uint16_t)sat16(m[0]) << 16 | (uint16_t)sat16(m[1]);
			m[0] = m[1] = 0;
		}
		QRX_BOARD_Q(QRX_SND_ADDR) = (uint64_t)(uintptr_t)&qm.out[idx];
		QRX_BOARD_L(QRX_SND_COUNT) = n;
		QRX_BOARD_L(QRX_SND_QUEUE) = 1;
		unsigned took = QRX_BOARD_L(QRX_SND_QUEUE);
		if (took > n)
			took = n;
		qm.flushed += took ? took : n;
	}
}

/* qm.lock held: the smallest write position of the monitors that are sending */
static uint64_t common_position(uint64_t now)
{
	uint64_t min = UINT64_MAX;
	for (size_t i = 0; i < qm.nmons; i++) {
		struct audio_monitor *m = qm.mons[i];
		if (!m->started || now - m->last_ns > QRX_MON_IDLE_NS)
			continue;
		if (m->pos < min)
			min = m->pos;
	}
	return min;
}

static void on_audio_playback(void *param, obs_source_t *source, const struct audio_data *audio_data, bool muted)
{
	UNUSED_PARAMETER(muted);
	struct audio_monitor *monitor = param;
	uint8_t *res[MAX_AV_PLANES];
	uint32_t frames;
	uint64_t ts_offset;

	if (pthread_mutex_trylock(&monitor->playback_mutex) != 0)
		return;
	if (os_atomic_load_long(&source->activate_refs) == 0)
		goto unlock;
	if (!audio_resampler_resample(monitor->resampler, res, &frames, &ts_offset,
				      (const uint8_t *const *)audio_data->data, (uint32_t)audio_data->frames))
		goto unlock;

	/* the volume as a 16.16 factor: no float per sample */
	int32_t vol = (int32_t)(source->user_volume * 65536.0f);
	const int16_t *s = (const int16_t *)res[0];
	uint64_t now = os_gettime_ns();

	pthread_mutex_lock(&qm.lock);
	uint64_t lead = (uint64_t)qm.rate * QRX_MON_LATENCY_MS / 1000;
	/* a new (or resumed) monitor starts a little ahead of what the board has */
	if (!monitor->started || now - monitor->last_ns > QRX_MON_IDLE_NS || monitor->pos < qm.flushed ||
	    monitor->pos > qm.flushed + MIX_FRAMES - frames) {
		monitor->pos = qm.flushed + lead / 2;
		monitor->started = true;
	}
	monitor->last_ns = now;
	if (frames > MIX_FRAMES / 2)
		frames = MIX_FRAMES / 2;
	for (uint32_t i = 0; i < frames; i++) {
		int32_t *m = qm.mix[(monitor->pos + i) & (MIX_FRAMES - 1)];
		m[0] += (int32_t)(((int64_t)s[2 * i] * vol) >> 16);
		m[1] += (int32_t)(((int64_t)s[2 * i + 1] * vol) >> 16);
	}
	monitor->pos += frames;
	uint64_t upto = common_position(now);
	if (upto != UINT64_MAX && upto > qm.flushed)
		flush_to(upto);
	pthread_mutex_unlock(&qm.lock);

unlock:
	pthread_mutex_unlock(&monitor->playback_mutex);
}

static bool audio_monitor_init(struct audio_monitor *monitor, obs_source_t *source)
{
	pthread_mutex_init_value(&monitor->playback_mutex);
	monitor->source = source;

	const char *id = obs->audio.monitoring_device_id;
	if (!id || !qrx_board_present())
		return false;

	if (source->info.output_flags & OBS_SOURCE_DO_NOT_SELF_MONITOR) {
		obs_data_t *s = obs_source_get_settings(source);
		bool match = devices_match(obs_data_get_string(s, "device_id"), id);
		obs_data_release(s);
		if (match) {
			monitor->ignore = true;
			return true;
		}
	}

	pthread_mutex_lock(&qm.lock);
	if (!qm.init) {
		qm.rate = QRX_BOARD_L(QRX_SND_RATE);
		if (!qm.rate)
			qm.rate = 48000;
		qm.init = true;
	}
	pthread_mutex_unlock(&qm.lock);

	const struct audio_output_info *info = audio_output_get_info(obs->audio.audio);
	struct resample_info from = {.samples_per_sec = info->samples_per_sec,
				     .speakers = info->speakers,
				     .format = AUDIO_FORMAT_FLOAT_PLANAR};
	struct resample_info to = {.samples_per_sec = qm.rate, .speakers = SPEAKERS_STEREO, .format = AUDIO_FORMAT_16BIT};
	monitor->resampler = audio_resampler_create(&to, &from);
	if (!monitor->resampler) {
		blog(LOG_WARNING, "no resampler");
		return false;
	}
	blog(LOG_INFO, "monitoring '%s' on the board (%u Hz)", obs_source_get_name(source), qm.rate);
	return true;
}

static void audio_monitor_init_final(struct audio_monitor *monitor)
{
	if (monitor->ignore)
		return;
	pthread_mutex_lock(&qm.lock);
	if (qm.nmons < sizeof qm.mons / sizeof qm.mons[0])
		qm.mons[qm.nmons++] = monitor;
	pthread_mutex_unlock(&qm.lock);
	obs_source_add_audio_capture_callback(monitor->source, on_audio_playback, monitor);
}

static void audio_monitor_free(struct audio_monitor *monitor)
{
	if (monitor->ignore)
		return;
	if (monitor->source)
		obs_source_remove_audio_capture_callback(monitor->source, on_audio_playback, monitor);
	pthread_mutex_lock(&qm.lock);
	for (size_t i = 0; i < qm.nmons; i++)
		if (qm.mons[i] == monitor) {
			qm.mons[i] = qm.mons[--qm.nmons];
			break;
		}
	pthread_mutex_unlock(&qm.lock);
	audio_resampler_destroy(monitor->resampler);
	monitor->resampler = NULL;
}

struct audio_monitor *audio_monitor_create(obs_source_t *source)
{
	struct audio_monitor monitor = {0};
	struct audio_monitor *out;

	if (!audio_monitor_init(&monitor, source)) {
		audio_monitor_free(&monitor);
		return NULL;
	}
	out = bmemdup(&monitor, sizeof(monitor));
	pthread_mutex_init(&out->playback_mutex, NULL);

	pthread_mutex_lock(&obs->audio.monitoring_mutex);
	da_push_back(obs->audio.monitors, &out);
	pthread_mutex_unlock(&obs->audio.monitoring_mutex);

	audio_monitor_init_final(out);
	return out;
}

void audio_monitor_reset(struct audio_monitor *monitor)
{
	struct audio_monitor new_monitor = {0};
	obs_source_t *source = monitor->source;

	audio_monitor_free(monitor);
	if (audio_monitor_init(&new_monitor, source)) {
		pthread_mutex_t keep = monitor->playback_mutex;
		*monitor = new_monitor;
		monitor->playback_mutex = keep;
		audio_monitor_init_final(monitor);
	} else {
		audio_monitor_free(&new_monitor);
		monitor->ignore = true; /* stays in obs' list, does nothing */
	}
}

void audio_monitor_destroy(struct audio_monitor *monitor)
{
	if (!monitor)
		return;
	audio_monitor_free(monitor);
	pthread_mutex_lock(&obs->audio.monitoring_mutex);
	da_erase_item(obs->audio.monitors, &monitor);
	pthread_mutex_unlock(&obs->audio.monitoring_mutex);
	pthread_mutex_destroy(&monitor->playback_mutex);
	bfree(monitor);
}
