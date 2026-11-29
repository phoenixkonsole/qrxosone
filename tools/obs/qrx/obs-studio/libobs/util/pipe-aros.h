/* In-process programs behind os_process_pipe on QRX OS One 64 (util/pipe-aros.c).
 * Copyright (C) 2026 QRX OS One. ISC, as util/pipe.h. */
#pragma once

#include "c99defs.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef int (*os_inprocess_main_t)(int argc, char *argv[]);

/* os_process_pipe_create2 with a program of this file name (any directory) runs main_fn in a
 * thread instead of starting a process; what the caller writes to the pipe, the program reads
 * with os_inprocess_read */
EXPORT void os_inprocess_register(const char *name, os_inprocess_main_t main_fn);

/* the program's stdin: blocks until len bytes or the end; fread(stdin) outside such a thread */
EXPORT size_t os_inprocess_read(void *data, size_t len);

#ifdef __cplusplus
}
#endif
