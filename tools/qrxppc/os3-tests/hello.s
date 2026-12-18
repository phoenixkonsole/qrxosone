	section code,code
start:	move.l	a0,a3
	move.l	d0,d3
	move.l	4.w,a6
	lea	dosname(pc),a1
	moveq	#36,d0
	jsr	-552(a6)		; OpenLibrary
	move.l	d0,a5
	tst.l	d0
	beq.s	.out
	move.l	d0,a6
	lea	msg(pc),a0
	move.l	a0,d1
	jsr	-948(a6)		; PutStr
	jsr	-60(a6)			; Output
	move.l	d0,d1
	move.l	a3,d2
	jsr	-48(a6)			; Write(args)
	; a loop with mul/div and a bitfield (68020)
	moveq	#0,d4
	move.l	#100000,d5
.l:	add.l	d5,d4
	mulu.l	#3,d4
	divul.l	#7,d6:d4
	bfextu	d4{4:8},d7
	subq.l	#1,d5
	bne.s	.l
	move.l	d4,-(sp)
	move.l	sp,d2
	lea	fmt(pc),a0
	move.l	a0,d1
	jsr	-954(a6)		; VPrintf
	addq.l	#4,sp
	move.l	a5,a1
	move.l	4.w,a6
	jsr	-414(a6)
.out:	moveq	#0,d0
	rts
dosname: dc.b	"dos.library",0
msg:	dc.b	"Hello from AmigaOS 3.x 68k code on QRXOS3",10,0
fmt:	dc.b	"loop result %ld",10,0
	even
