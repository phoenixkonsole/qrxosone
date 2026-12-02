/******************************************************************************
    libobs-opengl on QRX OS One 64 (m68k64-unknown-aros): the 68100EC64 board's OpenGL 3.3 door
    Copyright (C) 2026 QRX OS One

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    OBS draws with the host's GPU: every GL call goes into the command stream of a door context
    (tools/qrxgl68k/guest/qgl3.c, service 13 of the board, an OpenGL 3.3 core context on the host).
    One context for the device; framebuffer 0 is a host framebuffer object that takes the size of
    the swap chain being drawn (QGL3_OP_RESIZE does nothing when the size stays the same).

    A swap chain belongs to a display of the frontend (a preview, a projector). There is no window
    system surface: present reads the frame back (QGL3_OP_READFRAME, A R G B bytes, top row first:
    QImage::Format_RGB32 on this big-endian machine) into the buffer the display hands out with
    gs_window.lock_frame, and gs_window.unlock_frame lets it draw (struct gs_window, graphics.h).
******************************************************************************/

#include "gl-subsystem.h"
#include <glad/glad.h>
#include <qgl3.h>
#include <qgl3_ids.h>
#include <stdlib.h>
#include <string.h>

extern bool qrx_gl_check_errors;

struct gl_windowinfo {
	struct gs_window window;
};

struct gl_platform {
	qgl3_context *ctx;
	uint32_t fb_cx, fb_cy; /* the size framebuffer 0 has now */
};

static void fb_size(struct gl_platform *plat, uint32_t cx, uint32_t cy)
{
	if (!cx)
		cx = 1;
	if (!cy)
		cy = 1;
	if (plat->fb_cx == cx && plat->fb_cy == cy)
		return;
	if (qgl3_resize((int)cx, (int)cy)) {
		plat->fb_cx = cx;
		plat->fb_cy = cy;
	} else {
		blog(LOG_ERROR, "GL door: framebuffer %ux%u refused", cx, cy);
	}
}

struct gl_windowinfo *gl_windowinfo_create(const struct gs_init_data *info)
{
	struct gl_windowinfo *wi = bzalloc(sizeof(struct gl_windowinfo));
	wi->window = info->window;
	return wi;
}

void gl_windowinfo_destroy(struct gl_windowinfo *wi)
{
	bfree(wi);
}

struct gl_platform *gl_platform_create(gs_device_t *device, uint32_t adapter)
{
	UNUSED_PARAMETER(adapter);

	if (!qgl3_available()) {
		blog(LOG_ERROR, "The board has no OpenGL 3.3 door (QRX_EC64_GL3=0, or no 3.3 core context "
				"on the host)");
		return NULL;
	}

	struct gl_platform *plat = bzalloc(sizeof(struct gl_platform));
	plat->ctx = qgl3_create_context(NULL);
	if (!plat->ctx) {
		blog(LOG_ERROR, "GL door: no context");
		bfree(plat);
		return NULL;
	}
	device->plat = plat;
	qgl3_make_current(plat->ctx);
	const char *dbg = getenv("QRX_OBS_GL_DEBUG");
	qrx_gl_check_errors = dbg && *dbg == '1';

	gladLoadGLLoader((GLADloadproc)qgl3_GetProcAddress);
	/* EXT_texture_sRGB_decode is only a texture parameter (no calls). Every OpenGL 3.3 core driver
	 * has it; door engines before 2026-11-29 left it out of the list. */
	if (GLAD_GL_VERSION_3_3 && !GLAD_GL_EXT_texture_sRGB_decode) {
		blog(LOG_INFO, "GL door: assuming EXT_texture_sRGB_decode (older engine)");
		GLAD_GL_EXT_texture_sRGB_decode = 1;
	}
	if (!GLAD_GL_VERSION_3_3) {
		blog(LOG_ERROR, "Failed to load OpenGL entry functions.");
		qgl3_make_current(NULL);
		qgl3_destroy_context(plat->ctx);
		bfree(plat);
		device->plat = NULL;
		return NULL;
	}
	fb_size(plat, 1, 1);
	return plat;
}

void gl_platform_destroy(struct gl_platform *plat)
{
	if (!plat)
		return;
	qgl3_make_current(NULL);
	qgl3_destroy_context(plat->ctx);
	bfree(plat);
}

bool gl_platform_init_swapchain(struct gs_swap_chain *swap)
{
	return swap->wi->window.lock_frame != NULL;
}

void gl_platform_cleanup_swapchain(struct gs_swap_chain *swap)
{
	UNUSED_PARAMETER(swap);
}

void device_enter_context(gs_device_t *device)
{
	qgl3_make_current(device->plat->ctx);
	if (device->cur_swap)
		fb_size(device->plat, device->cur_swap->info.cx, device->cur_swap->info.cy);
}

void device_leave_context(gs_device_t *device)
{
	UNUSED_PARAMETER(device);
	qgl3_make_current(NULL);
}

void *device_get_device_obj(gs_device_t *device)
{
	return device->plat->ctx;
}

void gl_getclientsize(const struct gs_swap_chain *swap, uint32_t *width, uint32_t *height)
{
	*width = swap->info.cx;
	*height = swap->info.cy;
}

