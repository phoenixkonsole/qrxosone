/* The 68100EC64 board of QRX OS One 64 as libobs and PawCast's plugins use it: memory-mapped
 * registers at the top of the address space (docs/armithlon/68100ec64.md), readable by any task.
 *   $000 .q  "QRXEC64B" when the board is there
 *   $300 .q  monotonic clock, microseconds     $31C .l  number of cores
 *   $360 .q  guest RAM in bytes                 $380     host CPU name, 64 bytes ASCII
 *   $500..$514  the sound ring: 48 kHz stereo, a frame is the big-endian word left << 16 | right
 * Copyright (C) 2026 QRX OS One. GPL-2.0-or-later, as libobs. */
#ifndef QRX_BOARD_H
#define QRX_BOARD_H

#include <stdint.h>

#define QRX_BOARD_BASE 0xFFFFFFFF00000000UL
#define QRX_BOARD_MAGIC 0x5152584543363442UL /* "QRXEC64B" */
#define QRX_BOARD_Q(off) (*(volatile uint64_t *)(QRX_BOARD_BASE + (off)))
#define QRX_BOARD_L(off) (*(volatile uint32_t *)(QRX_BOARD_BASE + (off)))

#define QRX_BOARD_CLOCK_US 0x300
#define QRX_BOARD_CORES 0x31C
#define QRX_BOARD_RAM 0x360
#define QRX_BOARD_CPU_NAME 0x380

#define QRX_SND_ADDR 0x500   /* .q address of a run of frames */
#define QRX_SND_COUNT 0x508  /* .l number of frames */
#define QRX_SND_QUEUE 0x50C  /* .l write: queue the run; read: frames the last write took */
#define QRX_SND_QUEUED 0x510 /* .l frames queued and not played */
#define QRX_SND_RATE 0x514   /* .l the sample rate */
#define QRX_SND_RING 65536   /* frames in the host's ring */

static inline int qrx_board_present(void)
{
	return QRX_BOARD_Q(0) == QRX_BOARD_MAGIC;
}

/* microseconds, monotonic: one load instead of a call into timer.device */
static inline uint64_t qrx_board_clock_us(void)
{
	return QRX_BOARD_Q(QRX_BOARD_CLOCK_US);
}

#endif
