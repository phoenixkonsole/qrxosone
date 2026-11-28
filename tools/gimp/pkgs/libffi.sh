# libffi with the m68k64 port (patches/libffi: src/m68k64). Built directly: configure does not
# know the target, and only the C files of the port and the generic part are needed.
mkdir -p "$B/include" && cd "$B"
V=$(sed -n 's/^AC_INIT(\[libffi\], *\[\([0-9.]*\)\].*/\1/p' "$S/configure.ac")
NUM=$(echo "$V" | awk -F. '{printf "%d%03d%02d", $1, $2, $3}')
sed -e "s/@VERSION@/$V/; s/@FFI_VERSION_STRING@/$V/; s/@FFI_VERSION_NUMBER@/$NUM/" \
    -e 's/@TARGET@/M68K64/; s/@HAVE_LONG_DOUBLE@/0/; s/@FFI_EXEC_TRAMPOLINE_TABLE@/0/' \
    "$S/include/ffi.h.in" > include/ffi.h
cp "$S/src/m68k64/ffitarget.h" include/
cat > include/fficonfig.h <<EOC
#define STDC_HEADERS 1
#define HAVE_MEMCPY 1
#define HAVE_STDINT_H 1
#define HAVE_INTTYPES_H 1
#define HAVE_ALLOCA_H 1
#define SIZEOF_DOUBLE 8
#define SIZEOF_LONG_DOUBLE 8
#define SIZEOF_SIZE_T 8
#define WORDS_BIGENDIAN 1
#define FFI_HIDDEN __attribute__((visibility("hidden")))
#define EH_FRAME_FLAGS "a"
#define VERSION "$V"
EOC
for f in prep_cif types raw_api java_raw_api m68k64/ffi; do
  m68k64-aros-cc $GIMP_OPT_CFLAGS -Iinclude -I"$S/include" -c "$S/src/$f.c" -o "$(basename $f).o"
done
m68k64-aros-ar rcs libffi.a *.o
install -D -m644 libffi.a "$GIMP_STAGE/lib/libffi.a"
install -D -m644 include/ffi.h "$GIMP_STAGE/include/ffi.h"; install -m644 include/ffitarget.h "$GIMP_STAGE/include/"
cat > "$GIMP_STAGE/lib/pkgconfig/libffi.pc" <<EOP
prefix=$GIMP_PREFIX
libdir=\${prefix}/lib
includedir=\${prefix}/include
Name: libffi
Description: Library supporting Foreign Function Interfaces
Version: $V
Libs: -L\${libdir} -lffi
Cflags: -I\${includedir}
EOP
