/*
 * The PowerPC door: board service 18 of the 68100EC64 (QRX OS One 64).
 *
 * QRXPPC in QRX OS One 64 (QRXOS4, QRXMorphOS) interprets PowerPC code in m68k64 code, which the
 * EC64 interprets or translates in turn: two layers, about 0.5 million PowerPC instructions a
 * second. Through the door the host runs the same interpreter (qrx_ppc.c) natively on the guest's
 * PowerPC memory, which lies in the EC64's RAM, until the program needs the guest (a jump into the
 * reserved address window of the HLE libraries, sc, a fault) or the instruction budget is spent;
 * the guest then goes on exactly as after its own qrx_ppc_run. A PowerPC JIT for AArch64 (the
 * Raspberry Pi 4, the Mac) belongs behind this same door, as the x86 one has (service 17).
 *
 * Request block: big-endian words at a 64-bit aligned guest address, written to QEC64_HOST_CALL.
 */
#ifndef QRX_PPC_DOOR_H
#define QRX_PPC_DOOR_H

#define QRX_PPC_DOOR_SERVICE   18u
#define QRX_PPC_DOOR_FEATURE   512u      /* in QEC64_HOST_FEATURES */
#define QRX_PPC_DOOR_OP_RUN    1u

#define QRX_PPCD_SERVICE   0     /* 18 */
#define QRX_PPCD_OP        4     /* 1: run */
#define QRX_PPCD_STATUS    8     /* out: qrx_ppc_status_t; 0xFFFFFFFF: refused */
#define QRX_PPCD_EXECUTED  12    /* out: instructions run (qrx_ppc_t.insns) */
#define QRX_PPCD_MEM       16    /* guest address of the PowerPC memory, high and low word */
#define QRX_PPCD_MEMSIZE   24
#define QRX_PPCD_FLOOR     28    /* access policy: 0 flat memory; else QRXMorphOS': all at or above,
                                    below only reads of 4..7 (ExecBase) */
#define QRX_PPCD_MAX       32    /* instruction budget */
#define QRX_PPCD_REALHW    36
#define QRX_PPCD_TB        40    /* time base, high and low word, in and out */
#define QRX_PPCD_RESV      48    /* lwarx reservation: address, valid; in and out */
#define QRX_PPCD_FAULT     56    /* out: fault address */
#define QRX_PPCD_FLUSH     60    /* the guest's code generation: changes when code was loaded */
#define QRX_PPCD_GPR       64    /* 32 words */
#define QRX_PPCD_PC        192
#define QRX_PPCD_LR        196
#define QRX_PPCD_CTR       200
#define QRX_PPCD_CR        204
#define QRX_PPCD_XER       208
#define QRX_PPCD_MSR       212
#define QRX_PPCD_SRR0      216
#define QRX_PPCD_SRR1      220
#define QRX_PPCD_FPSCR     224
#define QRX_PPCD_FPR       232   /* 32 doubles, raw bits, high word first */
#define QRX_PPCD_NINVAL    488   /* code the guest changed since the last call (CacheClearE): */
#define QRX_PPCD_INVAL     492   /* NINVAL pairs of address and length; the host's JIT forgets them */
#define QRX_PPCD_MAXINVAL  16u
/* QRXMorphOS' simple library calls, answered on the host (qrx_mos_fast.h): */
#define QRX_PPCD_HLE       624   /* QRX_MOS_FAST_MAGIC when the following words are valid */
#define QRX_PPCD_EXECBASE  628
#define QRX_PPCD_EMUL      632   /* the EmulHandle */
#define QRX_PPCD_PROCESS   636
#define QRX_PPCD_FORBID    640   /* in and out */
#define QRX_PPCD_SEMWAIT   644   /* tasks wait on semaphores */
#define QRX_PPCD_FASTN     648   /* out: calls answered on the host */
/* with QRX_MOS_FAST_MAGIC2: QRXOS4's newlib.library, whose simple functions the host answers too */
#define QRX_PPCD_NLPC      656   /* the high half of the interface's call window, 0: none */
#define QRX_PPCD_NLSLOT    660   /* QRX_MOS_FAST_NL halfwords: the slot of each function, 0xFFFF none */
/* and QRXOS4's mesa.library: GL calls the host puts into the GL door's stream (qgl.c) itself */
#define QRX_PPCD_GLPC      696   /* the high half of the interface's call window, 0: none */
#define QRX_PPCD_GLN       700   /* slots in the table */
#define QRX_PPCD_GLTAB     704   /* guest address (64 bits) of the table: two words a slot */
#define QRX_PPCD_GLCUR     712   /* guest address of qgl_cur, the stream's next word */
#define QRX_PPCD_GLLIM     720   /* guest address of qgl_lim, its end */
/* and QRXOS4's exec interface: FindTask(NULL) and the semaphores, as for QRXMorphOS */
#define QRX_PPCD_EXPC      728   /* the high half of the interface's call window, 0: none */
#define QRX_PPCD_EXSLOT    732   /* QRX_MOS_FAST_EX_V1 halfwords: the slot of each function, 0xFFFF none */
/* with QRX_MOS_FAST_MAGIC3: the slots of the mutex calls (QRX_MOS_FAST_EX_V1 on) */
#define QRX_PPCD_EXSLOT2   744
#define QRX_PPCD_UTPC      760   /* QRXOS4's utility interface: its call window, 0: none */
#define QRX_PPCD_UTSLOT    764   /* MoveMem, SetMem (QRX_MOS_FAST_UT halfwords) */
#define QRX_PPCD_SIZE      768

#endif /* QRX_PPC_DOOR_H */
