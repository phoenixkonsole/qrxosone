/* QRX: a small ProTracker MOD player (qrx_mod.c) */
#ifndef QRX_MOD_H
#define QRX_MOD_H
#include <stddef.h>
#include <stdint.h>

typedef struct qrx_mod qrx_mod_t;

/* a ProTracker/NoiseTracker module (M.K., M!K!, FLT4/8, xCHN, xxCH, or 15 samples) in memory;
 * the player keeps its own copy of what it needs */
qrx_mod_t *qrx_mod_open(const uint8_t *data, size_t size, int rate);
/* up to max interleaved stereo 16-bit frames at the given rate; 0 when the song is over */
int qrx_mod_read(qrx_mod_t *p, int16_t *frames, int max);
void qrx_mod_rewind(qrx_mod_t *p);
void qrx_mod_close(qrx_mod_t *p);

#endif
