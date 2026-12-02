; QRXOS3 test: GetConsoleTask/SetConsoleTask (pr_ConsoleTask), as ZodiTV uses them
	section code,code
start:	move.l	4.w,a6
	lea	dosname(pc),a1
	moveq	#36,d0
	jsr	-552(a6)		; OpenLibrary
	move.l	d0,a6
	move.l	#$12340,d1
	jsr	-516(a6)		; SetConsoleTask: the old one
	move.l	d0,d4
	jsr	-510(a6)		; GetConsoleTask: the new one
	move.l	d0,-(sp)
	move.l	d4,d1
	jsr	-516(a6)		; back
	move.l	sp,d2
	lea	fmt(pc),a0
	move.l	a0,d1
	jsr	-954(a6)		; VPrintf
	addq.l	#4,sp
	moveq	#0,d0
	rts
dosname: dc.b	"dos.library",0
fmt:	dc.b	"contask %lx",10,0
	even
