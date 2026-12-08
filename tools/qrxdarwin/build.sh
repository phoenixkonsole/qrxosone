#!/bin/sh
# Builds qrx-darwin for this host (x86-64 or AArch64/Raspberry Pi 4).   build.sh [OUT]
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
PPC="$HERE/../qrxppc"
OUT=${1:-$HERE/qrx-darwin}
${CC:-cc} -O2 -g -std=gnu11 -Wall -Wno-unused-function -I"$HERE" -I"$PPC" \
  "$HERE"/qd_main.c "$HERE"/qd_libsystem.c "$HERE"/qd_carbon.c \
  "$PPC/qrx_ppc.c" "$PPC/qrx_ppc_fpu.c" "$PPC/qrx_ppc_a64.c" -lm -o "$OUT"
echo "ok: $OUT"
