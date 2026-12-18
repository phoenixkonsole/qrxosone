; QRXOS3 test: the DOS list (LockDosList, NextDosEntry, FindDosEntry), as file managers read it
	section code,code
start:	move.l	4.w,a6
	lea	dosname(pc),a1
	moveq	#36,d0
	jsr	-552(a6)		; OpenLibrary
	move.l	d0,a6
	moveq	#25,d1			; LDF_READ|LDF_VOLUMES|LDF_ASSIGNS
	jsr	-654(a6)		; LockDosList
	move.l	d0,d4			; the list
	move.l	d0,d5
.loop:	move.l	d5,d1
	moveq	#24,d2			; LDF_VOLUMES|LDF_ASSIGNS
	jsr	-690(a6)		; NextDosEntry
	move.l	d0,d5
	beq.s	.find
	move.l	d0,a0
	move.l	40(a0),-(sp)		; dol_Name (BSTR)
	move.l	4(a0),-(sp)		; dol_Type
	move.l	sp,d2
	lea	efmt(pc),a0
	move.l	a0,d1
	jsr	-954(a6)		; VPrintf
	addq.l	#8,sp
	bra.s	.loop
.find:	move.l	d4,d1
	lea	pdname(pc),a0
	move.l	a0,d2
	moveq	#16,d3			; LDF_ASSIGNS
	jsr	-684(a6)		; FindDosEntry
	tst.l	d0
	sne	d0
	ext.w	d0
	ext.l	d0
	move.l	d0,-(sp)
	move.l	sp,d2
	lea	ffmt(pc),a0
	move.l	a0,d1
	jsr	-954(a6)
	addq.l	#4,sp
	moveq	#25,d1
	jsr	-660(a6)		; UnLockDosList
	moveq	#0,d0
	rts
dosname: dc.b	"dos.library",0
pdname:	dc.b	"progdir",0
efmt:	dc.b	"entry %ld %b",10,0
ffmt:	dc.b	"found progdir %ld",10,0
	even
