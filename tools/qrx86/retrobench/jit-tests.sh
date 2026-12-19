#!/usr/bin/env bash
# QRX OS One - the differential test of the x86 -> AArch64 host JIT (engine/tests/qrx86_jit_tests.c:
# random instruction sequences, JIT against interpreter) built on its own, without the 68k machine
# library, Musashi or a GL stack. The GL and host GPU entry points it never calls stay unresolved.
#   tools/qrx86/retrobench/jit-tests.sh [OUTDIR] [CASES]      (default 200000 cases)
# Pi 4/5: gcc is enough. Cross: CC=aarch64-linux-gnu-gcc RUN=qemu-aarch64 jit-tests.sh
set -Eeuo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$HERE/../../.." && pwd)"
RT="$REPO/qrx-os-one/qrx-amiga68k-live-v0.20.3.7.4.6.6.22.5.11-amiga-launcher-jit-selftest/x86-runtime-22.5.12"
ENG="$REPO/upstream/armithlon/2.6/engine"
OUT="${1:-$PWD/jit-tests-out}"; CASES="${2:-200000}"
CC="${CC:-gcc}"; RUN="${RUN:-}"
mkdir -p "$OUT"
bash "$RT/qmath/build-qmath.sh" "$CC" ar "$OUT" >/dev/null
I=(-I"$RT/core" -I"$ENG/full68k" -I"$ENG/include")
"$CC" -std=gnu11 -O2 -w -UNDEBUG "${I[@]}" -c "$ENG/tests/qrx86_jit_tests.c" -o "$OUT/jit_tests.o"
objs=("$OUT/jit_tests.o")
for f in qrx_gl68k qrx_hostapi qrx_hostapi_gl qrx_hostapi_glide qrx_hostapi_d3d qrx_hostapi_vk; do
    "$CC" -std=gnu11 -O2 -w "${I[@]}" -c "$ENG/full68k/$f.c" -o "$OUT/$f.o"; objs+=("$OUT/$f.o")
done
"$CC" -std=gnu11 -O2 -c "$HERE/jit-tests-stubs.c" -o "$OUT/stubs.o"
"$CC" -static -Wl,--unresolved-symbols=ignore-all -o "$OUT/qrx86_jit_tests" "${objs[@]}" "$OUT/stubs.o" "$OUT/libqmath.a" -lm -lpthread 2>/dev/null
$RUN "$OUT/qrx86_jit_tests" "$CASES"
