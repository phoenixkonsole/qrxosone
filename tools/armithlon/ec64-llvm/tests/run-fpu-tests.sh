#!/bin/bash
# fputests.c: the FPU code of -mhard-float against soft float, bit for bit. Builds the operations
# twice (FPU and soft float) and the driver, links compiler-rt's builtins in and runs the driver in
# the reference core at each optimization level, with the machine code verifier. With AROS=<AROS
# Development dir> it also builds fputests as an AROS program (-O2) and runs it in the guest
# (tools/armithlon/rust/tests/run-guest.sh, or RUN_GUEST; QRX_AROS64 and QRXBOOT as there).
# Usage: run-fpu-tests.sh <llvm build dir> <llvm-project source dir> <work dir>
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"; B="$1"; SRC="$2"; W="$3"; E="$HERE/../../../../upstream/armithlon/2.6/engine"
mkdir -p "$W"
bash "$HERE/../build-builtins.sh" "$B" "$SRC" "$W" | tail -1
cc -std=gnu11 -O2 -I"$E/include" "$HERE/runc.c" "$E/full68k/qrx68100ec64.c" -o "$W/runc" -lm
cc -std=gnu11 -O1 -DHOST_TEST -w "$HERE/fputests.c" -o "$W/fputests_host"
"$W/fputests_host" >"$W/fputests.want"
T="--target=m68k64-unknown-unknown -ffreestanding -fno-pic -fno-math-errno"
for O in 0 1 2 3 s; do
  V="-O$O -mllvm -verify-machineinstrs"
  "$B/bin/clang" $T $V -DFPU_OPS -DFPU_HW -DSFX=hw -mhard-float -c "$HERE/fputests.c" -o "$W/fpu-hw.o"
  "$B/bin/clang" $T $V -DFPU_OPS -DSFX=sw -c "$HERE/fputests.c" -o "$W/fpu-sw.o"
  "$B/bin/clang" $T $V -c "$HERE/fputests.c" -o "$W/fpu-drv.o"
  "$B/bin/ld.lld" -r "$W/fpu-drv.o" "$W/fpu-hw.o" "$W/fpu-sw.o" "$W/libclang_rt.builtins-m68k64.a" -o "$W/fputests-linked.o"
  echo "-O$O: $("$W/runc" "$W/fputests-linked.o" <"$W/fputests.want" | tail -1)"
  "$W/runc" "$W/fputests-linked.o" <"$W/fputests.want" >"$W/fputests.out" || { grep -v '^ok' "$W/fputests.out"; }
done
if [ -n "${AROS:-}" ]; then
  A="--target=m68k64-unknown-aros --sysroot=$AROS -O2 -fno-math-errno"
  "$B/bin/clang" $A -DFPU_OPS -DFPU_HW -DSFX=hw -mhard-float -c "$HERE/fputests.c" -o "$W/afpu-hw.o"
  "$B/bin/clang" $A -DFPU_OPS -DSFX=sw -c "$HERE/fputests.c" -o "$W/afpu-sw.o"
  "$B/bin/clang" $A -DFPU_MAIN "$HERE/fputests.c" "$W/afpu-hw.o" "$W/afpu-sw.o" -o "$W/fputests"
  bash "${RUN_GUEST:-$HERE/../../rust/tests/run-guest.sh}" "$W/fputests" 600
fi
