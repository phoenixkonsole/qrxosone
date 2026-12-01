#ifndef QRX_EC64_X86DOOR_H
#define QRX_EC64_X86DOOR_H
/* Board service 17 (QEC64_HOST_X86): x86 code of qrx-win32 runs on the host, see
 * full68k/qrx_ec64_x86door.c. The guest side is qrx86core.c (__m68k64__). Byte offsets into the
 * request block; every field a big-endian 32-bit word, the x87 registers big-endian doubles. */
#include <stdbool.h>
#include <stdint.h>
#define QRX_X86_OP          12u   /* QRX_X86_OP_* */
#define QRX_X86_STATUS       8u   /* out: 0 or the fault that stopped the run; ~0 refused */
#define QRX_X86_R           16u   /* 8 words: EAX ECX EDX EBX ESP EBP ESI EDI */
#define QRX_X86_EIP         48u
#define QRX_X86_EFLAGS      52u
#define QRX_X86_SREG        56u   /* 6 words */
#define QRX_X86_SBASE       80u   /* 6 words */
#define QRX_X86_TLS        104u   /* 3 x (base, limit, used) */
#define QRX_X86_ST         140u   /* 8 doubles */
#define QRX_X86_TOP        204u
#define QRX_X86_FSW        208u
#define QRX_X86_FCW        212u
#define QRX_X86_FTW        216u
#define QRX_X86_DIR        220u   /* 2 words, high first: the guest's x86cpu.dir */
#define QRX_X86_SERIAL     228u   /* x86cpu.map_serial: the host rebuilds its page shadow when it changes */
#define QRX_X86_HLE_BASE   232u
#define QRX_X86_HLE_COUNT  236u
#define QRX_X86_STOP       240u   /* the run ends at this eip */
#define QRX_X86_LIMIT      244u   /* at most this many instructions */
#define QRX_X86_EXECUTED   248u   /* out */
#define QRX_X86_PGSIZE     252u   /* sizeof(x86page) in the guest (16 on m68k64) */
#define QRX_X86_PGFLAGS    256u   /* offsetof(x86page, flags) (8) */
#define QRX_X86_SIMD_LIVE  260u
#define QRX_X86_MXCSR      264u
#define QRX_X86_XMM        268u   /* 32 words */
#define QRX_X86_MMX        396u   /* 16 words */
#define QRX_X86_ALLOC      460u   /* out: a host API function wants this many bytes of x86 memory */
#define QRX_X86_ALLOC_ADDR 464u   /* in: where the guest put them (qw_alloc) */
#define QRX_X86_ALLOC_DONE 468u   /* in: their size, 0 for none */
#define QRX_X86_API_OP     472u   /* operation 3: 0 has the host this function, 1 bind it */
#define QRX_X86_API_IDX    476u   /* the thunk number to bind */
#define QRX_X86_API_SCRATCH 480u  /* 4 KiB of x86 memory the host may fill (returned strings) */
#define QRX_X86_API_RESULT 484u   /* out: 1 the host has it */
#define QRX_X86_API_NAME   488u   /* 64 bytes: the function's name, NUL-terminated */
#define QRX_X86_SIZE       552u
#define QRX_X86_OP_RUN 1u
#define QRX_X86_OP_NEW 2u         /* a new program: forget its page directory's shadow and code */
#define QRX_X86_OP_API 3u         /* the host's graphics APIs (Direct3D, OpenGL, Glide) */

struct qec64_cpu;
bool qrx_ec64_x86door_available(void);
bool qrx_ec64_x86door_api_available(void);   /* QEC64_FEATURE_X86API */
void qrx_ec64_x86door_call(struct qec64_cpu *c, uint8_t *request);
void qrx_ec64_x86door_report(void);
#endif
