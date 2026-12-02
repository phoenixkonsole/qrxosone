#ifndef QRX_EC64_M68KDOOR_H
#define QRX_EC64_M68KDOOR_H
/* Board service 19: QRXOS3's 68k code on the host (full68k/qrx_ec64_m68kdoor.c, request block
 * tools/qrxppc/qrx_m68k_door.h, guest side tools/qrxppc/qrx_os3.c). */
#include <stdbool.h>
#include <stdint.h>

bool qrx_ec64_m68kdoor_available(void);
/* q: the request block in guest RAM (QRX_M68KD_SIZE bytes) */
void qrx_ec64_m68kdoor_call(uint8_t *ram, uint64_t ram_size, uint8_t *q);
void qrx_ec64_m68kdoor_stats(uint64_t *calls, uint64_t *insns);

#endif
