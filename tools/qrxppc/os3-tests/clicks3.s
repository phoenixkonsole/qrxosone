; QRXOS3 test: a window with a GadTools menu strip that prints the IDCMP_MOUSEBUTTONS and CLOSEWINDOW
; messages it gets
	section code,code
start:	move.l	4.w,a6
	lea	intname(pc),a1
	moveq	#36,d0
	jsr	-552(a6)
	move.l	d0,a5			; IntuitionBase
	lea	dosname(pc),a1
	moveq	#36,d0
	jsr	-552(a6)
	move.l	d0,a4			; DOSBase
	move.l	a5,a6
	sub.l	a0,a0
	lea	tags(pc),a1
	jsr	-606(a6)		; OpenWindowTagList
	move.l	d0,d7
	beq	.out
	; the menus: CreateMenusA, GetVisualInfoA(screen), LayoutMenusA, SetMenuStrip
	move.l	4.w,a6
	lea	gtname(pc),a1
	moveq	#39,d0
	jsr	-552(a6)
	move.l	d0,a3			; GadToolsBase
	move.l	a3,a6
	lea	newmenu(pc),a0
	sub.l	a1,a1
	jsr	-48(a6)			; CreateMenusA
	move.l	d0,menus
	move.l	d7,a0
	move.l	46(a0),a0		; WScreen
	sub.l	a1,a1
	jsr	-126(a6)		; GetVisualInfoA
	move.l	d0,a1
	move.l	menus(pc),a0
	sub.l	a2,a2
	jsr	-66(a6)			; LayoutMenusA
	move.l	a5,a6
	move.l	d7,a0
	move.l	menus(pc),a1
	jsr	-264(a6)		; SetMenuStrip
	moveq	#6,d6			; six messages, then end
.wait:	move.l	d7,a0
	move.l	86(a0),a2		; UserPort
	moveq	#0,d0
	move.b	15(a2),d1
	bset	d1,d0
	move.l	4.w,a6
	jsr	-318(a6)		; Wait
.get:	move.l	a2,a0
	jsr	-372(a6)		; GetMsg
	tst.l	d0
	beq.s	.wait
	move.l	d0,a3
	move.l	20(a3),d2		; Class
	moveq	#0,d3
	move.w	24(a3),d3		; Code
	move.w	32(a3),d4		; MouseX
	ext.l	d4
	move.w	34(a3),d5		; MouseY
	ext.l	d5
	move.l	a3,a1
	jsr	-378(a6)		; ReplyMsg
	movem.l	d2-d5,-(sp)
	move.l	sp,d2
	lea	fmt(pc),a0
	move.l	a0,d1
	move.l	a4,a6
	jsr	-954(a6)		; VPrintf
	lea	16(sp),sp
	move.l	4.w,a6
	subq.l	#1,d6
	bne.s	.get
	move.l	a5,a6
	move.l	d7,a0
	jsr	-72(a6)			; CloseWindow
.out:	moveq	#0,d0
	rts
	even
tags:	dc.l	$80000064,100		; WA_Left
	dc.l	$80000065,100		; WA_Top
	dc.l	$80000066,300		; WA_Width
	dc.l	$80000067,200		; WA_Height
	dc.l	$8000006a,$208		; WA_IDCMP: MOUSEBUTTONS|CLOSEWINDOW
	dc.l	$8000006e,title		; WA_Title
	dc.l	$80000082,1		; WA_DragBar
	dc.l	$80000083,1		; WA_CloseGadget
	dc.l	$80000084,1		; WA_DepthGadget
	dc.l	0
menus:	dc.l	0
newmenu: dc.b	1,0
	dc.l	mtitle,0
	dc.w	0
	dc.l	0,0
	dc.b	2,0
	dc.l	mitem,mkey
	dc.w	0
	dc.l	0,0
	dc.b	0,0
	dc.l	0,0
	dc.w	0
	dc.l	0,0
mtitle:	dc.b	"Projekt",0
mitem:	dc.b	"Ende",0
mkey:	dc.b	"Q",0
gtname:	dc.b	"gadtools.library",0
	even
intname: dc.b	"intuition.library",0
dosname: dc.b	"dos.library",0
title:	dc.b	"QRXOS3 Klicktest",0
fmt:	dc.b	"IDCMP %lx code %lx at %ld,%ld",10,0
	even
