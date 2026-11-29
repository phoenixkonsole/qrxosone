# our swscanf/vswscanf (qrx/wscanf), linked into every program after it is built (env.sh)
rm -rf "$B"; mkdir -p "$B" && cd "$B"
m68k64-aros-cc $FC_OPT_CFLAGS -c "$S/qrxwscanf.c" -o qrxwscanf.o
m68k64-aros-ar rcs libqrxwscanf.a qrxwscanf.o
install -D -m644 libqrxwscanf.a "$PS_STAGE/lib/libqrxwscanf.a"
