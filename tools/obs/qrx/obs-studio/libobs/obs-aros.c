/******************************************************************************
    libobs on QRX OS One 64 (m68k64-unknown-aros)
    Copyright (C) 2026 QRX OS One

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 2 of the License, or
    (at your option) any later version.

    What obs-nix.c does on Linux, for AROS 64:
    - modules: AROS has no dynamic linker for ELF objects. PawCast links its plugins and
      libobs-opengl into the program (tools/gimp/qrx/staticmod/mkstaticmod.py), each with its own
      symbol prefix, and libqrxaroscompat's dlopen/dlsym find them in the table qrx_static_symbols.
      obs-module.c enumerates the modules from the table (qrx_obs_enum_static_modules) instead of
      globbing for files.
    - paths: the install prefix /APPS/<id> (APPS:<id>), next to the program.
    - system information from the 68100EC64 board (cores, RAM, host CPU).
    - hotkeys: Intuition has no global key state for other programs; hotkeys work while PawCast's
      windows have the focus (the frontend feeds Qt's key events to libobs).
******************************************************************************/

#include "obs-internal.h"
#include "util/dstr.h"
#include "util/platform.h"
#include "util/qrx-board.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <inttypes.h>
#include <sys/utsname.h>

const char *get_module_extension(void)
{
	return ".so";
}

static const char *module_bin[] = {
	OBS_INSTALL_PREFIX "/" OBS_PLUGIN_DESTINATION,
};

static const char *module_data[] = {
	OBS_INSTALL_PREFIX "/" OBS_DATA_PATH "/obs-plugins/%module%",
};

void add_default_module_paths(void)
{
	/* One path only: every path would list the same modules from the static table (and load them
	 * twice). The plugins' data next to the program (a copy of the app elsewhere), else under the
	 * install prefix. */
	char *data = os_get_executable_path_ptr("../" OBS_DATA_PATH "/obs-plugins/%module%");
	char *probe = os_get_executable_path_ptr("../" OBS_DATA_PATH "/obs-plugins");
	if (data && probe && os_file_exists(probe))
		obs_add_module_path(module_bin[0], data);
	else
		obs_add_module_path(module_bin[0], module_data[0]);
	bfree(data);
	bfree(probe);
}

char *find_libobs_data_file(const char *file)
{
	struct dstr output;
	dstr_init(&output);

	char *relative = os_get_executable_path_ptr("../" OBS_DATA_PATH "/libobs/");
	if (relative) {
		bool found = check_path(file, relative, &output);
		bfree(relative);
		if (found)
			return output.array;
	}
	if (check_path(file, OBS_INSTALL_DATA_PATH "/libobs/", &output))
		return output.array;
	if (check_path(file, OBS_DATA_PATH "/libobs/", &output))
		return output.array;

	dstr_free(&output);
	return NULL;
}

/* The modules linked into the program: every module of the static table whose key is
 * "obs-plugins/<name>" and which has obs_module_load. callback gets the file name the module would
 * have in dir (dir/<name>.so), which dlopen turns back into the same key. */
struct qrx_static_symbol {
	const char *module;
	const char *symbol;
	void *address;
};
extern const struct qrx_static_symbol qrx_static_symbols[];

void qrx_obs_enum_static_modules(const char *dir, void (*callback)(void *param, const char *path), void *param)
{
	struct dstr path = {0};
	char subdir[64];

	/* the key's directory part is the last directory of the search path ("obs-plugins") */
	size_t end = strlen(dir);
	while (end > 0 && dir[end - 1] == '/')
		end--;
	size_t start = end;
	while (start > 0 && dir[start - 1] != '/' && dir[start - 1] != ':')
		start--;
	snprintf(subdir, sizeof subdir, "%.*s", (int)(end - start), dir + start);

	size_t sl = strlen(subdir);
	for (const struct qrx_static_symbol *s = qrx_static_symbols; s->module; s++) {
		if (!s->symbol || strcmp(s->symbol, "obs_module_load") != 0)
			continue;
		if (strncmp(s->module, subdir, sl) != 0 || s->module[sl] != '/')
			continue;
		dstr_copy(&path, dir);
		if (!dstr_is_empty(&path) && dstr_end(&path) != '/')
			dstr_cat_ch(&path, '/');
		dstr_cat(&path, s->module + sl + 1);
		dstr_cat(&path, get_module_extension());
		callback(param, path.array);
	}
	dstr_free(&path);
}

static void log_processor_info(void)
{
	char name[65];
	if (!qrx_board_present()) {
		blog(LOG_INFO, "CPU Name: 68100EC64");
		return;
	}
	for (int i = 0; i < 64; i++)
		name[i] = (char)(QRX_BOARD_Q(QRX_BOARD_CPU_NAME + (i & ~7)) >> (56 - 8 * (i & 7)));
	name[64] = 0;
	blog(LOG_INFO, "CPU Name: 68100EC64 (m68k64, FPU) on %s", name[0] ? name : "an unknown host");
	blog(LOG_INFO, "Physical Cores: %d, Logical Cores: %d", os_get_physical_cores(), os_get_logical_cores());
}

static void log_memory_info(void)
{
	uint64_t ram = qrx_board_present() ? QRX_BOARD_Q(QRX_BOARD_RAM) : 0;
	blog(LOG_INFO, "Physical Memory: %" PRIu64 "MB Total, %" PRIu64 "MB Free", ram / 1024 / 1024,
	     os_get_sys_free_size() / 1024 / 1024);
}

static void log_kernel_version(void)
{
	struct utsname info;
	if (uname(&info) >= 0)
		blog(LOG_INFO, "Kernel Version: %s %s", info.sysname, info.release);
	else
		blog(LOG_INFO, "Kernel Version: AROS 64");
	blog(LOG_INFO, "Distribution: \"QRX OS One 64\"");
}

