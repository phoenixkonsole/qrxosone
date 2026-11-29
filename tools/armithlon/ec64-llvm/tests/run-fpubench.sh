#!/bin/bash
# fpubench.c in the guest, built three ways: soft float (compiler-rt), host floating point
# (qrxhostfp's hostfp.S linked in) and the FPU (-mhard-float). Prints each program's times and the
# instructions both cores ran (qrxboot's count at the end of the run) less those of a run that only
# boots and starts the program (fpubench 0).
# Usage: run-fpubench.sh <llvm build dir> <AROS Development dir> <work dir> [repeats]
# QRX_AROS64 and QRXBOOT as for tools/armithlon/rust/tests/run-guest.sh; RUN_GUEST: another such script.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"; B="$1"; AROS="$2"; W="$3"; R="${4:-20}"
mkdir -p "$W"
C="$B/bin/clang --target=m68k64-unknown-aros --sysroot=$AROS -O2 -fno-math-errno"
$C -c "$HERE/../../aros-qrx/qrxhostfp/hostfp.S" -o "$W/hostfp.o"
$C "$HERE/fpubench.c" -o "$W/fpubench-soft" -lm
$C "$HERE/fpubench.c" "$W/hostfp.o" -o "$W/fpubench-hostfp" -lm
$C -mhard-float "$HERE/fpubench.c" -o "$W/fpubench-fpu" -lm
instr() { grep -E '^core [0-9]+:' "$1" | sed -E 's/.* ([0-9]+) instructions.*/\1/' | awk '{s += $1} END {print s}'; }
KEEP="$W/base.txt" QRX_ARGS=0 bash "${RUN_GUEST:-$HERE/../../rust/tests/run-guest.sh}" "$W/fpubench-soft" 300 >/dev/null
BASE=$(instr "$W/base.txt")
for v in soft hostfp fpu; do
  echo "== $v"
  KEEP="$W/$v.txt" QRX_ARGS=$R bash "${RUN_GUEST:-$HERE/../../rust/tests/run-guest.sh}" "$W/fpubench-$v" 1800
  echo "instructions: $(( $(instr "$W/$v.txt") - BASE ))"
done
