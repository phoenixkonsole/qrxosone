/*
 * QRXOS3 - classic AmigaOS 3.x 68k programs in QRX OS One 64.
 *
 * QRX OS One 64 runs on the 68100EC64 in long mode, where a 32-bit AmigaOS program cannot run
 * natively (8-byte pointers in every system structure, no mode switch at a library call; see
 * docs/armithlon/qrx64-umstieg.md). QRXOS3 gives such a program its own 32-bit address space, as
 * QRXMorphOS does for MorphOS programs, and runs its code on the 68100EC64's own 32-bit mode (the
 * 68040 integer instruction set, upstream/armithlon/2.6/engine/full68k/qrx68100ec64.c):
 *
 *   - the HUNK executable is loaded into the guest heap as an AmigaDOS seglist;
 *   - library bases and jump tables are QRXMorphOS' (qrx_mos*.c), whose functions already take
 *     their arguments in the 68k registers: a JSR -LVO(A6) reaches the magic window behind the
 *     vector's JMP, the registers go into the EmulHandle and the HLE function answers;
 *   - tasks, signals, windows (real AROS windows on QRXDesktop), files, sockets and timers are
 *     QRXMorphOS' too, so a 68k program is an ordinary AROS process next to native ones.
 *
 * No AmigaOS ROM or system file is needed. See docs/QRXOS3.md.
 */
#ifndef QRX_OS3_H
#define QRX_OS3_H

#include "qrx_mos.h"

/* Prepare m (after qrx_mos_init) for 68k code. */
int qrx_os3_init(qrx_mos_t *m);
/* Load a HUNK executable; sets m->entry. Returns QRX_MOS_OK or an error (m->error says why). */
qrx_mos_status_t qrx_os3_load(qrx_mos_t *m, const uint8_t *data, uint32_t size, uint32_t *seglist);
void qrx_os3_overlay(qrx_mos_t *m, const char *host_path);
/* ReAction, BOOPSI and datatypes pictures (qrx_os3_bridge.c): the class libraries' definitions
 * (before qrx_mos_init, which then adds them: qrx_os3_prepare does both), the classes (after it, done
 * by qrx_os3_init), and lib_override's part. */
void qrx_os3_bridge_defs(void);
void qrx_os3_bridge_init(qrx_mos_t *m);
int qrx_os3_bridge_call(qrx_mos_t *m, uint32_t libi, int32_t lvo, uint32_t *r);
/* 68k libraries from disk (qrx_os3_libs68.c) */
void qrx_os3_initstruct(qrx_mos_t *m, uint32_t table, uint32_t mem, uint32_t size);
uint32_t qrx_os3_makefunctions(qrx_mos_t *m, uint32_t target, uint32_t vec, uint32_t disp);
void qrx_os3_addlibrary(qrx_mos_t *m, uint32_t base);
uint32_t qrx_os3_makelibrary(qrx_mos_t *m, uint32_t vec, uint32_t st, uint32_t init, uint32_t size, uint32_t seg);
uint32_t qrx_os3_loadseg(qrx_mos_t *m, const char *name);
uint32_t qrx_os3_internalloadseg(qrx_mos_t *m, uint32_t fh, uint32_t funcs, uint32_t dosbase);
uint32_t qrx_os3_open68(qrx_mos_t *m, const char *path, uint32_t version);
int qrx_os3_is68(qrx_mos_t *m, uint32_t base);
void qrx_os3_close68(qrx_mos_t *m, uint32_t base);
/* 68k picture datatypes (qrx_os3_dt68.c) */
void qrx_os3_dt68_init(qrx_mos_t *m);
/* Before qrx_mos_init: the libraries QRXOS3 adds to QRXMorphOS' list. */
void qrx_os3_prepare(void);
/* Free the 68k CPU. */
void qrx_os3_free(qrx_mos_t *m);

/* --mount: a 68k file system handler as an AROS device (qrx_os3_handler.c) */
int qrx_os3_handler_driver(const char *file, char *handler, size_t hn, char *startup, size_t sn);
int qrx_os3_handler_setup(qrx_mos_t *m, const char *dev, const char *startup);
int qrx_os3_handler_poll(qrx_mos_t *m);
void qrx_os3_handler_end(qrx_mos_t *m);
int qrx_os3_handler_call(qrx_mos_t *m, int32_t lvo, uint32_t *r);   /* FindDosEntry, DoPkt */
uint32_t qrx_os3_handler_proxy(qrx_mos_t *m, void *port);          /* an AROS handler's guest port */
/* Instructions run on the 68k CPU so far. */
uint64_t qrx_os3_insns(qrx_mos_t *m);

/* --seconds N: the program is ended after N seconds (0: never); batch tests run one after another */
extern uint32_t qrx_os3_seconds;

#endif
