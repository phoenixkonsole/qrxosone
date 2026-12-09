/* QRX: a small Ogg Vorbis decoder (qrx_vorbis.c) */
#ifndef QRX_VORBIS_H
#define QRX_VORBIS_H
#include <stddef.h>
#include <stdint.h>

typedef struct qrx_vorbis qrx_vorbis_t;

/* the whole Ogg Vorbis file in memory (it must stay there while the decoder lives) */
qrx_vorbis_t *qrx_vorbis_open(const uint8_t *data, size_t size);
void qrx_vorbis_info(qrx_vorbis_t *v, int *channels, int *rate);
/* up to max interleaved stereo 16-bit frames at the file's rate; 0 at the end */
int qrx_vorbis_read(qrx_vorbis_t *v, int16_t *frames, int max);
void qrx_vorbis_rewind(qrx_vorbis_t *v);
void qrx_vorbis_close(qrx_vorbis_t *v);

#endif
