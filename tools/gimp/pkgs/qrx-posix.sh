# our POSIX additions (qrx/posix), linked into every program by cross/m68k64-aros-cc
rm -rf "$B"; mkdir -p "$B" && cd "$B"
for f in "$S"/*.c; do m68k64-aros-cc $GIMP_OPT_CFLAGS -DQRX_AROS_NATIVE -c "$f" -o "$(basename "$f" .c).o"; done
m68k64-aros-ar rcs libqrxposix.a *.o
install -D -m644 libqrxposix.a "$GIMP_STAGE/lib/libqrxposix.a"
