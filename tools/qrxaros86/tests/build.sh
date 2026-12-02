#!/bin/sh
# Build the QRXAROS86 test programs as AROS i386 and x86_64 executables (relocatable ELF, the
# startup function first in .text, as AROS' LoadSeg takes them).  ./build.sh <out dir>
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=${1:-$HERE/bin}
CC=${CLANG:-clang}
LD=${LLD:-ld.lld}
mkdir -p "$OUT"
for t in hello; do
    for a in i386 x86_64; do
        $CC --target=$a-unknown-elf -O2 -ffreestanding -fno-builtin -fno-pic -fno-stack-protector -fno-common \
            -fno-asynchronous-unwind-tables -mno-sse -c "$HERE/$t.c" -o "$OUT/$t.$a.o"
        $LD -r -o "$OUT/$t.$a" "$OUT/$t.$a.o"
        rm -f "$OUT/$t.$a.o"
    done
done
echo "built: hello.i386 hello.x86_64 in $OUT"
