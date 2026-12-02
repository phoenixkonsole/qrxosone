# appstream-lite (qrx/appstream-lite): GIMP's AppStream calls; extensions stay off
rm -rf "$B"; mkdir -p "$B" && cd "$B"
m68k64-aros-cc $GIMP_OPT_CFLAGS $(m68k64-aros-pkg-config --cflags gio-2.0) -c "$S/appstream.c" -o appstream.o
m68k64-aros-ar rcs libappstream.a appstream.o
install -D -m644 libappstream.a "$GIMP_STAGE/lib/libappstream.a"
install -D -m644 "$S/appstream.h" "$GIMP_STAGE/include/appstream/appstream.h"
cat > "$GIMP_STAGE/lib/pkgconfig/appstream.pc" <<EOP
prefix=$GIMP_PREFIX
libdir=\${prefix}/lib
includedir=\${prefix}/include
Name: appstream
Description: appstream-lite for QRX OS One 64 (no metadata parsing)
Version: 1.0.0
Requires: gio-2.0
Libs: -L\${libdir} -lappstream
Cflags: -I\${includedir}/appstream
EOP
