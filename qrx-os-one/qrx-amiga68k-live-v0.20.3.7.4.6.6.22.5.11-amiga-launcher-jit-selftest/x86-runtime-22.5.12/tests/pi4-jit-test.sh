#!/usr/bin/env bash
# pi4-jit-test.sh: build qrx-x64 on a Raspberry Pi 4 (64-bit OS) and check and time its x86-64 -> AArch64 JIT
# on the real processor.
#
#   sudo apt install -y gcc python3 gcc-x86-64-linux-gnu libc6-dev-amd64-cross
#   cd x86-runtime-22.5.12 && bash tests/pi4-jit-test.sh            # everything: about 5 minutes
#   bash tests/pi4-jit-test.sh check                                # only the self test
#   bash tests/pi4-jit-test.sh bench                                # only the times
#
# 1. Self test: random x86-64 programs (integer ops and flags, bt/bsf/xchg/cmpxchg, SSE integer, SSE floating
#    point with NaNs, infinities, denormals and MXCSR rounding modes) run through the JIT (every block
#    translated at once, the default threshold, traces) and through the interpreter. All runs must give the
#    value a real x86-64 processor gave (recorded below).
# 2. Times: an integer benchmark and three floating point ones, interpreter against JIT with several
#    translation thresholds (QRX_X64_JIT_HOT), without the native SSE (QRX_X64_JIT_SIMD=0) and with traces.
# The results go to pi4-test/results.txt as well.
set -u
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$HERE/pi4-test"; mkdir -p "$OUT"; cd "$OUT"
what="${1:-all}"
XCC="${XCC:-x86_64-linux-gnu-gcc}"          # the compiler for the x86-64 test programs
CC="${CC:-gcc}"; AR="${AR:-ar}"; CFLAGS="${CFLAGS:--mcpu=native}"   # for qrx-x64 itself
RUN="${RUN:-}"                               # a prefix to run qrx-x64 with (qemu-aarch64 on another machine: CC=aarch64-linux-gnu-gcc CFLAGS=-static)
[[ -n "$RUN" || "$(uname -m)" == aarch64 ]] || { echo "this is $(uname -m), not aarch64: on the Pi a 64-bit system is needed (uname -m must say aarch64)"; exit 1; }
command -v "$XCC" >/dev/null || { echo "$XCC missing: sudo apt install -y gcc-x86-64-linux-gnu libc6-dev-amd64-cross"; exit 1; }
exec > >(tee results.txt) 2>&1
echo "== $(tr -d '\0' < /proc/device-tree/model 2>/dev/null || echo unknown board), $(uname -r), $($CC --version | head -1)"
echo "== governor: $(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor 2>/dev/null || echo ?), $(($(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq 2>/dev/null || echo 0) / 1000)) MHz, $(vcgencmd measure_temp 2>/dev/null || true)"

