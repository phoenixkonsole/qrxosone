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
for c in "$R/qrxaroscompat.c" "$R/qrxnet.c" "$R/qrxwchar.c" "$VLC_HERE/src/compat/qrxvlccompat.c"; do
  m68k64-aros-clang $QRX_CFLAGS -Wall -c "$c" -o "$T/$(basename "$c" .c).o"
done
rm -f "$PREFIX/lib/libqrxvlccompat.a"
m68k64-aros-ar rcs "$PREFIX/lib/libqrxvlccompat.a" "$T"/*.o
cp "$VLC_HERE/src/compat/qrx_posix.h" "$PREFIX/include/"
echo "built $PREFIX/lib/libqrxvlccompat.a"
