#!/bin/bash
# Builds PawHub's libraries: mbedTLS 3.6.8 (TLS for https remotes) and libgit2 1.9.7 (git), static,
# for QRX OS One 64 (default) or, with "host", for the build host (tests of the server).
# Also libqrxaroscompat from the current sources in tools/armithlon/rust/compat (sockets over the
# board's host door, file descriptors), as the Code - OSS port does.
# Output: $PAWHUB_WORK/{aros,host}/prefix/{include,lib}
#   build-deps.sh [host]
set -euo pipefail
. "$(dirname "$0")/env.sh"
T=${1:-aros}
UP=$PAWHUB_REPO/upstream/pawhub
SRC=$PAWHUB_WORK/src
mkdir -p "$SRC"
(cd "$UP" && sha256sum -c --quiet SHA256SUMS)
for a in libgit2-$LIBGIT2_VERSION mbedtls-$MBEDTLS_VERSION; do
  if [ ! -d "$SRC/$a" ]; then
    xz -dc "$UP/$a.tar.xz" | tar -x -C "$SRC"
    for p in "$PAWHUB_HERE"/patches/${a%%-*}/*.patch; do
      [ -f "$p" ] || continue; echo "patch: $(basename "$p")"; patch -p1 -s -d "$SRC/$a" < "$p"
    done
  fi
done
B=$PAWHUB_WORK/$T; P=$B/prefix; mkdir -p "$P/lib" "$P/include"
CM=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$P")
if [ "$T" = aros ]; then
  qrx_fix_llvm
  C=$PAWHUB_REPO/tools/armithlon/rust/compat
  mkdir -p "$B/compat"
  for c in qrxaroscompat qrxnet qrxfd; do
    "$PAWHUB_HERE/cross/m68k64-aros-cc" -O2 -Wall -Wno-unused-function -c "$C/$c.c" -o "$B/compat/$c.o"
  done
  rm -f "$P/lib/libqrxaroscompat.a"
  "$QRX_LLVM/bin/llvm-ar" rcs "$P/lib/libqrxaroscompat.a" "$B"/compat/*.o
  # NO_MMAP: libgit2 reads pack windows into memory (AROS has no MMU to map files with)
  CM+=(-DCMAKE_TOOLCHAIN_FILE="$PAWHUB_HERE/cross/toolchain.cmake"
       -DCMAKE_C_FLAGS_RELEASE="$QRX_CFLAGS -DNDEBUG -DNO_MMAP")
else
  CM+=(-DCMAKE_C_FLAGS_RELEASE="-O2 -g -DNDEBUG" -DCMAKE_POSITION_INDEPENDENT_CODE=ON)
fi
# mbedTLS: the library only; config: TLS 1.2 + 1.3 client, no server/DTLS (configs/pawhub-mbedtls.h)
cmake -S "$SRC/mbedtls-$MBEDTLS_VERSION" -B "$B/mbedtls" "${CM[@]}" -DENABLE_PROGRAMS=OFF -DENABLE_TESTING=OFF \
  -DMBEDTLS_FATAL_WARNINGS=OFF -DUSE_SHARED_MBEDTLS_LIBRARY=OFF -DUSE_STATIC_MBEDTLS_LIBRARY=ON \
  -DMBEDTLS_USER_CONFIG_FILE="$PAWHUB_HERE/configs/pawhub-mbedtls.h" >/dev/null
ninja -C "$B/mbedtls" install >/dev/null
# libgit2: HTTPS with mbedTLS, SHA-1 with collision detection (as git), no SSH (GitHub Desktop
# uses HTTPS), builtin regex and HTTP parser, bundled zlib, no threads-unsafe globals
cmake -S "$SRC/libgit2-$LIBGIT2_VERSION" -B "$B/libgit2" "${CM[@]}" -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTS=OFF \
  -DBUILD_CLI=OFF -DBUILD_EXAMPLES=OFF -DUSE_HTTPS=mbedTLS -DUSE_SHA1=CollisionDetection -DUSE_SHA256=Builtin \
  -DUSE_SSH=OFF -DUSE_NTLMCLIENT=OFF -DUSE_GSSAPI=OFF -DUSE_ICONV=OFF -DREGEX_BACKEND=builtin \
  -DUSE_HTTP_PARSER=builtin -DUSE_BUNDLED_ZLIB=ON -DUSE_THREADS=ON -DUSE_NSEC=OFF \
  -DMBEDTLS_INCLUDE_DIR="$P/include" -DMBEDTLS_LIBRARY="$P/lib/libmbedtls.a" \
  -DMBEDX509_LIBRARY="$P/lib/libmbedx509.a" -DMBEDCRYPTO_LIBRARY="$P/lib/libmbedcrypto.a" \
  -DCMAKE_FIND_ROOT_PATH="$P" > "$B/libgit2.configure.log"
grep -E "^ \* " "$B/libgit2.configure.log" || true
ninja -C "$B/libgit2" install >/dev/null
ls -l "$P"/lib/*.a
