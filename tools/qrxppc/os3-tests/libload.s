; QRXOS3 test: open a 68k library from PROGDIR:Libs, call it, close it
	section code,code
start:	move.l	4.w,a6
	lea	name(pc),a1
	moveq	#7,d0
	jsr	-552(a6)		; OpenLibrary
	move.l	d0,a5
	tst.l	d0
	beq	.out
	move.l	a5,a6
	moveq	#40,d0
	moveq	#2,d1
	jsr	-30(a6)			; Add
	move.l	d0,d6
	jsr	-36(a6)			; Magic
	move.l	d0,d5
	moveq	#0,d4
	move.w	20(a5),d4		; lib_Version
	moveq	#0,d3
	move.w	32(a5),d3		; lib_OpenCnt
	move.l	a5,a1
	move.l	4.w,a6
	jsr	-414(a6)		; CloseLibrary
	move.l	d3,-(sp)
	move.l	d4,-(sp)
	move.l	d5,-(sp)
	move.l	d6,-(sp)
	lea	dosname(pc),a1
	moveq	#36,d0
	jsr	-552(a6)
	move.l	d0,a6
	lea	fmt(pc),a0
	move.l	a0,d1
	move.l	sp,d2
	jsr	-954(a6)
	lea	16(sp),sp
.out:	moveq	#0,d0
	rts
name:	dc.b	"os3test.library",0
dosname: dc.b	"dos.library",0
fmt:	dc.b	"add %ld magic %lx version %ld opencnt %ld",10,0
	even
