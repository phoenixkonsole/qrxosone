#!/bin/bash
# Builds libqrxvlccompat.a into $VLC_WORK/sysroot/lib: the POSIX functions VLC needs on AROS 64.
# It holds the QRX OS One compat sources of the Rust port (tools/armithlon/rust/compat: sockets
# over the board's network service, poll, pread/pwrite, host entropy, wide characters) and
# src/compat/qrxvlccompat.c (signal masks, getnameinfo, writev/readv).
set -eu
. "$(dirname "$0")/env.sh"
qrx_mk_toolchain
R=$VLC_REPO/tools/armithlon/rust/compat
T=$VLC_WORK/build/compat; mkdir -p "$T" "$PREFIX/lib" "$PREFIX/include"
# the file list of the shared library's own build script, so new files there come along
RC=$(sed -n 's/^for c in \(.*\); do$/\1/p' "$R/build-compat.sh" | head -1)
[ -n "$RC" ] || { echo "no file list in $R/build-compat.sh"; exit 1; }
rm -f "$T"/*.o
for c in $(for f in $RC; do echo "$R/$f.c"; done); do
  m68k64-aros-clang $QRX_CFLAGS -Wall -c "$c" -o "$T/$(basename "$c" .c).o"
done
# what the shared library defines already is not built again from qrxvlccompat.c
HAVE=$(m68k64-aros-nm --defined-only "$T"/*.o | awk '$2 ~ /[TWDBC]/ && $3 ~ /^[A-Za-z_][A-Za-z0-9_]*$/ {print "-DQRX_HAVE_" $3}' | sort -u | tr '\n' ' ')
m68k64-aros-clang $QRX_CFLAGS -Wall $HAVE -c "$VLC_HERE/src/compat/qrxvlccompat.c" -o "$T/qrxvlccompat.o"
rm -f "$PREFIX/lib/libqrxvlccompat.a"
m68k64-aros-ar rcs "$PREFIX/lib/libqrxvlccompat.a" "$T"/*.o
cp "$VLC_HERE/src/compat/qrx_posix.h" "$PREFIX/include/"
echo "built $PREFIX/lib/libqrxvlccompat.a"
