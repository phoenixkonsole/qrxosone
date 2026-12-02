/******************************************************************************
    Screen capture of QRX OS One 64 (AROS 64 on the 68100EC64)
    Copyright (C) 2026 QRX OS One

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    The screen's bitmap lies in guest memory (ec64gfx.hidd keeps chunky bitmaps). Each captured
    frame is one upload: LockBitMapTags gives its address, and gs_texture_set_image hands that
    address to the GL door, whose host copies the pixels into the GPU texture. No copy, no
    conversion on the 68100EC64: an ARGB32 bitmap arrives as GS_BGRA with its channels in the wrong
    places, and data/argb.effect sorts them on the GPU. Other pixel formats, and bitmaps that cannot be
    locked, go through ReadPixelArray (RECTFMT_ARGB) into a buffer first.

    The mouse pointer is a sprite of the board, not part of the bitmap; with "Capture cursor" a
    small arrow is drawn at the pointer position.
******************************************************************************/

#include <proto/exec.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/cybergraphics.h>
#include <intuition/screens.h>
#include <intuition/intuitionbase.h>
#include <cybergraphx/cybergraphics.h>

#include <obs-module.h>
#include <util/platform.h>

struct Library *CyberGfxBase;

struct qrx_screen {
	obs_source_t *source;
	gs_texture_t *tex;
	gs_effect_t *effect;
	uint32_t width, height;
	bool argb; /* texture holds A R G B bytes (data/argb.effect) */
	bool show_cursor;
	int frame_skip, frame_count;
	int mouse_x, mouse_y;
	uint8_t *buffer; /* ReadPixelArray path */
	size_t buffer_size;
};

static const char *qrx_screen_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("QRXScreenCapture");
}

static void qrx_screen_update(void *data, obs_data_t *settings)
{
	struct qrx_screen *s = data;
	s->show_cursor = obs_data_get_bool(settings, "show_cursor");
	s->frame_skip = (int)obs_data_get_int(settings, "frame_skip");
	if (s->frame_skip < 1)
		s->frame_skip = 1;
}

static void *qrx_screen_create(obs_data_t *settings, obs_source_t *source)
{
	struct qrx_screen *s = bzalloc(sizeof(struct qrx_screen));
	s->source = source;
	if (!CyberGfxBase)
		CyberGfxBase = OpenLibrary((CONST_STRPTR) "cybergraphics.library", 41);

	char *file = obs_module_file("argb.effect");
	obs_enter_graphics();
	s->effect = gs_effect_create_from_file(file, NULL);
	obs_leave_graphics();
	bfree(file);
	if (!s->effect)
		blog(LOG_WARNING, "qrx-capture: argb.effect not loaded, colours of ARGB screens will be off");

	qrx_screen_update(s, settings);
	return s;
}

static void qrx_screen_destroy(void *data)
{
	struct qrx_screen *s = data;
	obs_enter_graphics();
	gs_texture_destroy(s->tex);
	gs_effect_destroy(s->effect);
	obs_leave_graphics();
	bfree(s->buffer);
	bfree(s);
}

static void qrx_screen_defaults(obs_data_t *settings)
{
	obs_data_set_default_bool(settings, "show_cursor", true);
	obs_data_set_default_int(settings, "frame_skip", 1);
}

static obs_properties_t *qrx_screen_properties(void *unused)
{
	UNUSED_PARAMETER(unused);
	obs_properties_t *props = obs_properties_create();
	obs_properties_add_bool(props, "show_cursor", obs_module_text("ShowCursor"));
	obs_properties_add_int(props, "frame_skip", obs_module_text("FrameSkip"), 1, 10, 1);
	return props;
}

static bool ensure_texture(struct qrx_screen *s, uint32_t w, uint32_t h)
{
	if (s->tex && s->width == w && s->height == h)
		return true;
	gs_texture_destroy(s->tex);
	s->tex = gs_texture_create(w, h, GS_BGRA, 1, NULL, GS_DYNAMIC);
	s->width = w;
	s->height = h;
	return s->tex != NULL;
}