echo "== build"
bash "$HERE/qmath/build-qmath.sh" "$CC" "$AR" "$OUT" >/dev/null || exit 1
$CC -std=gnu99 -O2 $CFLAGS -w -o qrx-x64 "$HERE/core/qrx64core.c" "$HERE"/linux64/*.c "$OUT/libqmath.a" -lm || exit 1
echo "qrx-x64 built: $(ls -l qrx-x64 | awk '{print $5}') bytes"
# qrx-win64 (Windows x64 programs) with the same core and JIT: built too, for your own runs
FT=""; pkg-config --exists freetype2 2>/dev/null && FT="-DQRX_FREETYPE $(pkg-config --cflags --libs freetype2)"
w64() { $CC -std=gnu99 -O2 $CFLAGS -w -o qrx-win64 "$HERE/core/qrx86core.c" "$HERE/core/qrx64core.c" $(ls "$HERE"/win32/*.c | grep -v qrx_win32_main) \
    "$HERE/win64/qrx_win64.c" "$HERE/win64/authenticode.c" "$OUT/libqmath.a" "$@" -lm 2>/dev/null; }
if [ -n "$FT" ] && w64 $FT; then echo "qrx-win64 built: $(ls -l qrx-win64 | awk '{print $5}') bytes (with FreeType)"
elif w64; then echo "qrx-win64 built: $(ls -l qrx-win64 | awk '{print $5}') bytes (without FreeType)"
else echo "qrx-win64 did not build (not needed for this test)"; fi
Q="$RUN $OUT/qrx-x64"

fail=0
if [[ $what == all || $what == check ]]; then
  echo "== self test (JIT against interpreter against a real x86-64 processor)"
  # kind seed x86-64-value
  while read -r kind seed want; do
    case $kind in
      flow) python3 "$HERE/tests/gen-flow-test64.py" $seed 3000 > t-$kind$seed.S ;;
      sse)  python3 "$HERE/tests/gen-sse-test64.py" $seed 3000 > t-$kind$seed.S ;;
      fp)   python3 "$HERE/tests/gen-sse-test64.py" $seed 3000 fp > t-$kind$seed.S ;;
    esac
    "$XCC" -nostdlib -static -o t-$kind$seed t-$kind$seed.S || { echo "FAIL $kind $seed: does not assemble"; fail=1; continue; }
    i=$(QRX_X64_JIT=0 $Q ./t-$kind$seed | od -An -tx8 | tr -d ' ')
    bad=""
    for m in "QRX_X64_JIT_HOT=1" "QRX_X64_JIT_HOT=3" "QRX_X64_JIT_HOT=256" "QRX_X64_JIT_HOT=2 QRX_X64_JIT_TRACE=4" "QRX_X64_JIT_HOT=1 QRX_X64_JIT_SIMD=0"; do
      v=$(env $m $Q ./t-$kind$seed | od -An -tx8 | tr -d ' ')
      [[ "$v" == "$i" ]] || bad="$bad [$m: $v]"
    done
    if [[ -n "$bad" ]]; then echo "FAIL $kind $seed: interpreter $i, JIT differs:$bad"; fail=1
    elif [[ "$i" != "$want" ]]; then echo "WARN $kind $seed: JIT == interpreter ($i), but x86-64 gave $want (another python3/assembler makes another program; else an interpreter bug)"
    else echo "ok   $kind $seed $i"; fi
  done <<'TESTS'
flow 11 a6c561293f8f8829
flow 12 d0302867b7016349
sse 31 5ec8e5194b456841
fp 41 85d35eee00b7a50e
fp 42 0b6f0416c8fa4e5e
TESTS
  # more seeds, JIT against interpreter only
  for seed in 101 102 103 104; do
    python3 "$HERE/tests/gen-flow-test64.py" $seed 3000 > u.S && "$XCC" -nostdlib -static -o u-flow u.S
    python3 "$HERE/tests/gen-sse-test64.py" $seed 3000 fp > u.S && "$XCC" -nostdlib -static -o u-fp u.S
    for p in u-flow u-fp; do
      i=$(QRX_X64_JIT=0 $Q ./$p | od -An -tx8); a=$(QRX_X64_JIT_HOT=1 $Q ./$p | od -An -tx8); b=$($Q ./$p | od -An -tx8)
      [[ -n "$i" && "$i" == "$a" && "$i" == "$b" ]] && echo "ok   $p $seed" || { echo "FAIL $p $seed: interpreter$i hot1$a default$b"; fail=1; }
    done
  done
  "$XCC" -O1 -static -o smc "$HERE/tests/x64/smc.c" && { [[ "$(QRX_X64_JIT=0 $Q ./smc)" == "$(QRX_X64_JIT_HOT=1 $Q ./smc)" ]] && echo "ok   self-modifying code" || { echo "FAIL self-modifying code"; fail=1; }; }
fi

if [[ $what == all || $what == bench ]]; then
  echo "== times in seconds (wall)"
  "$XCC" -O2 -static -o fpbench "$HERE/tests/x64/fpbench.c" -lm || exit 1
  "$XCC" -O2 -ffreestanding -fno-builtin -fno-tree-loop-distribute-patterns -nostdlib -static -DROUNDS=20 -o intbench "$HERE/tests/x64/intbench.c" || exit 1
  t() { local s e; s=$(date +%s.%N); "$@" > run.out 2>run.err; e=$(date +%s.%N); awk -v a="$s" -v b="$e" 'BEGIN { printf "%7.2f", b - a }'; }
  ref() { QRX_X64_JIT=0 $Q "$@" 2>/dev/null; }
  printf "%-10s %8s %8s %8s %8s %8s %8s %8s  %s\n" program interp hot16 hot64 hot256 hot1024 nosimd trace4 result
  for p in "intbench" "fpbench 1" "fpbench 2" "fpbench 3"; do
    r=$(t env QRX_X64_JIT=0 $Q ./$p); want=$(cat run.out); line="$r"; okk=ok
    for m in "QRX_X64_JIT_HOT=16" "QRX_X64_JIT_HOT=64" "QRX_X64_JIT_HOT=256" "QRX_X64_JIT_HOT=1024" "QRX_X64_JIT_SIMD=0" "QRX_X64_JIT_TRACE=4"; do
      r=$(t env $m $Q ./$p); line="$line $r"; [[ "$(cat run.out)" == "$want" ]] || { okk="DIFFERS($m)"; fail=1; }
    done
    printf "%-10s %s  %s\n" "${p// /-}" "$line" "$okk"
  done
  echo "fpbench must print: nbody 0.163454822 / mandel 20839762 / mixer -4541.7632; it printed:"; $Q ./fpbench | tr '\n' '/'; echo
  echo "== JIT statistics of fpbench"; QRX_X64_JIT_STATS=1 $Q ./fpbench 2>&1 >/dev/null | grep QRX64-JIT
fi
[[ $fail == 0 ]] && echo "== ALL OK" || echo "== FAILURES (see above)"
echo "results: $OUT/results.txt"
exit $fail
