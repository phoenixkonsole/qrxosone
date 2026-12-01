#!/bin/sh
# Host differential test of the 68100EC64 PPC JIT: its code runs on the
# engine's reference 68100EC64 interpreter, compared with QRXPPC's interpreter.
#   test_jit64.sh <libqrx_ec64.a of a host engine build> [sequences]
# (the engine: upstream/armithlon/2.6/engine, cmake ... && ninja qrx_ec64)
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
LIB=${1:?"path to libqrx_ec64.a"}
ENG="$HERE/../../upstream/armithlon/2.6/engine"
OUT=${TMPDIR:-/tmp}/test_jit64.$$
c++ -std=c++17 -O1 -g -I"$HERE" -I"$ENG/include" -I"$ENG/full68k" -c "$HERE/qrx_ppc_jit64.cpp" -o "$OUT-j.o"
c++ -std=c++17 -O1 -g -I"$HERE" -I"$ENG/include" -c "$HERE/test_jit64.cpp" -o "$OUT-t.o"
cc -O1 -g -I"$HERE" -c "$HERE/qrx_ppc.c" -o "$OUT-p.o"
cc -O1 -g -I"$HERE" -c "$HERE/qrx_ppc_fpu.c" -o "$OUT-f.o"
c++ -o "$OUT" "$OUT-t.o" "$OUT-j.o" "$OUT-p.o" "$OUT-f.o" "$LIB" -lpthread -lm
rm -f "$OUT"-*.o
"$OUT" ${2:-20000}
rc=$?
rm -f "$OUT"
exit $rc
