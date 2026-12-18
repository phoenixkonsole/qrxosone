/*
 * QRXOS3: mathieeedoubbas/-doubtrans and mathieeesingbas/-singtrans as 68881 code in the program's
 * memory, so that the 68k door runs them without leaving for the HLE (qrx_os3_math.c).
 */
#ifndef QRX_OS3_MATH_H
#define QRX_OS3_MATH_H
#include <stdint.h>

enum { MF_UN, MF_BIN, MF_CMP, MF_TST, MF_FIX, MF_FLT, MF_TIEEE, MF_FIEEE };
struct mfast { int16_t lvo; uint8_t kind, op, rnd; };   /* rnd: FPCR rounding for FINT (0x20 floor, 0x30 ceil) */
extern const struct mfast qrx_os3_mf_dbas[], qrx_os3_mf_dtrans[], qrx_os3_mf_sbas[], qrx_os3_mf_strans[];
extern const unsigned qrx_os3_mf_counts[4];
/* one routine into w[] (at most 64 words); returns its length in words */
unsigned qrx_os3_mf_emit(uint16_t *w, const struct mfast *f, int dbl);

#ifndef QRX_OS3_MATH_NO_MOS
#include "qrx_mos.h"
/* patch the vectors of the four libraries (with the 68881) */
void qrx_os3_math_init(qrx_mos_t *m);
#endif
#endif
