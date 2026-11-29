# OpenGL 3.3 core for libobs-opengl: the guest library of the board's GL 3.3 door
# (tools/qrxgl68k/guest/qgl3.c, service 13; the same as Firefox's WebRender uses), as libqgl3.a in
# the staging root. The host's GPU draws.
G="$QRX_REPO/tools/qrxgl68k/guest"
rm -rf "$B"; mkdir -p "$B" && cd "$B"
for f in qgl3 qgl3_gen; do "$CROSS/m68k64-aros-cc" $OBS_OPT_CFLAGS -w -c "$G/$f.c" -o $f.o; done
"$CROSS/m68k64-aros-ar" rcs libqgl3.a qgl3.o qgl3_gen.o
install -D -m644 libqgl3.a "$OBS_STAGE/lib/libqgl3.a"
install -D -m644 "$G/qgl3.h" "$OBS_STAGE/include/qgl3.h"
install -D -m644 "$G/qgl3_ids.h" "$OBS_STAGE/include/qgl3_ids.h"
