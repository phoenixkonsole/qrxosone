# our swscanf/vswscanf (qrx/wscanf), linked into every program after it is built (env.sh)
rm -rf "$B"; mkdir -p "$B" && cd "$B"
m68k64-aros-cc $FC_OPT_CFLAGS -c "$S/qrxwscanf.c" -o qrxwscanf.o
m68k64-aros-ar rcs libqrxwscanf.a qrxwscanf.o
install -D -m644 libqrxwscanf.a "$PS_STAGE/lib/libqrxwscanf.a"
# an empty libdl.a, as musl has one: dlopen/dlsym are libqrxaroscompat's, but wx-config names -ldl
# and PrusaSlicer's FindwxWidgets checks that every -l library exists
m68k64-aros-ar rcs libdl.a
install -D -m644 libdl.a "$PS_STAGE/lib/libdl.a"
