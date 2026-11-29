# CPython 3.13.7 for QRX OS One 64, embedded in FreeCAD: libpython3.13.a with every extension
# module built in (MODULE_BUILDTYPE=static, no dynamic loading), and the standard library,
# compiled to .pyc on the build machine (the same 3.13 bytecode) so the target only reads it.
(cd "$S" && autoconf -f)
rm -rf "$B"; mkdir -p "$B" && cd "$B"
HOSTPY=$(command -v python3.13 || command -v python3)
PKG_CONFIG="$CROSS/m68k64-aros-pkg-config" CONFIG_SITE="$FC_TOOLS/qrx/python/config.site" MODULE_BUILDTYPE=static \
CC="$CROSS/m68k64-aros-cc" CXX="$CROSS/m68k64-aros-c++" AR="$CROSS/m68k64-aros-ar" RANLIB="$CROSS/m68k64-aros-ranlib" \
READELF="$CROSS/m68k64-aros-readelf" CFLAGS="$FC_OPT_CFLAGS" LDFLAGS="-L$FC_STAGE/lib" CPPFLAGS="-I$FC_STAGE/include" \
"$S/configure" --host=m68k-unknown-aros --build=x86_64-pc-linux-gnu --prefix="$FC_PREFIX" \
  --disable-shared --with-build-python="$HOSTPY" --without-ensurepip --disable-test-modules \
  --with-pymalloc --without-mimalloc --without-doc-strings --disable-ipv6 --with-computed-gotos \
  --with-lto=no --without-readline --with-tzpath="$FC_PREFIX/share/zoneinfo"
make -j"$(nproc)" libpython3.13.a python
# checksharedmods would import the target's modules with the build machine's Python: skipped
make -o checksharedmods -o sharedmods altbininstall libinstall inclinstall libainstall DESTDIR="$FC_DESTDIR" \
  ENSUREPIP=no COMPILEALL_OPTS=-j0
# the bytecode for the target, by the build machine's 3.13 (same magic number)
"$HOSTPY" -m compileall -q -j0 "$FC_STAGE/lib/python3.13" || true
