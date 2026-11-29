/*
 * Process pipes on QRX OS One 64 (m68k64-unknown-aros)
 * Copyright (C) 2026 QRX OS One
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * AROS has no fork and no posix_spawn. Two kinds of "process" stand behind os_process_pipe:
 *
 * - In-process programs (os_inprocess_register): helper programs that PawCast links in, above
 *   all obs-ffmpeg-mux (recording). The "process" is a thread running the program's main function;
 *   the pipe is a ring in memory, read by the program with os_inprocess_read. No program to load,
 *   no DOS packets through PIPE:, one copy of the data instead of three.
 * - Any other program: started with libqrxaroscompat's qrx_spawn (CreateNewProc with the
 *   program's seglist), connected through pipe() (PIPE: handler); waitpid gives its exit code.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/wait.h>

#include "bmem.h"
#include "dstr.h"
#include "pipe.h"
#include "pipe-aros.h"

/* libqrxaroscompat */
extern pid_t qrx_spawn(const char *path, char *const argv[], char *const envp[], int in, int out, int err,
		       const char *cwd, int *exec_errno);

#define RING_SIZE (4u << 20) /* 4 MiB: about 8 s of a 4 Mbit/s recording */

struct os_inprocess_io {
	pthread_mutex_t lock;
	pthread_cond_t cond;
	uint8_t *ring;
	size_t head, tail; /* absolute byte counts: written, read */
	bool closed;       /* the writer is done (EOF for the reader) */
	bool finished;     /* the program returned */
	int code;
	os_inprocess_main_t main;
	int argc;
	char **argv;
	pthread_t thread;
};

struct os_process_pipe {
	bool read_pipe;
	/* in-process */
	struct os_inprocess_io *io;
	/* a real process */
	int pid;
	FILE *file;
	FILE *err_file;
};

static struct {
	const char *name;
	os_inprocess_main_t main;
} programs[8];
static size_t num_programs;
static pthread_mutex_t programs_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_key_t io_key;
static pthread_once_t io_key_once = PTHREAD_ONCE_INIT;

static void make_key(void)
{
	pthread_key_create(&io_key, NULL);
}

void os_inprocess_register(const char *name, os_inprocess_main_t main_fn)
{
	pthread_mutex_lock(&programs_lock);
	for (size_t i = 0; i < num_programs; i++)
		if (strcmp(programs[i].name, name) == 0) {
			programs[i].main = main_fn;
			pthread_mutex_unlock(&programs_lock);
			return;
		}
	if (num_programs < sizeof programs / sizeof programs[0]) {
		programs[num_programs].name = name;
		programs[num_programs].main = main_fn;
		num_programs++;
	}
	pthread_mutex_unlock(&programs_lock);
}

static os_inprocess_main_t find_program(const char *path)
{
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	const char *colon = strrchr(base, ':');
	if (colon)
		base = colon + 1;
	os_inprocess_main_t fn = NULL;
	pthread_mutex_lock(&programs_lock);
	for (size_t i = 0; i < num_programs; i++)
		if (strcmp(programs[i].name, base) == 0)
			fn = programs[i].main;
	pthread_mutex_unlock(&programs_lock);
	return fn;
}

size_t os_inprocess_read(void *data, size_t len)
{
	pthread_once(&io_key_once, make_key);
	struct os_inprocess_io *io = pthread_getspecific(io_key);
	if (!io)
		return fread(data, 1, len, stdin);

	uint8_t *out = data;
	size_t got = 0;
	pthread_mutex_lock(&io->lock);
	while (got < len) {
		while (io->head == io->tail && !io->closed)
			pthread_cond_wait(&io->cond, &io->lock);
		size_t avail = io->head - io->tail;
		if (!avail)
			break; /* EOF */
		size_t off = io->tail % RING_SIZE;
		size_t n = len - got;
		if (n > avail)
			n = avail;
		if (n > RING_SIZE - off)
			n = RING_SIZE - off;
		memcpy(out + got, io->ring + off, n);
		io->tail += n;
		got += n;
		pthread_cond_broadcast(&io->cond);
	}
	pthread_mutex_unlock(&io->lock);
	return got;
}

static void *inprocess_thread(void *param)
{
	struct os_inprocess_io *io = param;
	pthread_once(&io_key_once, make_key);
	pthread_setspecific(io_key, io);
	int code = io->main(io->argc, io->argv);
	pthread_mutex_lock(&io->lock);
	io->code = code;
	io->finished = true;
	/* the writer must not wait for room that is never made */
	io->tail = io->head;
	pthread_cond_broadcast(&io->cond);
	pthread_mutex_unlock(&io->lock);
	return NULL;
}

static os_process_pipe_t *inprocess_create(os_inprocess_main_t fn, char **argv, const char *type)
{
	if (*type == 'r')
		return NULL; /* only writing pipes (stdin of the program) are needed */

	struct os_inprocess_io *io = bzalloc(sizeof(*io));
	io->ring = bmalloc(RING_SIZE);
	io->main = fn;
	while (argv[io->argc])
		io->argc++;
	io->argv = bzalloc(sizeof(char *) * (io->argc + 1));
	for (int i = 0; i < io->argc; i++)
		io->argv[i] = bstrdup(argv[i]);
	pthread_mutex_init(&io->lock, NULL);
	pthread_cond_init(&io->cond, NULL);
	if (pthread_create(&io->thread, NULL, inprocess_thread, io) != 0) {
		for (int i = 0; i < io->argc; i++)
			bfree(io->argv[i]);
		bfree(io->argv);
		bfree(io->ring);
		bfree(io);
		return NULL;
	}

	struct os_process_pipe *pp = bzalloc(sizeof(*pp));
	pp->read_pipe = false;
	pp->io = io;
	return pp;
}

