# CPython 3.13.7 for QRX OS One 64, embedded in PawCAD: libpython3.13.a with every extension
# module built in (MODULE_BUILDTYPE=static, no dynamic loading), and the standard library as one
# stored ZIP of bytecode compiled on the build machine (lib/python313.zip, qrx/python/mkstdlibzip.py).
(cd "$S" && autoconf -f)
rm -rf "$B"; mkdir -p "$B" && cd "$B"
HOSTPY=$(command -v python3.13 || command -v python3)
PKG_CONFIG="$CROSS/m68k64-aros-pkg-config" CONFIG_SITE="$FC_TOOLS/qrx/python/config.site" MODULE_BUILDTYPE=static \
CC="$CROSS/m68k64-aros-cc" CXX="$CROSS/m68k64-aros-c++" AR="$CROSS/m68k64-aros-ar" RANLIB="$CROSS/m68k64-aros-ranlib" \
READELF="$CROSS/m68k64-aros-readelf" CFLAGS="$FC_OPT_CFLAGS" LDFLAGS="-L$FC_STAGE/lib" CPPFLAGS="-I$FC_STAGE/include" \
"$S/configure" --host=m68k-unknown-aros --build=x86_64-pc-linux-gnu --prefix="$FC_PREFIX" \
  --disable-shared --with-build-python="$HOSTPY" --without-ensurepip --disable-test-modules \
  --with-pymalloc --without-mimalloc --without-doc-strings --disable-ipv6 --with-computed-gotos \
  --with-lto=no --without-readline --with-system-expat --with-tzpath="$FC_PREFIX/share/zoneinfo"
make -j"$(nproc)" libpython3.13.a python
# checksharedmods would import the target's modules with the build machine's Python: skipped
make -o checksharedmods -o sharedmods altbininstall libinstall inclinstall libainstall DESTDIR="$FC_DESTDIR" \
  ENSUREPIP=no COMPILEALL_OPTS=-j0
# libpython for embedding: with the helper archive its built-in modules need (HACL* for hashlib),
# so one -lpython3.13 (and -lintl, -lexpat) is all a program links. expat is the one of the
# staging root (--with-system-expat): Python's own copy would clash with it in one program.
L="$FC_STAGE/lib/libpython3.13.a"
rm -rf "$B/merge"; mkdir -p "$B/merge" && (cd "$B/merge" &&
  for a in "$B/Modules/_hacl/libHacl_Hash_SHA2.a"; do
    mkdir x && (cd x && m68k64-aros-ar x "$a" && for o in *.o; do mv "$o" "../pyhelper_$(basename "$a" .a)_$o"; done) && rmdir x
  done)
m68k64-aros-ar rs "$L" "$B"/merge/*.o
# the standard library for the target: bytecode in lib/python313.zip (the package ships this, not
# lib/python3.13, which stays in the staging root for building against)
python3 -I "$FC_TOOLS/qrx/python/mkstdlibzip.py" "$FC_STAGE/lib/python3.13" "$FC_STAGE/lib/python313.zip"
