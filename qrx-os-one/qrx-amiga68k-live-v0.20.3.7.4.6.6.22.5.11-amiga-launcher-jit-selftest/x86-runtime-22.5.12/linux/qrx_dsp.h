/* QRX OS One 22.5.12 - qrx-i386: an OSS /dev/dsp (qrx_dsp.c) */
#ifndef QRX_DSP_H
#define QRX_DSP_H
#include <stdint.h>

typedef struct qdsp qdsp;

qdsp *qdsp_open(void);
void qdsp_close(qdsp *d);
void qdsp_reset(qdsp *d);
uint32_t qdsp_set_rate(qdsp *d, uint32_t rate);
uint32_t qdsp_set_fmt(qdsp *d, uint32_t afmt);
uint32_t qdsp_set_chans(qdsp *d, uint32_t chans);
uint32_t qdsp_formats(void);
uint32_t qdsp_capacity(const qdsp *d);
uint32_t qdsp_space(qdsp *d);       /* bytes writable now */
uint32_t qdsp_delay(qdsp *d);       /* bytes still to be played */
uint32_t qdsp_write(qdsp *d, const uint8_t *b, uint32_t n);

#endif
