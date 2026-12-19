#!/bin/bash
# The C libraries ClamAV needs (and qrx-iconv, the GIMP port's iconv), built with the package scripts of the GIMP port (tools/gimp/pkgs,
# archives from upstream/gimp) into this port's staging root ($ARES_STAGE), with ARES AV's flags (-O3).
# Then OpenSSL (build-openssl.sh) and the Rust standard library for m68k64-unknown-aros in the
# toolchain's sysroot (tools/armithlon/rust/build-target-std.sh), when it is not there yet.
set -eu
. "$(dirname "$0")/env.sh"
ares_link_lld
# in the work directory: configure tests of the libraries leave files (libnull.a) where they run
mkdir -p "$ARES_WORK" && cd "$ARES_WORK"
# AROS 64's pthread with this branch's fixes (TLS destructors without the key lock, static mutexes set
# up once on SMP): build-pthread.sh rebuilds libpthread.a into the SDK when its marker names an older patch
"$QRX_REPO/tools/armithlon/aros-qrx/build-pthread.sh" \
  "$QRX_REPO/upstream/aros-deadwood/source/deadwood-AROS-master-5b5fd4cfd4f0.tar.xz" "$QRX_LLVM/bin" "$QRX_AROS64"
"$QRX_REPO/tools/gimp/build.sh" zlib bzip2 xz-utils pcre2 libxml2 json-c qrx-iconv libarchive
[ -f "$ARES_STAGE/lib/libcrypto.a" ] || "$ARES_TOOLS/build-openssl.sh"
if ! ls "$QRX_RUST/lib/rustlib/x86_64-unknown-linux-gnu/lib"/libproc_macro-*.rlib >/dev/null 2>&1; then
  QRX_STD_HOST=1 bash "$QRX_REPO/tools/armithlon/rust/build-target-std.sh" "$QRX_RUST"   # host proc_macro
fi
if ! ls "$QRX_RUST/lib/rustlib/m68k64-unknown-aros/lib"/libstd-*.rlib >/dev/null 2>&1; then
  bash "$QRX_REPO/tools/armithlon/rust/build-target-std.sh" "$QRX_RUST" "$ARES_RUST_TARGET_DIR"
fi
# libmspack 0.11 (CAB, CHM, LZX, ...): the Debian archive of ClamAV leaves out the bundled copy
if [ ! -f "$ARES_STAGE/lib/libmspack.a" ]; then
  S=$ARES_WORK/src/libmspack-0.11alpha; rm -rf "$S"; mkdir -p "$ARES_WORK/src"
  tar xzf "$QRX_REPO/upstream/clamav/libmspack_0.11.orig.tar.gz" -C "$ARES_WORK/src"
  (cd "$S" && CC=m68k64-aros-cc AR=m68k64-aros-ar RANLIB=m68k64-aros-ranlib CFLAGS="$ARES_OPT_CFLAGS" \
     ./configure --host=m68k-unknown-aros --build=x86_64-pc-linux-gnu --prefix="$GIMP_PREFIX" \
       --disable-shared --enable-static > "$ARES_WORK/libmspack.log" 2>&1 &&
   make -j"$(nproc)" libmspack.la >> "$ARES_WORK/libmspack.log" 2>&1 &&
   make install-libLTLIBRARIES install-includeHEADERS install-pkgconfigDATA DESTDIR="$GIMP_DESTDIR" >> "$ARES_WORK/libmspack.log" 2>&1) ||
    { tail -20 "$ARES_WORK/libmspack.log"; exit 1; }
  echo "libmspack 0.11: $ARES_STAGE/lib/libmspack.a"
fi
