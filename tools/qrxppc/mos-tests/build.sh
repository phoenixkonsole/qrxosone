#!/bin/sh
# Build the QRXMorphOS test programs as MorphOS PPC executables.
#   ./build.sh <output dir>
# Needs clang and ld.lld with the PowerPC target (any LLVM >= 14).  The result
# is the relocatable ELF32 big-endian format MorphOS' own gcc produces.
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=${1:-$HERE/bin}
CC=${CLANG:-clang}
LD=${LLD:-ld.lld}
CFLAGS="--target=powerpc-unknown-elf -mcpu=750 -O2 -ffreestanding -fno-builtin -fno-pic -fno-stack-protector -fno-common -fno-asynchronous-unwind-tables -ffp-contract=off"
mkdir -p "$OUT"
$CC $CFLAGS -c "$HERE/rt.c" -o "$OUT/rt.o"
$CC --target=powerpc-unknown-elf -c "$HERE/abox.s" -o "$OUT/abox.o"
for t in hello apitest args compute threads gui mui gadgets screen mcc libtest files64 wbstart icontest proc lt sdltest; do
    $CC $CFLAGS -c "$HERE/$t.c" -o "$OUT/$t.o"
    $LD -r -o "$OUT/$t" "$OUT/rt.o" "$OUT/$t.o" "$OUT/abox.o"
    rm -f "$OUT/$t.o"
done
# a MorphOS PPC shared library (no startup code of its own)
$CC $CFLAGS -c "$HERE/testlib.c" -o "$OUT/testlib.o"
$LD -r -o "$OUT/qrxtest.library" "$OUT/testlib.o" "$OUT/abox.o"
rm -f "$OUT/rt.o" "$OUT/abox.o" "$OUT/testlib.o"
echo "built: hello apitest args compute threads gui mui gadgets screen mcc libtest files64 wbstart icontest proc lt sdltest qrxtest.library in $OUT"
