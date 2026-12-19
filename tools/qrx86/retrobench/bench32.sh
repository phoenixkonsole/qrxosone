#!/usr/bin/env bash
# QRX OS One - 32-bit x86 host JIT (x86 -> AArch64) of qrx-win32: self test and times.
#   tools/qrx86/retrobench/bench32.sh [OUTDIR]
# On a Raspberry Pi 4/5 (64-bit OS):  sudo apt install -y gcc gcc-mingw-w64-i686
# Elsewhere (cross, under qemu):      CC=aarch64-linux-gnu-gcc QRX_OPT="-O3 -static" RUN=qemu-aarch64 bench32.sh
# Builds qrx-win32 (build-host.sh), bench32.exe and fist-test.exe, compares the output of the JIT
# with the interpreter (QRX86_NOJIT=1) and prints the times of both.
set -Eeuo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
OUT="${1:-$PWD/bench32-out}"
RUN="${RUN:-}"
mkdir -p "$OUT"
bash "$HERE/build-host.sh" "$OUT" >/dev/null
i686-w64-mingw32-gcc -O2 -static -o "$OUT/bench32.exe" "$HERE/bench32.c" -lm
i686-w64-mingw32-gcc -O1 -static -o "$OUT/fist-test.exe" "$HERE/fist-test.c"
W="$OUT/qrx-win32"
now() { date +%s.%N; }
fail=0
a=$($RUN "$W" "$OUT/fist-test.exe" 2>/dev/null | md5sum); b=$(QRX86_NOJIT=1 $RUN "$W" "$OUT/fist-test.exe" 2>/dev/null | md5sum)
[ "$a" = "$b" ] && echo "ok   fist/fild (JIT = interpreter)" || { echo "FAIL fist/fild"; fail=1; }
# inc/dec keeping CF, LOOP, LODS/STOS/MOVS in both directions, rotates through carry
i686-w64-mingw32-gcc -O1 -fno-omit-frame-pointer -static -o "$OUT/ops-test.exe" "$HERE/ops-test.c"
a=$($RUN "$W" "$OUT/ops-test.exe" 2>/dev/null | md5sum); b=$(QRX86_NOJIT=1 $RUN "$W" "$OUT/ops-test.exe" 2>/dev/null | md5sum)
[ "$a" = "$b" ] && echo "ok   inc/dec+CF, loop, lods/stos/movs, rcl/rcr/rol/ror (JIT = interpreter)" || { echo "FAIL ops"; fail=1; }
# memory mapped after the JIT started (VirtualAlloc, malloc), protect and free: 2 rounds
i686-w64-mingw32-gcc -O2 -static -o "$OUT/heap-test.exe" "$HERE/heap-test.c"
a=$($RUN "$W" "$OUT/heap-test.exe" 2 2>/dev/null | md5sum); b=$(QRX86_NOJIT=1 $RUN "$W" "$OUT/heap-test.exe" 2 2>/dev/null | md5sum)
[ "$a" = "$b" ] && echo "ok   heap/VirtualAlloc (JIT = interpreter)" || { echo "FAIL heap"; fail=1; }
s=$(now); $RUN "$W" "$OUT/heap-test.exe" 2 >/dev/null 2>&1; echo "     heap-test with JIT: $(echo "$(now) - $s" | bc) s (must be far below the interpreter's time)"
printf '%-8s %10s %12s %7s  %s\n' test "JIT s" "interp s" factor output
for t in 1:paeth 2:nbody 3:mandel 4:int 5:mixer 6:mem; do
    n=${t%%:*}
    s=$(now); oj=$($RUN "$W" "$OUT/bench32.exe" $n 2>/dev/null | tail -1); tj=$(echo "$(now) - $s" | bc)
    s=$(now); oi=$(QRX86_NOJIT=1 $RUN "$W" "$OUT/bench32.exe" $n 2>/dev/null | tail -1); ti=$(echo "$(now) - $s" | bc)
    [ "$oj" = "$oi" ] || { echo "FAIL ${t#*:}: '$oj' vs '$oi'"; fail=1; }
    printf '%-8s %10.2f %12.2f %6.1fx  %s\n' "${t#*:}" "$tj" "$ti" "$(echo "$ti / $tj" | bc -l)" "$oj"
done
[ $fail = 0 ] && echo "== ALL OK" || { echo "== FAILED"; exit 1; }
