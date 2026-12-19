#!/bin/bash
# Builds libclamav 1.5.4 (C and Rust parts, static) for QRX OS One 64 and installs it into the
# staging root. Only the library: the programs of ARES AV are our own (src/), they link it.
#   build-clamav.sh [configure|make]       (default: both)
# Needs fetch.sh and build-deps.sh first.
set -eu
. "$(dirname "$0")/env.sh"
ares_link_lld
# in the work directory: configure tests of the libraries leave files (libnull.a) where they run
mkdir -p "$ARES_WORK" && cd "$ARES_WORK"
B=$ARES_WORK/build/clamav
step=${1:-all}
# cargo through ClamAV's CMake: the custom target by name (RUST_TARGET_PATH), our cargo configuration
# (CARGO_HOME: the AROS crates, release profile), openssl-sys against the static OpenSSL above
export CARGO_HOME=$ARES_WORK/cargo-home RUSTC_BOOTSTRAP=1 RUST_TARGET_PATH=$ARES_RUST_TARGET_DIR
export RUSTFLAGS="-Zunstable-options"
# no OPENSSL_STATIC: with it openssl-sys bundles a copy of libcrypto/libssl into libclamav_rust.a
# (a staticlib takes its static native libraries in), which came before the real one when linking ARESAV
# (an older copy without the hash door, and several MB more); the program links OpenSSL once itself
export OPENSSL_DIR=$ARES_STAGE OPENSSL_NO_VENDOR=1
export OPENSSL_STATIC=0           # "0": link kind dylib, i.e. only named; unset, it picks static when only .a exist

if [ "$step" = all ] || [ "$step" = configure ]; then
  rm -rf "$B"; mkdir -p "$B"
  # the CMake toolchain file of the GIMP port's build (tools/gimp/build.sh writes it)
  cmake -S "$CLAMAV_SRC" -B "$B" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$GIMP_WORK/m68k64-aros.cmake" \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS_RELEASE="-DNDEBUG" -DCMAKE_INSTALL_PREFIX="$GIMP_PREFIX" \
    -DCMAKE_INSTALL_LIBDIR=lib -DPKG_CONFIG_EXECUTABLE="$QRX_REPO/tools/gimp/cross/m68k64-aros-pkg-config" \
    -DRUST_COMPILER_TARGET=m68k64-unknown-aros \
    -DENABLE_LIBCLAMAV_ONLY=ON -DENABLE_STATIC_LIB=ON -DENABLE_SHARED_LIB=OFF -DENABLE_UNRAR=OFF -DUNRAR_LINKED=1 \
    -DENABLE_TESTS=OFF -DENABLE_EXAMPLES=OFF -DENABLE_MAN_PAGES=OFF -DENABLE_DOXYGEN=OFF -DENABLE_SYSTEMD=OFF \
    -DENABLE_MILTER=OFF -DENABLE_CLAMONACC=OFF -DENABLE_JSON_SHARED=OFF -DBYTECODE_RUNTIME=interpreter \
    -DOPENSSL_ROOT_DIR="$ARES_STAGE" -DOPENSSL_USE_STATIC_LIBS=ON \
    -DOPENSSL_CRYPTO_LIBRARY="$ARES_STAGE/lib/libcrypto.a" -DOPENSSL_SSL_LIBRARY="$ARES_STAGE/lib/libssl.a" \
    -DOPENSSL_INCLUDE_DIR="$ARES_STAGE/include" \
    -DZLIB_LIBRARY="$ARES_STAGE/lib/libz.a" -DZLIB_INCLUDE_DIR="$ARES_STAGE/include" \
    -DBZIP2_LIBRARY_RELEASE="$ARES_STAGE/lib/libbz2.a" -DBZIP2_INCLUDE_DIR="$ARES_STAGE/include" \
    -DLIBXML2_LIBRARY="$ARES_STAGE/lib/libxml2.a" -DLIBXML2_INCLUDE_DIR="$ARES_STAGE/include/libxml2" \
    -DPCRE2_LIBRARY="$ARES_STAGE/lib/libpcre2-8.a" -DPCRE2_INCLUDE_DIR="$ARES_STAGE/include" \
    -DJSONC_LIBRARY="$ARES_STAGE/lib/libjson-c.a" -DJSONC_INCLUDE_DIR="$ARES_STAGE/include/json-c" \
    -DIconv_LIBRARY="$ARES_STAGE/lib/libiconv.a" -DIconv_INCLUDE_DIR="$QRX_REPO/tools/gimp/qrx/include" \
    -DIconv_IS_BUILT_IN=OFF \
    -DENABLE_EXTERNAL_MSPACK=ON -DMSPack_LIBRARY="$ARES_STAGE/lib/libmspack.a" -DMSPack_INCLUDE_DIR="$ARES_STAGE/include" \
    -Dtest_run_result=1 -Dtest_run_result__TRYRUN_OUTPUT= -DHAVE_STAT64=0 -DSTAT64_OK=0 \
    > "$ARES_WORK/clamav-configure.log" 2>&1 || { tail -40 "$ARES_WORK/clamav-configure.log"; exit 1; }
  echo "configured: $B"
fi
if [ "$step" = all ] || [ "$step" = make ]; then
  ninja -C "$B" > "$ARES_WORK/clamav-build.log" 2>&1 || { grep -E "error|Error" "$ARES_WORK/clamav-build.log" | head -40; tail -20 "$ARES_WORK/clamav-build.log"; exit 1; }
  DESTDIR="$GIMP_DESTDIR" ninja -C "$B" install >> "$ARES_WORK/clamav-build.log" 2>&1
  echo "libclamav: $(ls "$ARES_STAGE/lib" | grep -E 'clam|mspack' | tr '\n' ' ')"
fi
