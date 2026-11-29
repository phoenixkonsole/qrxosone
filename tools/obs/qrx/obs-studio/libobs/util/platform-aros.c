/*
 * Platform functions of libobs on QRX OS One 64 (m68k64-unknown-aros)
 * Copyright (C) 2026 QRX OS One
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * platform-nix.c does the rest (files, directories, sleeping, dlopen through libqrxaroscompat);
 * these are the parts where Linux reads /proc, sysinfo or libuuid:
 *   time        the board's microsecond clock ($300): one load, no timer.device request
 *   cores       the board's core count ($31C), as AROS 64 schedules on all of them
 *   memory      exec.library's AvailMem; the board's RAM size ($360)
 *   program     GetProgramDir() of the process, as a Unix path (/APPS/pawcast/bin)
 *   glob        opendir and fnmatch on the last path component (what libobs globs for)
 *   uuid        version 4 from the host's entropy (arc4random_buf, libqrxaroscompat)
 */

#include <proto/exec.h>
#include <proto/dos.h>
#include <exec/memory.h>
#include <dos/dos.h>

#include <dirent.h>
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>

#include "bmem.h"
#include "darray.h"
#include "dstr.h"
#include "platform.h"
#include "qrx-board.h"

extern void arc4random_buf(void *buf, size_t n);

