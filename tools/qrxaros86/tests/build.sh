#!/bin/sh
# Build the QRXAROS86 test programs as AROS i386, x86_64 and AArch64 executables (relocatable ELF, the
# startup function first in .text, as AROS' LoadSeg takes them).  ./build.sh <out dir>
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT=${1:-$HERE/bin}
CC=${CLANG:-clang}
LD=${LLD:-ld.lld}
mkdir -p "$OUT"
for t in hello iff clipget cx; do
    for a in i386 x86_64 aarch64; do
        case $a in aarch64) fp=-mgeneral-regs-only ;; *) fp=-mno-sse ;; esac
        $CC --target=$a-unknown-elf -O2 -ffreestanding -fno-builtin -fno-pic -fno-stack-protector -fno-common \
            -fno-asynchronous-unwind-tables $fp -c "$HERE/$t.c" -o "$OUT/$t.$a.o"
        $LD -r -o "$OUT/$t.$a" "$OUT/$t.$a.o"
        rm -f "$OUT/$t.$a.o"
    done
done
echo "built: hello, iff, clipget, cx (i386, x86_64, aarch64) in $OUT"
