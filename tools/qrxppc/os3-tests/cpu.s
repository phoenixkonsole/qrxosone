; QRXOS3 test: Supervisor() with RTE, 68020 memory indirect addressing, Alert, the DOS list
	section code,code
start:	move.l	4.w,a6
	lea	dosname(pc),a1
	moveq	#36,d0
	jsr	-552(a6)		; OpenLibrary
	move.l	d0,a5
	tst.l	d0
	beq	.out
	; Supervisor: the function reads SR, sets D3 and returns with RTE
	move.l	a5,-(sp)
	lea	super(pc),a5
	moveq	#0,d3
	jsr	-30(a6)			; Supervisor
	move.l	(sp)+,a5
	; memory indirect: ([ptr,pc]) and ([ptr,pc],d1*4,8)
	move.b	([ptr,pc]),d4		; 'Q'
	moveq	#1,d1
	move.l	([ptr,pc],d1.l*4,4),d5	; the long at table+8
	move.l	4.w,a6
	move.l	#$00010000,d7		; a recoverable alert: reported, the program goes on
	jsr	-108(a6)		; Alert
	move.l	a5,a6
	moveq	#1,d1			; LDF_READ|LDF_DEVICES
	jsr	-654(a6)		; LockDosList
	move.l	d0,d6
	move.l	d0,d1
	moveq	#1,d2
	jsr	-690(a6)		; NextDosEntry: none
	move.l	d0,d2
	moveq	#1,d1
	jsr	-660(a6)		; UnLockDosList
	; print the results
	move.l	d2,-(sp)		; NextDosEntry
	tst.l	d6
	sne	d6
	ext.w	d6
	ext.l	d6
	move.l	d6,-(sp)		; LockDosList != 0
	move.l	d5,-(sp)
	and.l	#$ff,d4
	move.l	d4,-(sp)
	move.l	d3,-(sp)
	move.l	sp,d2
	lea	fmt(pc),a0
	move.l	a0,d1
	jsr	-954(a6)		; VPrintf
	lea	20(sp),sp
	move.l	a5,a1
	move.l	4.w,a6
	jsr	-414(a6)
.out:	moveq	#0,d0
	rts
super:	move.w	sr,d0
	and.w	#$2000,d0		; the supervisor bit
	move.l	#$5555,d3
	or.w	d0,d3
	rte
ptr:	dc.l	table
table:	dc.b	"QRX!"
	dc.l	$11111111,$22222222,$33333333
dosname: dc.b	"dos.library",0
fmt:	dc.b	"super %lx indirect %lc %lx doslist %ld next %ld",10,0
	even
