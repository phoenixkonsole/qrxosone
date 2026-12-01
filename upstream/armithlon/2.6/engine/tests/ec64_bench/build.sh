#!/bin/sh
# Builds bench.elf with the m68k64 clang: build.sh LLVM_BIN_DIR OUT_DIR
set -e
T=$1; O=$2; D=$(dirname "$0")
"$T/clang" --target=m68k64-unknown-unknown -mhard-float -O2 -ffreestanding -fno-builtin -fno-pic -c "$D/bench.c" -o "$O/bench.o"
"$T/ld.lld" -T "$D/bench.ld" -o "$O/bench.elf" "$O/bench.o"
