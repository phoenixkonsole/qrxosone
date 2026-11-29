# Z88OS 15, the solver z88r only: FreeCAD's FEM runs it (femsolver/z88) through subprocess, which
# on AROS starts it with SystemTags (qrx/staticpy/qrxproc.c). Plain C, no threads; built with the
# flags of its make/make_unix_64/z88r.mk.gcc64 (FR_UNIX, double, long).
U="$S/src/z88r/unix"; C="$S/src/z88r/common"
rm -rf "$B"; mkdir -p "$B"
OWN="z88r ale88r who88r wrim88r clr88"
OBJ=""
for f in z88r ale88r dyn88r clr88 jaco88 choy88 m1 m2 cshe88 hexa88 lqua88 qshe88 isod88 tetr88 spur88 \
         stop88r apla88 spla88 hpla88 who88r wlog88r prfl88 wrim88r lan88r z88br z88cr ri588i bhexa88 \
         btetr88 bqshe88 bspla88 bspur88 blqua88 bcshe88 bapla88 bhpla88 ri188r z88a z88ai wria88r z88dr \
         m3 m4 fuvs88 scsh88 shex88 slqu88 sqsh88 siso88 stet88 sspu88 sapl88 sspl88 shpl88 span88 z88er \
         forc88 shaq88 sshq88 shad88 sshd88 shaf88 bshaf88 sshf88 shav88 bshav88 sshv88 man88r timo88 stim88; do
  case " $OWN " in *" $f "*) src="$U/$f.c";; *) src="$C/$f.c";; esac
  "$CROSS/m68k64-aros-cc" $FC_OPT_CFLAGS -std=gnu89 -Wno-implicit-function-declaration -Wno-implicit-int -Wno-return-type -Wno-format -I"$C" -DFR_UNIX -DFR_XDOUB -DFR_XLONG -DFR_LINUX -c "$src" -o "$B/$f.o"
  OBJ="$OBJ $B/$f.o"
done
"$CROSS/m68k64-aros-cc" $FC_OPT_CFLAGS -o "$B/z88r" $OBJ -lm
install -D -m755 "$B/z88r" "$FC_STAGE/bin/z88r"