uint64_t os_gettime_ns(void)
{
	static int board = -1;
	if (board < 0)
		board = qrx_board_present();
	if (board)
		return qrx_board_clock_us() * 1000ULL;
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

/* an AROS path (VOLUME:dir/file) as nixmain's Unix path (/VOLUME/dir/file) */
static void aros_to_unix(const char *in, struct dstr *out)
{
	const char *colon = strchr(in, ':');
	dstr_free(out);
	if (!colon) {
		dstr_copy(out, in);
		return;
	}
	dstr_copy(out, "/");
	dstr_ncat(out, in, (size_t)(colon - in));
	if (colon[1]) {
		dstr_cat(out, "/");
		dstr_cat(out, colon + 1);
	}
}

char *os_get_executable_path_ptr(const char *name)
{
	char buf[512];
	struct dstr path = {0};
	BPTR dir = GetProgramDir();

	if (!dir || !NameFromLock(dir, (STRPTR)buf, sizeof buf))
		return NULL;
	aros_to_unix(buf, &path);
	if (dstr_is_empty(&path) || dstr_end(&path) != '/')
		dstr_cat(&path, "/");
	if (name && *name)
		dstr_cat(&path, name);
	return path.array;
}

bool os_get_emulation_status(void)
{
	return false;
}

int os_glob(const char *pattern, int flags, os_glob_t **pglob)
{
	UNUSED_PARAMETER(flags);
	const char *slash = strrchr(pattern, '/');
	struct dstr dir = {0}, full = {0};
	const char *pat = slash ? slash + 1 : pattern;
	DARRAY(struct os_globent) list;
	da_init(list);

	if (slash)
		dstr_ncopy(&dir, pattern, (size_t)(slash - pattern + 1));
	else
		dstr_copy(&dir, "./");

	DIR *d = opendir(dir.array);
	if (d) {
		struct dirent *e;
		while ((e = readdir(d)) != NULL) {
			if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
				continue;
			if (fnmatch(pat, e->d_name, 0) != 0)
				continue;
			struct os_globent ent;
			struct stat st;
			dstr_copy_dstr(&full, &dir);
			dstr_cat(&full, e->d_name);
			ent.path = bstrdup(full.array);
			ent.directory = stat(full.array, &st) == 0 && S_ISDIR(st.st_mode);
			da_push_back(list, &ent);
		}
		closedir(d);
	}
	dstr_free(&dir);
	dstr_free(&full);

	if (!list.num) {
		da_free(list);
		*pglob = NULL;
		return -1;
	}
	os_glob_t *g = bzalloc(sizeof(os_glob_t));
	g->gl_pathc = list.num;
	g->gl_pathv = list.array;
	*pglob = g;
	return 0;
}

void os_globfree(os_glob_t *pglob)
{
	if (!pglob)
		return;
	for (size_t i = 0; i < pglob->gl_pathc; i++)
		bfree(pglob->gl_pathv[i].path);
	bfree(pglob->gl_pathv);
	bfree(pglob);
}

int os_get_physical_cores(void)
{
	int n = qrx_board_present() ? (int)QRX_BOARD_L(QRX_BOARD_CORES) : 1;
	return n > 0 ? n : 1;
}

int os_get_logical_cores(void)
{
	return os_get_physical_cores();
}

uint64_t os_get_sys_free_size(void)
{
	return (uint64_t)AvailMem(MEMF_ANY);
}

uint64_t os_get_sys_total_size(void)
{
	if (qrx_board_present())
		return QRX_BOARD_Q(QRX_BOARD_RAM);
	return (uint64_t)AvailMem(MEMF_ANY | MEMF_TOTAL);
}

/* AROS keeps no per-task memory accounting; a single address space without paging */
bool os_get_proc_memory_usage(os_proc_memory_usage_t *usage)
{
	uint64_t used = os_get_sys_total_size() - os_get_sys_free_size();
	usage->resident_size = used;
	usage->virtual_size = used;
	return true;
}

uint64_t os_get_proc_resident_size(void)
{
	return os_get_sys_total_size() - os_get_sys_free_size();
}

uint64_t os_get_proc_virtual_size(void)
{
	return os_get_proc_resident_size();
}

/* no screen blanker to hold off for programs on QRX OS One */
struct os_inhibit_info {
	bool active;
};

os_inhibit_t *os_inhibit_sleep_create(const char *reason)
{
	UNUSED_PARAMETER(reason);
	return bzalloc(sizeof(struct os_inhibit_info));
}

bool os_inhibit_sleep_set_active(os_inhibit_t *info, bool active)
{
	if (!info)
		return false;
	info->active = active;
	return true;
}

void os_inhibit_sleep_destroy(os_inhibit_t *info)
{
	bfree(info);
}

char *os_generate_uuid(void)
{
	uint8_t u[16];
	char *out = bmalloc(37);
	arc4random_buf(u, sizeof u);
	u[6] = (u[6] & 0x0F) | 0x40; /* version 4 */
	u[8] = (u[8] & 0x3F) | 0x80; /* RFC 4122 variant */
	snprintf(out, 37, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", u[0], u[1], u[2],
		 u[3], u[4], u[5], u[6], u[7], u[8], u[9], u[10], u[11], u[12], u[13], u[14], u[15]);
	return out;
}

/* CPU usage of the machine: AROS keeps no CPU time per task (times() is not implemented), but the
 * board counts each core's idle microseconds ($320 + 8n). The status bar shows the share of time
 * the cores were not idle. */
struct os_cpu_usage_info {
	uint64_t last_time;
	uint64_t last_idle;
	int cores;
};

static uint64_t idle_sum(int cores)
{
	uint64_t s = 0;
	for (int i = 0; i < cores && i < 8; i++)
		s += QRX_BOARD_Q(0x320 + 8 * i);
	return s;
}

os_cpu_usage_info_t *os_cpu_usage_info_start(void)
{
	struct os_cpu_usage_info *info = bzalloc(sizeof(*info));
	info->cores = os_get_logical_cores();
	if (qrx_board_present()) {
		info->last_time = qrx_board_clock_us();
		info->last_idle = idle_sum(info->cores);
	}
	return info;
}

double os_cpu_usage_info_query(os_cpu_usage_info_t *info)
{
	if (!info || !qrx_board_present())
		return 0.0;
	uint64_t now = qrx_board_clock_us(), idle = idle_sum(info->cores);
	uint64_t dt = (now - info->last_time) * (uint64_t)info->cores, di = idle - info->last_idle;
	info->last_time = now;
	info->last_idle = idle;
	if (!dt || di > dt)
		return 0.0;
	return 100.0 * (double)(dt - di) / (double)dt;
}

void os_cpu_usage_info_destroy(os_cpu_usage_info_t *info)
{
	bfree(info);
}
