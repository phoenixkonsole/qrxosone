#!/usr/bin/env bash
# QRX OS One - qrx-win32 as a host program with Direct3D 2-9, OpenGL and Glide linked in
# (the ARMithlon engine's host APIs) and drawn by a software renderer. No board, no door, no
# window: Windows programs run headless with the virtual clock or real time, and frames are
# captured with QRX_HG_CAPTURE. This is the 64-bit (LP64) reference build used to test
# Windows programs for QRX OS One 64; it is NOT a measurement of the 68k or EC64 guest.
#
#   tools/qrx86/retrobench/build-host.sh OUTDIR
#
# Optimisation: -O3 (QRX_OPT overrides). Profile-guided, about 7% more on top (3DMark99 on the
# virtual clock: -O2 282 s, -O3 264 s, -O3 with PGO 245 s, the same frames):
#   QRX_PGO=gen QRX_PGO_DIR=/tmp/pgo build-host.sh OUT   # instrumented build
#   ... run a few programs with OUT/qrx-win32-hg (they write OUT's profiles into QRX_PGO_DIR) ...
#   QRX_PGO=use QRX_PGO_DIR=/tmp/pgo build-host.sh OUT   # same OUT: the profile names contain it
set -Eeuo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO="$(cd "$HERE/../../.." && pwd)"
RT="$REPO/qrx-os-one/qrx-amiga68k-live-v0.20.3.7.4.6.6.22.5.11-amiga-launcher-jit-selftest/x86-runtime-22.5.12"
ENG="$REPO/upstream/armithlon/2.6/engine"
OUT="${1:?usage: build-host.sh OUTDIR}"
CC="${CC:-gcc}"
OPT=(${QRX_OPT:--O3})
# AArch64 (Raspberry Pi 4/5, Apple silicon under Linux): the ARMithlon host JIT runs the x86 code
# (qrx86core_hostjit.c); QRX86_NOJIT=1 at run time falls back to the interpreter.
case "$("$CC" -dumpmachine 2>/dev/null)" in
aarch64*|arm64*) OPT+=(-DQRX86_HOST_JIT=1) ;;
esac
CORE="$HERE/qrx86core_hostjit.c"
case "${QRX_PGO:-}" in
gen) OPT+=(-fprofile-generate="${QRX_PGO_DIR:?QRX_PGO_DIR}" -fprofile-update=atomic) ;;
use) OPT+=(-fprofile-use="${QRX_PGO_DIR:?QRX_PGO_DIR}" -fprofile-partial-training -fprofile-correction -Wno-missing-profile -Wno-coverage-mismatch) ;;
esac
mkdir -p "$OUT"
bash "$RT/qmath/build-qmath.sh" "$CC" ar "$OUT" >/dev/null
W=(-w)
"$CC" -std=gnu99 "${OPT[@]}" "${W[@]}" -I"$RT/core" -I"$ENG/full68k" -I"$ENG/include" -o "$OUT/qrx-win32" "$CORE" "$RT"/win32/*.c "$OUT/libqmath.a" -lm
echo "qrx-win32 (plain host build): $OUT/qrx-win32"
objs=()
for f in qrx_hostapi qrx_hostapi_d3d qrx_hostapi_gl qrx_hostapi_glide; do
    "$CC" -std=gnu11 "${OPT[@]}" "${W[@]}" -I"$ENG/include" -I"$ENG/full68k" -I"$RT/core" -c "$ENG/full68k/$f.c" -o "$OUT/$f.o"
    objs+=("$OUT/$f.o")
done
"$CC" -std=gnu11 "${OPT[@]}" -Wall -I"$ENG/include" -c "$HERE/qrx_hostgpu_soft.c" -o "$OUT/qrx_hostgpu_soft.o"
"$CC" -std=gnu99 "${OPT[@]}" "${W[@]}" -DQRX_INPROC_HOSTAPI -I"$ENG/include" -I"$ENG/full68k" -I"$RT/core" -I"$RT/win32" \
    -o "$OUT/qrx-win32-hg" "$CORE" "$RT"/win32/*.c "${objs[@]}" "$OUT/qrx_hostgpu_soft.o" "$OUT/libqmath.a" -lm -pthread
echo "qrx-win32 with host 3D APIs (software renderer): $OUT/qrx-win32-hg"
