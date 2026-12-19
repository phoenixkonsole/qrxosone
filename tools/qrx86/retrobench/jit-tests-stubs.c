/* QRX OS One - what engine/tests/qrx86_jit_tests.c needs from the 68k machine library
 * (qrx68100_full) when it is built on its own by jit-tests.sh. The test never calls these. */
#include <stddef.h>
#include <stdint.h>
struct QRXFullCPU;
void (*qrx_x86code_notify)(struct QRXFullCPU *, uint32_t, uint32_t);
void (*qrx_x86code_regate)(struct QRXFullCPU *);
size_t qrx_full_show_high_ram(struct QRXFullCPU *c) { (void)c; return 0; }
void qrx_hostctl_call(void) {}
void qrx_vault_call(void) {}
void qrx_media_push_audio(void) {}
int qrx_media_audio_queued(void) { return 0; }
int qrx_net_mode;
