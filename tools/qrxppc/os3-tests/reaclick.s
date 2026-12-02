; QRXOS3 test: input to a ReAction window - Wait on WINDOW_SigMask, WM_HANDLEINPUT until the button's
; WMHI_GADGETUP or the close gadget; each result is printed
	section code,code
start:	move.l	4.w,a6
	lea	intname(pc),a1
	moveq	#39,d0
	jsr	-552(a6)
	move.l	d0,a5			; IntuitionBase
	lea	winname(pc),a1
	moveq	#44,d0
	jsr	-552(a6)
	move.l	d0,d7			; WindowBase
	beq	.out
	lea	layname(pc),a1
	moveq	#44,d0
	jsr	-552(a6)
	move.l	d0,d6			; LayoutBase
	lea	butname(pc),a1
	moveq	#44,d0
	jsr	-552(a6)
	move.l	d0,a4			; ButtonBase
	lea	labname(pc),a1
	moveq	#44,d0
	jsr	-552(a6)
	; the button: its class from cl_Class of the class library (offset 36)
	move.l	36(a4),a0
	suba.l	a1,a1
	lea	buttags(pc),a2
	move.l	a5,a6
	jsr	-636(a6)		; NewObjectA
	move.l	d0,laytags+12
	; the label: by its public name
	suba.l	a0,a0
	lea	labclass(pc),a1
	lea	labtags(pc),a2
	jsr	-636(a6)
	move.l	d0,laytags+20
	; the layout: by name as well
	suba.l	a0,a0
	lea	laycl(pc),a1
	lea	laytags(pc),a2
	jsr	-636(a6)
	move.l	d0,wintags+12
	; the window: its class from WINDOW_GetClass()
	move.l	d7,a6
	jsr	-30(a6)
	move.l	d0,a0
	suba.l	a1,a1
	lea	wintags(pc),a2
	move.l	a5,a6
	jsr	-636(a6)
	move.l	d0,d5			; the window object
	beq	.out
	; DoMethod(window, WM_OPEN, NULL)
	move.l	d5,a2
	move.l	-4(a2),a0		; OCLASS
	lea	openmsg(pc),a1
	move.l	8(a0),a3		; h_Entry
	jsr	(a3)
	move.l	d0,d4			; the struct Window
	move.l	4.w,a6
	lea	dosname(pc),a1
	moveq	#36,d0
	jsr	-552(a6)
	move.l	d0,a4			; DOSBase
	move.l	a5,a6
	move.l	#$85025002,d0		; GetAttr(WINDOW_SigMask, window, &mask)
	move.l	d5,a0
	lea	idbuf(pc),a1
	jsr	-654(a6)
	moveq	#12,d6			; at most twelve results
.wait:	move.l	idbuf(pc),d0
	move.l	4.w,a6
	jsr	-318(a6)		; Wait
.hi:	move.l	d5,a2			; DoMethod(window, WM_HANDLEINPUT, &code)
	move.l	-4(a2),a0
	lea	himsg(pc),a1
	move.l	8(a0),a3
	jsr	(a3)
	tst.l	d0			; WMHI_LASTMSG
	beq.s	.wait
	move.l	d0,d3
	move.l	code(pc),-(sp)
	move.l	d3,-(sp)
	move.l	sp,d2
	lea	fmt(pc),a0
	move.l	a0,d1
	move.l	a4,a6
	jsr	-954(a6)		; VPrintf
	addq.l	#8,sp
	move.l	d3,d0
	and.l	#$ffff0000,d0
	cmp.l	#$00020000,d0		; WMHI_GADGETUP
	beq.s	.end
	cmp.l	#$00010000,d0		; WMHI_CLOSEWINDOW
	beq.s	.end
	subq.l	#1,d6
	bne.s	.hi
.end:	move.l	d5,a0
	move.l	a5,a6
	jsr	-642(a6)		; DisposeObject
.out:	moveq	#0,d0
	rts
openmsg: dc.l	$570002,0		; WM_OPEN
himsg:	dc.l	$570001,code		; WM_HANDLEINPUT
code:	dc.l	0
idbuf:	dc.l	0
wintags: dc.l	$8000006E,title		; WA_Title
	dc.l	$80000064,100		; WA_Left
	dc.l	$80000065,100		; WA_Top
	dc.l	$80000066,300		; WA_Width
	dc.l	$80000067,120		; WA_Height
	dc.l	$85025005,0		; WINDOW_Layout (filled in)
	dc.l	$80000082,1		; WA_DragBar
	dc.l	$80000084,1		; WA_CloseGadget
	dc.l	$80000083,1		; WA_DepthGadget
	dc.l	$80000089,1		; WA_Activate
	dc.l	0
laytags: dc.l	$85007001,1		; LAYOUT_Orientation: vertical
	dc.l	$85007014,0		; LAYOUT_AddChild: the button
	dc.l	$85007015,0		; LAYOUT_AddImage: the label
	dc.l	0
buttags: dc.l	$80030009,buttext	; GA_Text
	dc.l	$80030010,42		; GA_ID
	dc.l	0
labtags: dc.l	$85006001,labtext	; LABEL_Text
	dc.l	0
title:	dc.b	"ReAction input",0
buttext: dc.b	"_Press me",0
labtext: dc.b	"A 68k program with ReAction classes",0
intname: dc.b	"intuition.library",0
winname: dc.b	"window.class",0
layname: dc.b	"gadgets/layout.gadget",0
butname: dc.b	"gadgets/button.gadget",0
labname: dc.b	"images/label.image",0
labclass: dc.b	"label.image",0
laycl:	dc.b	"layout.gadget",0
dosname: dc.b	"dos.library",0
fmt:	dc.b	"WMHI %lx code %lx",10,0
	even
