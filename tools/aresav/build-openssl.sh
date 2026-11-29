#!/bin/bash
# Builds OpenSSL 3.5.5 (libcrypto and libssl, static) for QRX OS One 64 into the staging root.
# Target qrx-aros-m68k64 (openssl/50-qrx-aros.conf): LP64, big endian, pthreads, C code only (OpenSSL
# has no m68k assembler). Seeding from getentropy(), which libqrxaroscompat takes from the host's
# getentropy() (board op 19, cryptographic). Left out what ClamAV does not use and AROS cannot do:
# shared libraries and modules, DSO, engines, async (ucontext), sockets/QUIC (ClamAV's updates come
# through the host, see README), the console UI, secure memory (mlock), legacy provider, apps, tests.
set -eu
. "$(dirname "$0")/env.sh"
ares_link_lld
cd "$OPENSSL_SRC"
[ -f Makefile ] && make clean >/dev/null 2>&1 || true
./Configure qrx-aros-m68k64 --config="$ARES_TOOLS/openssl/50-qrx-aros.conf" --prefix="$GIMP_PREFIX" --libdir=lib \
  --with-rand-seed=getrandom no-shared no-dso no-module no-asm no-async no-engine no-tests no-apps no-docs \
  no-ui-console no-afalgeng no-secure-memory no-sock no-quic no-legacy \
  "CFLAGS=$ARES_OPT_CFLAGS" > "$ARES_WORK/openssl-configure.log"
make -j"$(nproc)" build_libs > "$ARES_WORK/openssl-build.log" 2>&1 || { tail -30 "$ARES_WORK/openssl-build.log"; exit 1; }
make install_dev DESTDIR="$GIMP_DESTDIR" >> "$ARES_WORK/openssl-build.log" 2>&1
echo "OpenSSL $OPENSSL_VERSION: $(ls "$ARES_STAGE/lib"/lib{crypto,ssl}.a | xargs -n1 basename | tr '\n' ' ')"
