/******************************************************************************
    Font list of text-freetype2 on QRX OS One 64 (m68k64-unknown-aros)
    Copyright (C) 2026 QRX OS One

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    As find-font-cocoa.m does for macOS: the TrueType and OpenType files of the font directories
    (FONTS:, SYS:Fonts, and the fonts PawCast brings in share/fonts), read with FreeType. The list
    is cached by find-font.c and built again when the checksum of the file names changes.
******************************************************************************/

#include <dirent.h>
#include <string.h>
#include <sys/stat.h>

#include <obs-module.h>
#include <util/crc32.h>
#include <util/dstr.h>
#include <util/platform.h>

#include "find-font.h"
#include "text-freetype2.h"

extern void save_font_list(void);

static const char *font_dirs[] = {"/FONTS", "/SYS/Fonts", OBS_INSTALL_PREFIX "/share/fonts"};

static bool is_font_file(const char *name)
{
	const char *ext = strrchr(name, '.');
	return ext && (astrcmpi(ext, ".ttf") == 0 || astrcmpi(ext, ".otf") == 0 || astrcmpi(ext, ".ttc") == 0);
}

static void add_path_font(const char *path)
{
	FT_Face face;
	FT_Long idx = 0, max_faces = 1;

	while (idx < max_faces) {
		if (FT_New_Face(ft2_lib, path, idx, &face) != 0)
			break;
		build_font_path_info(face, idx++, path);
		max_faces = face->num_faces;
		FT_Done_Face(face);
	}
}

/* calls fn for every font file below dir (two levels: FONTS:<family>/<file>) */
static void walk(const char *dir, int depth, void (*fn)(const char *path, void *param), void *param)
{
	DIR *d = opendir(dir);
	struct dstr path = {0};
	struct dirent *e;
	if (!d)
		return;
	while ((e = readdir(d)) != NULL) {
		struct stat st;
		if (e->d_name[0] == '.')
			continue;
		dstr_printf(&path, "%s/%s", dir, e->d_name);
		if (stat(path.array, &st) != 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			if (depth < 2)
				walk(path.array, depth + 1, fn, param);
		} else if (is_font_file(e->d_name)) {
			fn(path.array, param);
		}
	}
	closedir(d);
	dstr_free(&path);
}

static void add_font(const char *path, void *param)
{
	UNUSED_PARAMETER(param);
	add_path_font(path);
}

void load_os_font_list(void)
{
	for (size_t i = 0; i < sizeof(font_dirs) / sizeof(font_dirs[0]); i++)
		walk(font_dirs[i], 0, add_font, NULL);
	save_font_list();
}

static void add_checksum(const char *path, void *param)
{
	uint32_t *sum = param;
	*sum = calc_crc32(*sum, path, strlen(path));
}

uint32_t get_font_checksum(void)
{
	uint32_t sum = 0;
	for (size_t i = 0; i < sizeof(font_dirs) / sizeof(font_dirs[0]); i++)
		walk(font_dirs[i], 0, add_checksum, &sum);
	return sum;
}

/* An SFNT name as UTF-8: UTF-16BE (Unicode and Microsoft platforms) or Mac Roman (as Latin-1,
 * which it equals for the letters font names use); other encodings are skipped (NULL). */
char *sfnt_name_to_utf8(FT_SfntName *sfnt_name)
{
	const FT_Byte *s = sfnt_name->string;
	FT_UInt len = sfnt_name->string_len;
	struct dstr out = {0};

	bool utf16 = sfnt_name->platform_id == TT_PLATFORM_APPLE_UNICODE ||
		     (sfnt_name->platform_id == TT_PLATFORM_MICROSOFT &&
		      (sfnt_name->encoding_id == TT_MS_ID_UNICODE_CS || sfnt_name->encoding_id == TT_MS_ID_SYMBOL_CS));
	if (utf16) {
		for (FT_UInt i = 0; i + 1 < len; i += 2) {
			uint32_t c = (uint32_t)s[i] << 8 | s[i + 1];
			if (c >= 0xD800 && c < 0xDC00 && i + 3 < len) {
				uint32_t lo = (uint32_t)s[i + 2] << 8 | s[i + 3];
				c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
				i += 2;
			}
			char b[5] = {0};
			if (c < 0x80) {
				b[0] = (char)c;
			} else if (c < 0x800) {
				b[0] = (char)(0xC0 | c >> 6);
				b[1] = (char)(0x80 | (c & 0x3F));
			} else if (c < 0x10000) {
				b[0] = (char)(0xE0 | c >> 12);
				b[1] = (char)(0x80 | ((c >> 6) & 0x3F));
				b[2] = (char)(0x80 | (c & 0x3F));
			} else {
				b[0] = (char)(0xF0 | c >> 18);
				b[1] = (char)(0x80 | ((c >> 12) & 0x3F));
				b[2] = (char)(0x80 | ((c >> 6) & 0x3F));
				b[3] = (char)(0x80 | (c & 0x3F));
			}
			dstr_cat(&out, b);
		}
	} else if (sfnt_name->platform_id == TT_PLATFORM_MACINTOSH && sfnt_name->encoding_id == TT_MAC_ID_ROMAN) {
		for (FT_UInt i = 0; i < len; i++) {
			char b[3] = {0};
			if (s[i] < 0x80) {
				b[0] = (char)s[i];
			} else {
				b[0] = (char)(0xC0 | s[i] >> 6);
				b[1] = (char)(0x80 | (s[i] & 0x3F));
			}
			dstr_cat(&out, b);
		}
	} else {
		return NULL;
	}
	return out.array;
}