static void capture(struct qrx_screen *s)
{
	struct Screen *scr = LockPubScreen(NULL);
	if (!scr)
		return;
	uint32_t w = (uint32_t)scr->Width, h = (uint32_t)scr->Height;
	s->mouse_x = scr->MouseX;
	s->mouse_y = scr->MouseY;

	obs_enter_graphics();
	if (!ensure_texture(s, w, h)) {
		obs_leave_graphics();
		UnlockPubScreen(NULL, scr);
		return;
	}

	bool done = false;
	if (CyberGfxBase && GetCyberMapAttr(scr->RastPort.BitMap, CYBRMATTR_ISCYBERGFX)) {
		IPTR base = 0, bpr = 0, fmt = 0;
		APTR lock = LockBitMapTags(scr->RastPort.BitMap, LBMI_BASEADDRESS, (IPTR)&base, LBMI_BYTESPERROW,
					   (IPTR)&bpr, LBMI_PIXFMT, (IPTR)&fmt, TAG_DONE);
		if (lock) {
			if (base && (fmt == PIXFMT_ARGB32 || fmt == PIXFMT_BGRA32)) {
				gs_texture_set_image(s->tex, (const uint8_t *)base, (uint32_t)bpr, false);
				s->argb = fmt == PIXFMT_ARGB32;
				done = true;
			}
			UnLockBitMap(lock);
		}
	}
	if (!done) {
		size_t need = (size_t)w * h * 4;
		if (s->buffer_size < need) {
			bfree(s->buffer);
			s->buffer = bmalloc(need);
			s->buffer_size = need;
		}
		ReadPixelArray(s->buffer, 0, 0, (UWORD)(w * 4), &scr->RastPort, 0, 0, (UWORD)w, (UWORD)h, RECTFMT_ARGB);
		gs_texture_set_image(s->tex, s->buffer, w * 4, false);
		s->argb = true;
	}
	obs_leave_graphics();
	UnlockPubScreen(NULL, scr);
}

static void qrx_screen_tick(void *data, float seconds)
{
	UNUSED_PARAMETER(seconds);
	struct qrx_screen *s = data;
	if (!obs_source_showing(s->source))
		return;
	if (++s->frame_count < s->frame_skip)
		return;
	s->frame_count = 0;
	capture(s);
}

/* a small arrow at the pointer: two triangles in white over black */
static void draw_cursor(struct qrx_screen *s)
{
	gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
	gs_eparam_t *color = gs_effect_get_param_by_name(solid, "color");
	struct vec4 black, white;
	vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
	vec4_set(&white, 1.0f, 1.0f, 1.0f, 1.0f);
	float x = (float)s->mouse_x, y = (float)s->mouse_y;

	for (int pass = 0; pass < 2; pass++) {
		float sc = pass ? 1.0f : 1.35f, off = pass ? 0.0f : -1.0f;
		gs_render_start(true);
		gs_vertex2f(x + off, y + off);
		gs_vertex2f(x + off, y + 16.0f * sc + off);
		gs_vertex2f(x + 11.0f * sc + off, y + 11.0f * sc + off);
		gs_vertbuffer_t *vb = gs_render_save();
		gs_load_vertexbuffer(vb);
		gs_effect_set_vec4(color, pass ? &white : &black);
		while (gs_effect_loop(solid, "Solid"))
			gs_draw(GS_TRIS, 0, 0);
		gs_vertexbuffer_destroy(vb);
		gs_load_vertexbuffer(NULL);
	}
}

static void qrx_screen_render(void *data, gs_effect_t *unused)
{
	UNUSED_PARAMETER(unused);
	struct qrx_screen *s = data;
	if (!s->tex)
		return;

	gs_effect_t *effect = s->argb && s->effect ? s->effect : obs_get_base_effect(OBS_EFFECT_OPAQUE);
	const char *tech = "Draw";
	gs_eparam_t *image = gs_effect_get_param_by_name(effect, "image");
	gs_effect_set_texture(image, s->tex);
	while (gs_effect_loop(effect, tech))
		gs_draw_sprite(s->tex, 0, 0, 0);

	if (s->show_cursor)
		draw_cursor(s);
}

static uint32_t qrx_screen_width(void *data)
{
	struct qrx_screen *s = data;
	return s->width;
}

static uint32_t qrx_screen_height(void *data)
{
	struct qrx_screen *s = data;
	return s->height;
}

struct obs_source_info qrx_screen_capture_info = {
	.id = "qrx_screen_capture",
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW | OBS_SOURCE_DO_NOT_DUPLICATE,
	.get_name = qrx_screen_get_name,
	.create = qrx_screen_create,
	.destroy = qrx_screen_destroy,
	.update = qrx_screen_update,
	.get_defaults = qrx_screen_defaults,
	.get_properties = qrx_screen_properties,
	.video_tick = qrx_screen_tick,
	.video_render = qrx_screen_render,
	.get_width = qrx_screen_width,
	.get_height = qrx_screen_height,
	.icon_type = OBS_ICON_TYPE_DESKTOP_CAPTURE,
};
