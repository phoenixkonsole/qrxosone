# our C library additions (qrx/libc), linked into every program after they are built (env.sh):
# swscanf/vswscanf, pause, cfmakeraw, tcsendbreak, which AROS 64 lacks
rm -rf "$B"; mkdir -p "$B" && cd "$B"
for f in "$S"/*.c; do m68k64-aros-cc $FC_OPT_CFLAGS -c "$f" -o "$(basename "$f" .c).o"; done
m68k64-aros-ar rcs libqrxlibc.a *.o
install -D -m644 libqrxlibc.a "$PS_STAGE/lib/libqrxlibc.a"
rm -f "$PS_STAGE/lib/libqrxwscanf.a"
# an empty libdl.a, as musl has one: dlopen/dlsym are libqrxaroscompat's, but wx-config names -ldl
# and PrusaSlicer's FindwxWidgets checks that every -l library exists
m68k64-aros-ar rcs libdl.a
install -D -m644 libdl.a "$PS_STAGE/lib/libdl.a"
