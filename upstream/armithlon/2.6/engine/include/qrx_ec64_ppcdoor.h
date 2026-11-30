/* Board service 18 (QEC64_HOST_PPC): PowerPC code of QRXOS4/QRXMorphOS runs on the host, see
 * full68k/qrx_ec64_ppcdoor.c; the request block is tools/qrxppc/qrx_ppc_door.h. */
#ifndef QRX_EC64_PPCDOOR_H
#define QRX_EC64_PPCDOOR_H
#include <stdbool.h>
#include <stdint.h>
struct qec64_cpu;
bool qrx_ec64_ppcdoor_available(void);
void qrx_ec64_ppcdoor_call(struct qec64_cpu *c, uint8_t *ram, uint64_t ram_size, uint8_t *request);
void qrx_ec64_ppcdoor_report(void);
#endif
