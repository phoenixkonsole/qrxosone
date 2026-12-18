; QRXOS3 test: locale.library follows the system's language (QRX_LOCALE, Sys/locale.prefs):
; the Locale's language, a day's name, and a string of PROGDIR:Catalogs/<language>/test.catalog
	section code,code
start:	move.l	4.w,a6
	lea	dosname(pc),a1
	moveq	#36,d0
	jsr	-552(a6)		; OpenLibrary
	move.l	d0,a5			; DOSBase
	lea	locname(pc),a1
	moveq	#38,d0
	jsr	-552(a6)
	move.l	d0,a4			; LocaleBase
	beq	.out
	move.l	a4,a6
	suba.l	a0,a0
	jsr	-156(a6)		; OpenLocale(NULL)
	move.l	d0,a3
	move.l	4(a3),d1		; loc_LanguageName
	bsr	puts
	move.l	a3,a0
	moveq	#2,d0			; DAY_2: Monday
	jsr	-78(a6)			; GetLocaleStr
	move.l	d0,d1
	bsr	puts
	move.l	a3,a0
	lea	catname(pc),a1
	suba.l	a2,a2
	jsr	-150(a6)		; OpenCatalogA
	move.l	d0,d7
	move.l	d7,a0
	moveq	#1,d0
	lea	dflt1(pc),a1
	jsr	-72(a6)			; GetCatalogStr(cat, 1, "Hello")
	move.l	d0,d1
	bsr	puts
	move.l	d7,a0
	moveq	#7,d0
	lea	dflt7(pc),a1
	jsr	-72(a6)			; GetCatalogStr(cat, 7, "missing"): not in the catalog
	move.l	d0,d1
	bsr	puts
	move.l	d7,a0
	jsr	-36(a6)			; CloseCatalog
.out:	moveq	#0,d0
	rts
puts:	move.l	a6,-(sp)		; PutStr(d1), then a newline
	move.l	a5,a6
	jsr	-948(a6)
	lea	nl(pc),a0
	move.l	a0,d1
	jsr	-948(a6)
	move.l	(sp)+,a6
	rts
dosname: dc.b	"dos.library",0
locname: dc.b	"locale.library",0
catname: dc.b	"test.catalog",0
dflt1:	dc.b	"Hello",0
dflt7:	dc.b	"missing",0
nl:	dc.b	10,0
	even
