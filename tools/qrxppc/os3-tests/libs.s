; QRXOS3 test: rexxsyslib, commodities and lowlevel
	section code,code
start:	move.l	4.w,a6
	lea	rexxname(pc),a1
	moveq	#36,d0
	jsr	-552(a6)
	move.l	d0,d7			; RexxSysBase
	beq	.out
	lea	cxname(pc),a1
	moveq	#37,d0
	jsr	-552(a6)
	move.l	d0,a4			; CxBase
	lea	llname(pc),a1
	moveq	#40,d0
	jsr	-552(a6)
	move.l	d0,a3			; LowLevelBase
	; rexxsyslib: an argstring, its length; a RexxMsg and IsRexxMsg
	move.l	d7,a6
	lea	word(pc),a0
	moveq	#5,d0
	jsr	-126(a6)		; CreateArgstring
	move.l	d0,a2
	move.l	a2,a0
	jsr	-138(a6)		; LengthArgstring
	move.l	d0,d2
	suba.l	a0,a0
	suba.l	a1,a1
	moveq	#0,d0
	jsr	-144(a6)		; CreateRexxMsg
	move.l	d0,d3
	move.l	d0,a0
	jsr	-168(a6)		; IsRexxMsg
	move.l	d0,d4
	move.l	d3,a0
	jsr	-150(a6)		; DeleteRexxMsg
	; commodities: a unique broker twice, the second fails with CBERR_DUP (2)
	move.l	a4,a6
	lea	nb(pc),a0
	lea	err(pc),a1
	move.l	a1,d0
	jsr	-36(a6)			; CxBroker
	move.l	d0,d5
	lea	nb(pc),a0
	lea	err(pc),a1
	move.l	a1,d0
	jsr	-36(a6)			; CxBroker again
	move.l	d0,d6
	move.l	d5,a0
	jsr	-48(a6)			; DeleteCxObj
	; lowlevel: port 1 reads as a joystick, no key down
	move.l	a3,a6
	moveq	#1,d0
	jsr	-30(a6)			; ReadJoyPort
	move.l	d0,-(sp)
	jsr	-48(a6)			; GetKey
	move.l	d0,-(sp)
	move.l	err(pc),-(sp)
	tst.l	d6
	seq	d6
	ext.w	d6
	ext.l	d6
	move.l	d6,-(sp)		; second broker refused
	tst.l	d5
	sne	d5
	ext.w	d5
	ext.l	d5
	move.l	d5,-(sp)
	move.l	d4,-(sp)
	move.l	d2,-(sp)
	move.l	a2,-(sp)
	move.l	4.w,a6
	lea	dosname(pc),a1
	moveq	#36,d0
	jsr	-552(a6)
	move.l	d0,a6
	lea	fmt(pc),a0
	move.l	a0,d1
	move.l	sp,d2
	jsr	-954(a6)		; VPrintf
	lea	32(sp),sp
.out:	moveq	#0,d0
	rts
nb:	dc.b	5,0			; NB_VERSION
	dc.l	bname,bname,bname
	dc.w	1			; NBU_UNIQUE
	dc.w	0
	dc.b	0,0
	dc.l	0,0
err:	dc.l	-1
word:	dc.b	"hello",0
bname:	dc.b	"QRXOS3 test",0
rexxname: dc.b	"rexxsyslib.library",0
cxname:	dc.b	"commodities.library",0
llname:	dc.b	"lowlevel.library",0
dosname: dc.b	"dos.library",0
fmt:	dc.b	"rexx %s len %ld isrexx %ld cx %ld dup %ld err %ld key %lx joy %lx",10,0
	even