void log_system_info(void)
{
	log_processor_info();
	log_memory_info();
	log_kernel_version();
}

/* Hotkeys: no global key state on Intuition for other programs' input; the frontend routes the
 * key events of its own windows (obs_hotkey_inject_event). */
struct obs_hotkeys_platform {
	int unused;
};

bool obs_hotkeys_platform_init(struct obs_core_hotkeys *hotkeys)
{
	hotkeys->platform_context = bzalloc(sizeof(struct obs_hotkeys_platform));
	return true;
}

void obs_hotkeys_platform_free(struct obs_core_hotkeys *hotkeys)
{
	bfree(hotkeys->platform_context);
	hotkeys->platform_context = NULL;
}

bool obs_hotkeys_platform_is_pressed(obs_hotkeys_platform_t *context, obs_key_t key)
{
	UNUSED_PARAMETER(context);
	UNUSED_PARAMETER(key);
	return false;
}

void obs_key_to_str(obs_key_t key, struct dstr *dstr)
{
	if (key >= OBS_KEY_A && key <= OBS_KEY_Z) {
		dstr_printf(dstr, "%c", 'A' + (int)(key - OBS_KEY_A));
		return;
	}
	if (key >= OBS_KEY_0 && key <= OBS_KEY_9) {
		dstr_printf(dstr, "%c", '0' + (int)(key - OBS_KEY_0));
		return;
	}
	if (key >= OBS_KEY_F1 && key <= OBS_KEY_F35) {
		dstr_printf(dstr, "F%d", 1 + (int)(key - OBS_KEY_F1));
		return;
	}
	if (key >= OBS_KEY_NUM0 && key <= OBS_KEY_NUM9) {
		dstr_printf(dstr, "Num %d", (int)(key - OBS_KEY_NUM0));
		return;
	}

	switch (key) {
	case OBS_KEY_SHIFT: dstr_copy(dstr, "Shift"); return;
	case OBS_KEY_CONTROL: dstr_copy(dstr, "Ctrl"); return;
	case OBS_KEY_ALT: dstr_copy(dstr, "Alt"); return;
	case OBS_KEY_META: dstr_copy(dstr, "Amiga"); return;
	case OBS_KEY_SPACE: dstr_copy(dstr, "Space"); return;
	case OBS_KEY_RETURN: dstr_copy(dstr, "Return"); return;
	case OBS_KEY_ENTER: dstr_copy(dstr, "Enter"); return;
	case OBS_KEY_ESCAPE: dstr_copy(dstr, "Esc"); return;
	case OBS_KEY_TAB: dstr_copy(dstr, "Tab"); return;
	case OBS_KEY_BACKSPACE: dstr_copy(dstr, "Backspace"); return;
	case OBS_KEY_DELETE: dstr_copy(dstr, "Del"); return;
	case OBS_KEY_HELP: dstr_copy(dstr, "Help"); return;
	case OBS_KEY_UP: dstr_copy(dstr, "Up"); return;
	case OBS_KEY_DOWN: dstr_copy(dstr, "Down"); return;
	case OBS_KEY_LEFT: dstr_copy(dstr, "Left"); return;
	case OBS_KEY_RIGHT: dstr_copy(dstr, "Right"); return;
	case OBS_KEY_HOME: dstr_copy(dstr, "Home"); return;
	case OBS_KEY_END: dstr_copy(dstr, "End"); return;
	case OBS_KEY_PAGEUP: dstr_copy(dstr, "Page Up"); return;
	case OBS_KEY_PAGEDOWN: dstr_copy(dstr, "Page Down"); return;
	case OBS_KEY_MOUSE1: dstr_copy(dstr, "Mouse 1"); return;
	case OBS_KEY_MOUSE2: dstr_copy(dstr, "Mouse 2"); return;
	case OBS_KEY_MOUSE3: dstr_copy(dstr, "Mouse 3"); return;
	default: break;
	}

	const char *name = obs_key_to_name(key);
	dstr_copy(dstr, name ? name : "");
	if (dstr->array && astrcmpi_n(dstr->array, "OBS_KEY_", 8) == 0)
		dstr_remove(dstr, 0, 8);
}

/* Qt's native virtual key on this platform is 0 (qpa-aros); the frontend maps Qt::Key itself */
obs_key_t obs_key_from_virtual_key(int sym)
{
	UNUSED_PARAMETER(sym);
	return OBS_KEY_NONE;
}

int obs_key_to_virtual_key(obs_key_t key)
{
	UNUSED_PARAMETER(key);
	return 0;
}

static inline void add_combo_key(obs_key_t key, struct dstr *str)
{
	struct dstr key_str = {0};

	obs_key_to_str(key, &key_str);
	if (!dstr_is_empty(&key_str)) {
		if (!dstr_is_empty(str))
			dstr_cat(str, " + ");
		dstr_cat_dstr(str, &key_str);
	}
	dstr_free(&key_str);
}

void obs_key_combination_to_str(obs_key_combination_t combination, struct dstr *str)
{
	if ((combination.modifiers & INTERACT_CONTROL_KEY) != 0)
		add_combo_key(OBS_KEY_CONTROL, str);
	if ((combination.modifiers & INTERACT_COMMAND_KEY) != 0)
		add_combo_key(OBS_KEY_META, str);
	if ((combination.modifiers & INTERACT_ALT_KEY) != 0)
		add_combo_key(OBS_KEY_ALT, str);
	if ((combination.modifiers & INTERACT_SHIFT_KEY) != 0)
		add_combo_key(OBS_KEY_SHIFT, str);
	if (combination.key != OBS_KEY_NONE)
		add_combo_key(combination.key, str);
}
