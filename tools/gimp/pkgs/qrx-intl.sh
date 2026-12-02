# our libintl (qrx/intl), header in qrx/include
rm -rf "$B"; mkdir -p "$B" && cd "$B"
m68k64-aros-cc $GIMP_OPT_CFLAGS -DQRX_INTL_DEFAULT_DIR="\"$GIMP_PREFIX/share/locale\"" -c "$S/qrxintl.c" -o qrxintl.o
m68k64-aros-ar rcs libintl.a qrxintl.o
install -D -m644 libintl.a "$GIMP_STAGE/lib/libintl.a"
