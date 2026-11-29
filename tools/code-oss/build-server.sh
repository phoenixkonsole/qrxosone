#!/bin/bash
# Builds qrxcode-server for QRX OS One 64 (m68k64-unknown-aros) with the prebuilt LLVM, and, with
# "host", for the build host (tests). Output: $CODE_WORK/build/qrxcode-server[.host]
#
# libqrxaroscompat: the current sources of tools/armithlon/rust/compat (sockets over the board's
# host door, file descriptors, qrx_spawn), not the copy in the prebuilt LLVM, which predates
# qrx_spawn; only the parts the server needs (no shared memory: aros_shm_stub.c).
set -euo pipefail
. "$(dirname "$0")/env.sh"
B=$CODE_WORK/build; mkdir -p "$B/obj"
SRV=$CODE_HERE/server
if [ "${1:-}" = host ]; then
  cc -O2 -Wall -pthread -o "$B/qrxcode-server.host" $(ls "$SRV"/*.c | grep -v -e plat_aros -e aros_shm) -lutil
  echo "$B/qrxcode-server.host"; exit 0
fi
qrx_fix_llvm
C=$CODE_REPO/tools/armithlon/rust/compat
for c in qrxaroscompat qrxnet qrxfd; do
  $QRX_CC -isystem "$SRV/aros-include" -O2 -Wall -c "$C/$c.c" -o "$B/obj/compat-$c.o"
done
objs=()
for f in "$SRV"/*.c; do
  o="$B/obj/$(basename "$f" .c).o"
  $QRX_CC $QRX_CFLAGS $QRX_DEFS -Wall -Wno-unused-parameter -Wno-pointer-sign -c "$f" -o "$o"
  objs+=("$o")
done
$QRX_CC $QRX_CFLAGS -o "$B/qrxcode-server" "${objs[@]}" "$B"/obj/compat-*.o -lpthread
"$LLVM/llvm-strip" --strip-debug "$B/qrxcode-server"
ls -l "$B/qrxcode-server"
