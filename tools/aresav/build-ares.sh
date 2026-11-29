#!/bin/bash
# Builds ARES AV (src/: the window, the shell commands, the engine layer) against libclamav and puts
# the system folder together in $ARES_OUT (SYS:ARES on QRX OS One 64):
#   ARESAV            the program (window, DAEMON, SCAN/UPDATE/INFO, the port "ARES")
#   Certs/clamav.crt  ClamAV's certificate for the signed databases (.sign files, ClamAV 1.5)
#   Signatures/       the databases (filled by ARESAV UPDATE through the host, or by hand)
#   Quarantine/
#   C/ARESAntivirus   the old name (QRX Web's download check): a few KB, hands on to ARESAV
#                     (build-qrxos64.sh puts it into SYS:C)
# Needs build-deps.sh and build-clamav.sh first.
set -eu
. "$(dirname "$0")/env.sh"
ares_link_lld
B=$ARES_WORK/build/ares
mkdir -p "$B" "$ARES_OUT/Certs" "$ARES_OUT/Signatures" "$ARES_OUT/Quarantine" "$ARES_OUT/C"
CF=($ARES_OPT_CFLAGS -Wall -Wno-unused-function -I"$ARES_STAGE/include" -I"$ARES_TOOLS/src"
    -DARES_VERSION_STR="\"$ARES_VERSION\"" -I"$CLAMAV_SRC/libclamunrar_iface")
objs=()
for c in ares_engine ares_cli ares_unrar ARESAV; do
  m68k64-aros-cc "${CF[@]}" -c "$ARES_TOOLS/src/$c.c" -o "$B/$c.o"
  objs+=("$B/$c.o")
done
# libclamav first, then what it uses; the Rust part (staticlib) brings its own std
L=$ARES_STAGE/lib
[ -f "$QRX_SDK/lib/libpthread.qrx" ] || { echo "AROS 64's libpthread.a lacks the TLS fix: run build-deps.sh"; exit 1; }
m68k64-aros-cc -o "$B/ARESAV" "${objs[@]}" "$L/libclamav_static.a" "$L/libclamav_rust.a" "$L/libclamav_static.a" \
  "$L/libmspack.a" "$L/libssl.a" "$L/libcrypto.a" "$L/libxml2.a" "$L/libpcre2-8.a" "$L/libjson-c.a" \
  "$L/libarchive.a" "$L/liblzma.a" "$L/libbz2.a" "$L/libz.a" "$L/libiconv.a" -lm
"$QRX_LLVM/bin/llvm-strip" --strip-debug -o "$ARES_OUT/ARESAV" "$B/ARESAV"
cp "$CLAMAV_SRC/certs/clamav.crt" "$ARES_OUT/Certs/"
m68k64-aros-cc $ARES_OPT_CFLAGS -Wall -I"$ARES_TOOLS/src" -o "$B/ARESAntivirus" "$ARES_TOOLS/src/ARESAntivirus.c"
"$QRX_LLVM/bin/llvm-strip" --strip-debug -o "$ARES_OUT/C/ARESAntivirus" "$B/ARESAntivirus"
echo "ARES AV in $ARES_OUT: $(du -h "$ARES_OUT/ARESAV" | cut -f1) ARESAV"