static os_process_pipe_t *process_create(char **argv, const char *type)
{
	struct os_process_pipe pp = {0};
	int mainfds[2], errfds[2];

	pp.read_pipe = *type == 'r';
	if (pipe(mainfds) != 0)
		return NULL;
	if (pipe(errfds) != 0) {
		close(mainfds[0]);
		close(mainfds[1]);
		return NULL;
	}
	int in = pp.read_pipe ? -1 : mainfds[0];
	int out = pp.read_pipe ? mainfds[1] : -1;
	int e = 0;
	pid_t pid = qrx_spawn(argv[0], argv, NULL, in, out, errfds[1], NULL, &e);
	close(errfds[1]);
	if (pid < 0) {
		close(mainfds[0]);
		close(mainfds[1]);
		close(errfds[0]);
		return NULL;
	}
	pp.err_file = fdopen(errfds[0], "r");
	if (pp.read_pipe) {
		close(mainfds[1]);
		pp.file = fdopen(mainfds[0], "r");
	} else {
		close(mainfds[0]);
		pp.file = fdopen(mainfds[1], "w");
	}
	pp.pid = (int)pid;
	struct os_process_pipe *res = bmalloc(sizeof(*res));
	*res = pp;
	return res;
}

os_process_pipe_t *os_process_pipe_create(const char *cmd_line, const char *type)
{
	if (!cmd_line || !type)
		return NULL;
	/* no shell: the first word is the program, the rest its arguments (C:Run would detach it) */
	struct os_process_args *args = NULL;
	struct dstr word = {0};
	const char *p = cmd_line;
	while (*p) {
		while (*p == ' ' || *p == '\t')
			p++;
		if (!*p)
			break;
		dstr_free(&word);
		if (*p == '"') {
			const char *e = strchr(++p, '"');
			dstr_ncopy(&word, p, e ? (size_t)(e - p) : strlen(p));
			p = e ? e + 1 : p + strlen(p);
		} else {
			const char *e = p;
			while (*e && *e != ' ' && *e != '\t')
				e++;
			dstr_ncopy(&word, p, (size_t)(e - p));
			p = e;
		}
		if (!args)
			args = os_process_args_create(word.array);
		else
			os_process_args_add_arg(args, word.array);
	}
	dstr_free(&word);
	if (!args)
		return NULL;
	os_process_pipe_t *pp = os_process_pipe_create2(args, type);
	os_process_args_destroy(args);
	return pp;
}

os_process_pipe_t *os_process_pipe_create2(const os_process_args_t *args, const char *type)
{
	char **argv = os_process_args_get_argv(args);
	if (!argv || !argv[0] || !type)
		return NULL;
	os_inprocess_main_t fn = find_program(argv[0]);
	return fn ? inprocess_create(fn, argv, type) : process_create(argv, type);
}

int os_process_pipe_destroy(os_process_pipe_t *pp)
{
	int ret = 0;
	if (!pp)
		return 0;

	if (pp->io) {
		struct os_inprocess_io *io = pp->io;
		pthread_mutex_lock(&io->lock);
		io->closed = true;
		pthread_cond_broadcast(&io->cond);
		pthread_mutex_unlock(&io->lock);
		pthread_join(io->thread, NULL);
		ret = io->code;
		pthread_cond_destroy(&io->cond);
		pthread_mutex_destroy(&io->lock);
		for (int i = 0; i < io->argc; i++)
			bfree(io->argv[i]);
		bfree(io->argv);
		bfree(io->ring);
		bfree(io);
	} else {
		int status = 0;
		if (pp->file)
			fclose(pp->file);
		if (pp->err_file)
			fclose(pp->err_file);
		while (waitpid(pp->pid, &status, 0) == -1 && errno == EINTR) {
		}
		ret = (int)(char)(status & 0xff);
	}
	bfree(pp);
	return ret;
}

size_t os_process_pipe_read(os_process_pipe_t *pp, uint8_t *data, size_t len)
{
	if (!pp || !pp->read_pipe || !pp->file)
		return 0;
	return fread(data, 1, len, pp->file);
}

size_t os_process_pipe_read_err(os_process_pipe_t *pp, uint8_t *data, size_t len)
{
	if (!pp || !pp->err_file)
		return 0; /* an in-process program writes its messages to the log console */
	return fread(data, 1, len, pp->err_file);
}

size_t os_process_pipe_write(os_process_pipe_t *pp, const uint8_t *data, size_t len)
{
	if (!pp || pp->read_pipe)
		return 0;

	if (pp->io) {
		struct os_inprocess_io *io = pp->io;
		size_t done = 0;
		pthread_mutex_lock(&io->lock);
		while (done < len && !io->finished) {
			while (io->head - io->tail == RING_SIZE && !io->finished)
				pthread_cond_wait(&io->cond, &io->lock);
			if (io->finished)
				break;
			size_t room = RING_SIZE - (io->head - io->tail);
			size_t off = io->head % RING_SIZE;
			size_t n = len - done;
			if (n > room)
				n = room;
			if (n > RING_SIZE - off)
				n = RING_SIZE - off;
			memcpy(io->ring + off, data + done, n);
			io->head += n;
			done += n;
			pthread_cond_broadcast(&io->cond);
		}
		pthread_mutex_unlock(&io->lock);
		return done;
	}

	size_t written = 0;
	while (written < len) {
		size_t ret = fwrite(data + written, 1, len - written, pp->file);
		if (!ret)
			return written;
		written += ret;
	}
	return written;
}
