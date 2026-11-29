# OpenGL for QRX OS One 64: the guest library of the board's GL 2.1 door (tools/qrxgl68k/guest,
# service 8), as libGL.a and libGLU.a in the staging root. Coin3D and Qt link it; the host's GPU
# draws. (The SDK's libGL.a is the stub of gl.library, which AROS 64 does not have.)
G="$QRX_REPO/tools/qrxgl68k/guest"
rm -rf "$B"; mkdir -p "$B" && cd "$B"
for f in qgl qgl_gen; do m68k64-aros-cc $FC_OPT_CFLAGS -w -c "$G/$f.c" -o $f.o; done
m68k64-aros-cc $FC_OPT_CFLAGS -w -c "$G/qgl_glu.c" -o qgl_glu.o
# the ARB buffer functions under their own names (qrx/qgl/qglarb.c)
m68k64-aros-cc $FC_OPT_CFLAGS -c "$FC_TOOLS/qrx/qgl/qglarb.c" -o qglarb.o
m68k64-aros-ar rcs libGL.a qgl.o qgl_gen.o qglarb.o
m68k64-aros-ar rcs libGLU.a qgl_glu.o
install -D -m644 libGL.a "$FC_STAGE/lib/libGL.a"
install -D -m644 libGLU.a "$FC_STAGE/lib/libGLU.a"
install -D -m644 "$G/qgl_api.h" "$FC_STAGE/include/qgl_api.h"
mkdir -p "$FC_STAGE/include/GL"
cp "$QRX_SDK/include/GL/gl.h" "$QRX_SDK/include/GL/glext.h" "$QRX_SDK/include/GL/glu.h" "$FC_STAGE/include/GL/"
