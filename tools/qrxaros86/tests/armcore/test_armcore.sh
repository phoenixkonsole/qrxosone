#!/bin/sh
# qrxarmcore test: builds the ARM test image twice (ARMv6 + VFPv2, ARMv7-A + VFPv3 with hardware
# divide) with clang/ld.lld, builds the host driver against qrxarmcore.c and runs both.
set -e
here=$(cd "$(dirname "$0")" && pwd)
core=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
CC=${CC:-cc}

# (v7d32: plain ARMv7-A without divide instructions, all 32 double registers)
# the core alone: warning free as gnu11
$CC -O2 -std=gnu11 -Wall -Werror -c "$core/qrxarmcore.c" -o "$tmp/core.o"

GFLAGS="-mfloat-abi=hard -marm -O2 -ffreestanding -nostdlib -fno-math-errno -fno-unwind-tables -fno-exceptions"
status=0
for flavor in v6 v7 v7d32; do
    case $flavor in
    v6) T="--target=armv6-none-eabihf -mfpu=vfpv2"; HDEF= ;;
    v7) T="--target=armv7a-none-eabihf -mcpu=cortex-a15 -mfpu=vfpv3-d16"; HDEF=-DV7REF ;;
    v7d32) T="--target=armv7a-none-eabihf -mfpu=vfpv3"; HDEF=-DV7REF ;;
    esac
    clang $T $GFLAGS -c "$here/guest.c" -o "$tmp/guest-$flavor.o"
    clang $T $GFLAGS -c "$here/rt.c" -o "$tmp/rt-$flavor.o"
    clang $T $GFLAGS -c "$here/asmtest.S" -o "$tmp/asm-$flavor.o"
    ld.lld -Ttext=0x10000 -e asm_selftest "$tmp/guest-$flavor.o" "$tmp/rt-$flavor.o" "$tmp/asm-$flavor.o" -o "$tmp/image-$flavor.elf"
    $CC -O2 -std=gnu11 -Wall -ffp-contract=off -fno-builtin-memcpy $HDEF -I"$core" "$here/test_armcore.c" "$tmp/core.o" -o "$tmp/test-$flavor" -lm
    echo "== $flavor"
    "$tmp/test-$flavor" "$tmp/image-$flavor.elf" || status=1
done
exit $status
