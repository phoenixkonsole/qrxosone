#!/bin/sh
# Differential test of the AArch64 PPC JIT against the interpreter (test_a64.c).
# On AArch64 it runs natively; elsewhere it is cross-built with aarch64-linux-gnu-gcc and run
# under qemu-aarch64 (Raspberry Pi 4 model: -cpu cortex-a72).   test_a64.sh [sequences]
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=${TMPDIR:-/tmp}/test_a64.$$
case $(uname -m) in
aarch64|arm64) CC=${CC:-cc}; RUN= ;;
*) CC=${CC:-aarch64-linux-gnu-gcc}; RUN="qemu-aarch64 -cpu cortex-a72" ;;
esac
$CC -O2 -static -I"$HERE" "$HERE/test_a64.c" "$HERE/qrx_ppc_a64.c" "$HERE/qrx_ppc.c" "$HERE/qrx_ppc_fpu.c" -lm -o "$OUT"
rc=0
$RUN "$OUT" ${1:-20000} || rc=$?
rm -f "$OUT"
exit $rc
