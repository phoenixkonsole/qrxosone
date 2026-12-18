; QRXOS3 test: a library call through the 0 base of a failed OpenLibrary is reported by name
	section code,code
start:	move.l	4.w,a6
	lea	name(pc),a1
	moveq	#3,d0
	jsr	-552(a6)		; OpenLibrary: not there
	move.l	d0,a6
	jsr	-60(a6)			; through the 0 base
	moveq	#0,d0
	rts
name:	dc.b	"nosuch.library",0
	even
