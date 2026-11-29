# bzip2 1.0.8 has only a Makefile: build the library directly
rm -rf "$B"; mkdir -p "$B" && cd "$B"
for f in blocksort huffman crctable randtable compress decompress bzlib; do
  m68k64-aros-cc $GIMP_OPT_CFLAGS -D_FILE_OFFSET_BITS=64 -c "$S/$f.c" -o $f.o
done
m68k64-aros-ar rcs libbz2.a *.o
install -D -m644 libbz2.a "$GIMP_STAGE/lib/libbz2.a"; install -D -m644 "$S/bzlib.h" "$GIMP_STAGE/include/bzlib.h"
cat > "$GIMP_STAGE/lib/pkgconfig/bzip2.pc" <<EOP
prefix=$GIMP_PREFIX
libdir=\${prefix}/lib
includedir=\${prefix}/include
Name: bzip2
Description: bzip2 compression library
Version: 1.0.8
Libs: -L\${libdir} -lbz2
Cflags: -I\${includedir}
EOP
