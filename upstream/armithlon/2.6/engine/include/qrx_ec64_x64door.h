#ifndef QRX_EC64_X64DOOR_H
#define QRX_EC64_X64DOOR_H
/* Board service 21 (QEC64_HOST_X64): x86-64 code of qrx-x64 and qrx-win64 runs on the host, see
 * full68k/qrx_ec64_x64door.c. The guest side is the runtime's core/qrx64core.c (__m68k64__), the
 * request block core/qrx64door.h (X64D_*: big-endian words). */
#include <stdbool.h>
#include <stdint.h>
struct qec64_cpu;
bool qrx_ec64_x64door_available(void);
void qrx_ec64_x64door_call(struct qec64_cpu *c, uint8_t *request);
void qrx_ec64_x64door_report(void);
#endif
