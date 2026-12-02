; QRXOS3 test: MOVEC as CPU detection uses it. SFC kept, CACR 0; PCR (68060) and, as a 68030, TC
; through the task's tc_TrapCode as an illegal instruction (with the 68080, a 68040 for MOVEC, TC reads 0)
	machine	68060
	section code,code
start:	move.l	4.w,a6
	sub.l	a1,a1
	jsr	-294(a6)		; FindTask(0)
	move.l	d0,a4
	move.l	50(a4),-(sp)		; the old tc_TrapCode
	lea	trap(pc),a0
	move.l	a0,50(a4)
	lea	sv(pc),a5
	jsr	-30(a6)			; Supervisor
	move.l	(sp)+,50(a4)
	lea	dosname(pc),a1
	moveq	#36,d0
	jsr	-552(a6)		; OpenLibrary
	move.l	d0,a6
	movem.l	d3-d6,-(sp)
	move.l	sp,d2
	lea	fmt(pc),a0
	move.l	a0,d1
	jsr	-954(a6)		; VPrintf
	lea	16(sp),sp
	moveq	#0,d0
	rts
sv:	moveq	#5,d0
	movec	d0,sfc
	movec	sfc,d3			; 5
	move.l	#$12345678,d0
	movec	d0,cacr
	movec	cacr,d4			; 0
	moveq	#-1,d5
	movec	pcr,d5			; illegal on a 68030: the trap sets D5 to $4
	moveq	#-1,d6
	movec	tc,d6			; also illegal: D6 = 4
	rte
; tc_TrapCode: (sp) the vector number, then SR, PC, vector offset. Skip the 4-byte MOVEC.
trap:	cmp.l	#4,(sp)
	bne.s	.no
	addq.l	#4,6(sp)		; the PC after the MOVEC
	cmp.l	#-1,d5
	bne.s	.d6
	move.l	(sp),d5
	bra.s	.no
.d6:	move.l	(sp),d6
.no:	addq.l	#4,sp
	rte
dosname: dc.b	"dos.library",0
fmt:	dc.b	"movec sfc %ld cacr %lx pcr %ld tc %ld",10,0
	even
