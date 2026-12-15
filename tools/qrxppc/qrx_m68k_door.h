/*
 * The 68k door: board service 19 of the 68100EC64 (QRX OS One 64).
 *
 * QRXOS3 (qrx_os3.c) runs classic AmigaOS 68k programs on the 68100EC64's 32-bit mode. In the
 * guest that mode is interpreted by m68k64 code, which the EC64 interprets or translates in turn.
 * Through the door the host runs the same interpreter (full68k/qrx68100ec64.c, 32-bit mode)
 * natively on the program's 32-bit memory, which lies in the EC64's RAM, until the program needs
 * the guest (a library vector or service in QRXMorphOS' magic window, a fault) or the instruction
 * budget is spent; the guest then goes on exactly as after its own qec64_run.
 *
 * Request block: big-endian words at a 32-bit aligned guest address, written to QEC64_HOST_CALL.
 */
#ifndef QRX_M68K_DOOR_H
#define QRX_M68K_DOOR_H

#define QRX_M68K_DOOR_SERVICE   19u
#define QRX_M68K_DOOR_FEATURE   1024u     /* in QEC64_HOST_FEATURES */
#define QRX_M68K_DOOR_OP_RUN    1u

#define QRX_M68KD_SERVICE   0     /* 19 */
#define QRX_M68KD_OP        4     /* 1: run */
#define QRX_M68KD_STATUS    8     /* out: enum qec64_status; 0xFFFFFFFF: refused */
#define QRX_M68KD_EXECUTED  12    /* out: instructions run */
#define QRX_M68KD_MEM       16    /* guest address of the 68k memory, high and low word */
#define QRX_M68KD_MEMSIZE   24
#define QRX_M68KD_MAX       28    /* instruction budget */
#define QRX_M68KD_FAULT     32    /* out: fault address */
#define QRX_M68KD_FAULTPC   36    /* out: the faulting instruction */
#define QRX_M68KD_TRAPNO    40    /* out: TRAP #n */
#define QRX_M68KD_CCR       44    /* in and out */
#define QRX_M68KD_PC        48    /* in and out */
#define QRX_M68KD_D         52    /* D0-D7, in and out */
#define QRX_M68KD_A         84    /* A0-A7, in and out */
#define QRX_M68KD_FPU       116   /* in: 1 = the 68881 block below is there (fpu68881); 0 (older guests): no FPU */
#define QRX_M68KD_CHIPS     124   /* in: 1 = the Amiga's blitter and palette (amiga_chips); 0 (older guests): none */
#define QRX_M68KD_FP        128   /* FP0-FP7 as IEEE doubles (high, low word), in and out */
#define QRX_M68KD_FPCR      192
#define QRX_M68KD_FPSR      196
#define QRX_M68KD_FPIAR     200
#define QRX_M68KD_AMMX      120   /* in: 1 = the 68080 block below is there (ac68080); 0 (older guests): none */
#define QRX_M68KD_DHI       208   /* the upper halves of D0-D7 (AMMX), in and out */
#define QRX_M68KD_E         240   /* E0-E23 (high, low word), in and out */
#define QRX_M68KD_B         432   /* B0-B7, in and out */
#define QRX_M68KD_BEAMT     464   /* in, with CHIPS: the chips' beam time in us (high, low word), see amiga_clock */
#define QRX_M68KD_OPENBUS   472   /* in: QRX_M68KD_OPENBUS_ON = data reads past the memory give 0 (open_bus) */
#define QRX_M68KD_OBREADS   476   /* out, with OPENBUS: how many such reads */
#define QRX_M68KD_OBFIRST   480   /* out, with OPENBUS: the first one's address */
#define QRX_M68KD_OPENBUS_ON 0x4F50454Eu   /* 'OPEN' (older guests leave other words there) */
#define QRX_M68KD_SIZE      484

#endif /* QRX_M68K_DOOR_H */
