# our iconv (qrx/iconv), header in qrx/include
rm -rf "$B"; mkdir -p "$B" && cd "$B"
m68k64-aros-cc $GIMP_OPT_CFLAGS -c "$S/qrxiconv.c" -o qrxiconv.o
m68k64-aros-ar rcs libiconv.a qrxiconv.o
install -D -m644 libiconv.a "$GIMP_STAGE/lib/libiconv.a"
