#!/bin/sh
# Builds qrx-darwin for this host (x86-64 or AArch64/Raspberry Pi 4).   build.sh [OUT]
# Needs SDL2 (libsdl2-dev); SDL2_CFLAGS/SDL2_LIBS override sdl2-config (cross builds).
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
PPC="$HERE/../qrxppc"
OUT=${1:-$HERE/qrx-darwin}
SDL2_CFLAGS=${SDL2_CFLAGS:-$(sdl2-config --cflags)}
SDL2_LIBS=${SDL2_LIBS:-$(sdl2-config --libs)}
${CC:-cc} -O2 -g -std=gnu11 -Wall -Wno-unused-function -Wno-format-truncation -I"$HERE" -I"$PPC" $SDL2_CFLAGS \
  "$HERE"/qd_main.c "$HERE"/qd_libsystem.c "$HERE"/qd_carbon.c "$HERE"/qd_cf.c "$HERE"/qd_toolbox.c \
  "$HERE"/qd_gl.c "$HERE"/qd_iokit.c "$PPC/qrx_ppc.c" "$PPC/qrx_ppc_fpu.c" "$PPC/qrx_ppc_a64.c" $SDL2_LIBS -lm -o "$OUT"
echo "ok: $OUT"
