#!/bin/bash
# Builds gitpaw-server for QRX OS One 64 (m68k64-unknown-aros) or, with "host", for the build host
# (tests). Needs build-deps.sh first. Output: $GITPAW_WORK/build/gitpaw-server[.host]
# Shared with the Code - OSS port: util.c (buffers, JSON, log) and plat_aros.c / plat_posix.c
# (files through dos.library, launching programs), compiled from tools/code-oss/server.
set -euo pipefail
. "$(dirname "$0")/env.sh"
T=${1:-aros}
B=$GITPAW_WORK/build; mkdir -p "$B/obj-$T"
SRV=$GITPAW_HERE/server
CO=$GITPAW_REPO/tools/code-oss/server
P=$GITPAW_WORK/$T/prefix
LIBS=("$P/lib/libgit2.a" "$P/lib/libmbedtls.a" "$P/lib/libmbedx509.a" "$P/lib/libmbedcrypto.a")
if [ "$T" = host ]; then
  CC=${CC:-cc}
  srcs=("$SRV"/*.c "$CO/util.c" "$CO/plat_posix.c")
  $CC -O2 -g -Wall -Wno-unused-parameter -Wno-format-truncation -pthread -I"$P/include" -o "$B/gitpaw-server.host" \
    "${srcs[@]}" "${LIBS[@]}" -lutil -lpthread
  echo "$B/gitpaw-server.host"; exit 0
fi
qrx_fix_llvm
CC=$GITPAW_HERE/cross/m68k64-aros-cc
objs=()
for f in "$SRV"/*.c "$CO/util.c" "$CO/plat_aros.c"; do
  o="$B/obj-$T/$(basename "$f" .c).o"
  $CC $QRX_CFLAGS -Wall -Wno-unused-parameter -Wno-pointer-sign -I"$P/include" -c "$f" -o "$o"
  objs+=("$o")
done
$CC $QRX_CFLAGS -o "$B/gitpaw-server" "${objs[@]}" "${LIBS[@]}"
"$QRX_LLVM/bin/llvm-strip" --strip-debug "$B/gitpaw-server"
ls -l "$B/gitpaw-server"