void gl_clear_context(gs_device_t *device)
{
	UNUSED_PARAMETER(device);
	qgl3_make_current(NULL);
}

void gl_update(gs_device_t *device)
{
	if (device->cur_swap)
		fb_size(device->plat, device->cur_swap->info.cx, device->cur_swap->info.cy);
}

void device_load_swapchain(gs_device_t *device, gs_swapchain_t *swap)
{
	device->cur_swap = swap;
	if (swap)
		fb_size(device->plat, swap->info.cx, swap->info.cy);
}

bool device_is_present_ready(gs_device_t *device)
{
	UNUSED_PARAMETER(device);
	return true;
}

void device_present(gs_device_t *device)
{
	struct gs_swap_chain *swap = device->cur_swap;
	if (!swap)
		return;
	struct gs_window *w = &swap->wi->window;
	uint32_t cx = swap->info.cx, cy = swap->info.cy, linesize = 0;
	if (!cx || !cy || cx > device->plat->fb_cx || cy > device->plat->fb_cy)
		return;
	void *dst = w->lock_frame(w->param, cx, cy, &linesize);
	if (!dst)
		return;
	qgl3_read_frame(dst, (int)linesize, (int)cx, (int)cy);
	w->unlock_frame(w->param, true);
}

bool device_is_monitor_hdr(gs_device_t *device, void *monitor)
{
	UNUSED_PARAMETER(device);
	UNUSED_PARAMETER(monitor);
	return false;
}

bool device_enum_adapters(gs_device_t *device, bool (*callback)(void *param, const char *name, uint32_t id),
			  void *param)
{
	UNUSED_PARAMETER(device);
	/* the host's GPU behind the door */
	callback(param, "68100EC64 OpenGL 3.3 door", 0);
	return true;
}

/* ---- buffer data without a round trip ----
 * The door's glBufferData/glBufferSubData pass a pointer that the host reads when the stream runs,
 * and the generated stubs run the stream at once (one round trip per call). OBS updates a vertex
 * buffer for nearly every sprite, so that would be a round trip per draw. Here the data (already
 * little endian, as the door wants vertex and index data) goes into an arena, and the call into the
 * stream without running it: the arena is only reused once the stream is empty, that is after it
 * ran. qrx_gl_check_errors: glGetError is a round trip too; gl_success asks only with
 * QRX_OBS_GL_DEBUG=1. */

bool qrx_gl_check_errors = false;

#define QRX_ARENA_SIZE (8u << 20)
static uint8_t *arena;
static size_t arena_used;

static void *arena_get(size_t n)
{
	qgl3_context *c = qgl3_current();
	if (!arena) {
		arena = bmalloc(QRX_ARENA_SIZE);
		arena_used = 0;
	}
	if (c->cur == c->stream)
		arena_used = 0; /* nothing in the stream refers to the arena */
	n = (n + 15) & ~(size_t)15;
	if (n > QRX_ARENA_SIZE)
		return NULL;
	if (arena_used + n > QRX_ARENA_SIZE) {
		qgl3_flush();
		arena_used = 0;
	}
	void *p = arena + arena_used;
	arena_used += n;
	return p;
}

static void copy_le(void *dst, const void *src, size_t size, unsigned elem)
{
	if (elem == 2) {
		const uint16_t *s = src;
		uint16_t *d = dst;
		for (size_t i = 0; i < size / 2; i++)
			d[i] = __builtin_bswap16(s[i]);
	} else if (elem == 4) {
		const uint32_t *s = src;
		uint32_t *d = dst;
		size_t n = size / 4;
		for (size_t i = 0; i < n; i++)
			d[i] = __builtin_bswap32(s[i]);
		memcpy(d + n, s + n, size & 3);
	} else {
		memcpy(dst, src, size);
	}
}

/* glBufferSubData(target, 0, size, data) with data turned little endian element by element */
bool qrx_gl_buffer_upload(GLenum target, const void *data, size_t size, unsigned elem)
{
	void *p = arena_get(size);
	if (!p) {
		void *tmp = bmalloc(size);
		copy_le(tmp, data, size, elem);
		glBufferSubData(target, 0, (GLsizeiptr)size, tmp);
		bfree(tmp);
		return true;
	}
	copy_le(p, data, size, elem);
	uint32_t *q = qgl3_put(8);
	*q++ = ((uint32_t)QGL3_ID_glBufferSubData << 20) | 7u;
	*q++ = (uint32_t)target;
	q = qgl3_64(q, 0);
	q = qgl3_64(q, (unsigned long long)size);
	qgl3_64(q, (unsigned long long)(uintptr_t)p);
	return true;
}

/* glBufferData with the initial data little endian (once per buffer: the round trip is fine) */
void qrx_gl_buffer_data(GLenum target, GLsizeiptr size, const GLvoid *data, GLenum usage, unsigned elem)
{
	if (!data) {
		glBufferData(target, size, NULL, usage);
		return;
	}
	void *tmp = bmalloc((size_t)size);
	copy_le(tmp, data, (size_t)size, elem);
	glBufferData(target, size, tmp, usage);
	bfree(tmp);
}
