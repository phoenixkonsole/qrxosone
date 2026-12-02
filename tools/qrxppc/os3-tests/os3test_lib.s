; os3test.library: a 68k library with a RomTag and an auto-init table (relative vectors,
; InitStruct data, an init function), for QRXOS3's loader of 68k libraries (test_os3.sh)
	section code,code
	moveq	#-1,d0			; not a program
	rts
romtag:	dc.w	$4AFC
	dc.l	romtag,endskip
	dc.b	$80,7,9,0		; RTF_AUTOINIT, version 7, NT_LIBRARY, priority 0
	dc.l	libname,idstring,inittab
endskip:
libname: dc.b	"os3test.library",0
idstring: dc.b	"os3test 7.1 (2.12.2026)",13,10,0
	even
inittab: dc.l	40,vectors,structinit,initfunc
vectors: dc.w	-1
	dc.w	l_open-vectors,l_close-vectors,l_expunge-vectors,l_null-vectors
	dc.w	l_add-vectors,l_magic-vectors
	dc.w	-1
structinit:
	dc.b	$a0,8,9,0		; INITBYTE ln_Type, NT_LIBRARY
	dc.b	$80,10			; INITLONG ln_Name
	dc.l	libname
	dc.b	$a0,14,6,0		; INITBYTE lib_Flags
	dc.b	$90,20,0,7		; INITWORD lib_Version 7
	dc.b	$90,22,0,1		; INITWORD lib_Revision 1
	dc.b	$80,24			; INITLONG lib_IdString
	dc.l	idstring
	dc.b	0
	even
initfunc:				; D0 base, A0 seglist, A6 SysBase
	move.l	d0,a1
	move.l	a6,34(a1)		; keep SysBase
	move.l	#$12345678,38(a1)
	rts
l_open:	addq.w	#1,32(a6)		; lib_OpenCnt
	move.l	a6,d0
	rts
l_close: subq.w	#1,32(a6)
	moveq	#0,d0
	rts
l_expunge:
l_null:	moveq	#0,d0
	rts
l_add:	add.l	d1,d0			; Add(D0, D1)
	rts
l_magic: move.l	38(a6),d0		; what the init function stored
	rts
