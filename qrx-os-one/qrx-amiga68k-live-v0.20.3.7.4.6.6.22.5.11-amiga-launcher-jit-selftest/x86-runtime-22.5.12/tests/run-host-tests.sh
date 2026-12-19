#!/usr/bin/env bash
# QRX OS One 22.5.12 - host test suite for qrx86core / qrx-i386 / qrx-win32.
#   run-host-tests.sh <workdir> [busybox-i386] [reactos-system32-dir]
# Needs: gcc with -m32 support (gcc-multilib) and an x86 host that can execute
# i386 binaries (for the native side of the differential tests),
# i686-w64-mingw32-gcc for QRXClock, python3.  Host results are NOT a proof for
# the m68k target; see the FS-UAE scenario for that.
set -Euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WK="${1:?usage: run-host-tests.sh WORKDIR [busybox] [reactos-system32]}"; BB="${2:-}"; ROS="${3:-}"
mkdir -p "$WK"; cd "$WK"
pass=0; fail=0; skip=0
ok(){ echo "PASS $*"; pass=$((pass+1)); }
ko(){ echo "FAIL $*"; fail=$((fail+1)); }
sk(){ echo "SKIP $*"; skip=$((skip+1)); }

CF=(-std=gnu99 -O2 -Wall -Wno-unused-parameter -Wno-sign-compare -Wno-format-truncation)
bash "$HERE/qmath/build-qmath.sh" gcc ar "$WK" >/dev/null || { ko "build qmath"; exit 1; }
gcc "${CF[@]}" -o qrx-i386 "$HERE"/core/qrx86core.c "$HERE"/linux/*.c "$WK/libqmath.a" -lm && ok "build qrx-i386" || { ko "build qrx-i386"; exit 1; }
gcc "${CF[@]}" -o qrx-win32 "$HERE"/core/qrx86core.c "$HERE"/win32/*.c "$WK/libqmath.a" -lm && ok "build qrx-win32" || { ko "build qrx-win32"; exit 1; }

# 1. integer differential test (several seeds)
for seed in 22512 1 2; do
  python3 "$HERE/tests/gen-diff-test.py" t$seed.S t$seed.meta $seed 12 >/dev/null
  gcc -m32 -nostdlib -static -o t$seed t$seed.S
  ./t$seed > nat$seed.bin && ./qrx-i386 ./t$seed > emu$seed.bin
  if python3 "$HERE/tests/compare-diff.py" t$seed.meta nat$seed.bin emu$seed.bin > cmp$seed.txt; then ok "integer differential seed $seed: $(tail -1 cmp$seed.txt)"; else ko "integer differential seed $seed"; head -20 cmp$seed.txt; fi
done

# 1b. SIMD differential test (MMX/SSE/SSE2/SSE3/SSSE3, several seeds)
for seed in 22513 7 8; do
  python3 "$HERE/tests/gen-simd-test.py" s$seed.S s$seed.meta $seed 4 >/dev/null
  gcc -m32 -nostdlib -static -o s$seed s$seed.S
  ./s$seed > snat$seed.bin && ./qrx-i386 ./s$seed > semu$seed.bin
  if python3 "$HERE/tests/compare-simd.py" s$seed.meta snat$seed.bin semu$seed.bin > scmp$seed.txt; then ok "SIMD differential seed $seed: $(tail -1 scmp$seed.txt)"; else ko "SIMD differential seed $seed"; head -20 scmp$seed.txt; fi
done
# QRX86_CPU=i686: the old CPUID without SIMD still works (glibc takes its i686 paths)
n="$(QRX86_CPU=i686 ./qrx-i386 ./t22512 | md5sum)"; [[ "$n" == "$(./qrx-i386 ./t22512 | md5sum)" ]] && ok "QRX86_CPU=i686 profile" || ko "QRX86_CPU=i686 profile"

# 1c. x86-64 core (qrx-x64): integer, SIMD and x87 differential, real programs
gcc "${CF[@]}" -Wno-unused-function -Wno-misleading-indentation -o qrx-x64 "$HERE"/core/qrx64core.c "$HERE"/linux64/*.c "$WK/libqmath.a" -lm && ok "build qrx-x64" || ko "build qrx-x64"
for seed in 64 65; do
  python3 "$HERE/tests/gen-diff-test64.py" d$seed.S d$seed.meta $seed 5 >/dev/null
  gcc -nostdlib -static -o d$seed d$seed.S && ./d$seed > dn$seed.bin && ./qrx-x64 ./d$seed > de$seed.bin
  if python3 "$HERE/tests/compare-diff64.py" d$seed.meta dn$seed.bin de$seed.bin > dc$seed.txt; then ok "x86-64 integer differential seed $seed: $(tail -1 dc$seed.txt)"; else ko "x86-64 integer differential seed $seed"; head -20 dc$seed.txt; fi
  # the same without the block cache (QRX_X64_BLK=0): the plain interpreter must stay exact too
  QRX_X64_BLK=0 ./qrx-x64 ./d$seed > de0$seed.bin
  if python3 "$HERE/tests/compare-diff64.py" d$seed.meta dn$seed.bin de0$seed.bin > dc0$seed.txt; then ok "x86-64 integer differential seed $seed without block cache: $(tail -1 dc0$seed.txt)"; else ko "x86-64 integer differential seed $seed without block cache"; head -20 dc0$seed.txt; fi
  python3 "$HERE/tests/gen-simd-test64.py" x$seed.S x$seed.meta $seed 3 >/dev/null
  gcc -nostdlib -static -o x$seed x$seed.S && ./x$seed > xn$seed.bin && ./qrx-x64 ./x$seed > xe$seed.bin
  if python3 "$HERE/tests/compare-simd64.py" x$seed.meta xn$seed.bin xe$seed.bin > xc$seed.txt; then ok "x86-64 SIMD differential seed $seed: $(tail -1 xc$seed.txt)"; else ko "x86-64 SIMD differential seed $seed"; head -20 xc$seed.txt; fi
done
sed 's/pushfl\\n\\tpopl %0/pushfq\\n\\tpopq %q0/' "$HERE/tests/fpu-diff.c" > fpu-diff64.c
gcc -static -O1 -mfpmath=387 -fno-pie -o fpu64 fpu-diff64.c -lm && ./fpu64 > f64n.txt && ./qrx-x64 ./fpu64 > f64e.txt
if python3 "$HERE/tests/compare-fpu.py" f64n.txt f64e.txt > f64c.txt; then ok "x86-64 x87 differential: $(tail -1 f64c.txt)"; else ko "x86-64 x87 differential"; head f64c.txt; fi
chk64(){ local n e; n="$("$@" 2>&1 | md5sum)"; e="$(timeout 600 ./qrx-x64 "$@" 2>&1 | md5sum)"; [[ "$n" == "$e" ]] && ok "x86-64 host program: $*" || ko "x86-64 host program: $*"; }
chk64 /bin/ls /usr
chk64 /usr/bin/sort /etc/passwd
chk64 /bin/gzip -c /etc/services
chk64 /bin/tar -cf - /etc/apt
chk64 /bin/bash -c 'echo $((6*7)); for i in 1 2 3; do echo $i; done'
[[ -x /usr/bin/python3 ]] && chk64 /usr/bin/python3 -c 'import json,hashlib,re; print(hashlib.sha1(json.dumps(list(range(50))).encode()).hexdigest(), re.sub("a+","-","baaac"))'
[[ -x /usr/bin/perl ]] && chk64 /usr/bin/perl -e 'print join(",", map {$_**2} 1..20), "\n"'
# threads (pthreads: mutex, condvar, barrier, TLS, atomics, timed wait) and sockets (TCP between
# threads, nonblocking connect, SCM_RIGHTS, epoll, eventfd), native against qrx-x64
gcc -O2 -pthread -o thr64 "$HERE/tests/x64/thr.c" && gcc -O2 -pthread -w -o net64 "$HERE/tests/x64/net.c"
[[ "$(./thr64)" == "$(timeout 600 ./qrx-x64 ./thr64)" ]] && ok "x86-64 pthreads == native" || ko "x86-64 pthreads"
[[ "$(./net64)" == "$(timeout 600 ./qrx-x64 ./net64)" ]] && ok "x86-64 sockets/epoll/eventfd/SCM_RIGHTS == native" || ko "x86-64 sockets"
# processes and signals: fork/vfork/execve/wait, handlers, frames, sigreturn, EINTR, alarm, sigsuspend,
# SIGSEGV/SIGFPE handlers, SIGPIPE, pipes between processes; then real programs that fork and exec
gcc -O1 -pthread -w -o sig64 "$HERE/tests/x64/sig.c"
[[ "$(./sig64 2>&1)" == "$(timeout 600 ./qrx-x64 ./sig64 2>&1)" ]] && ok "x86-64 signals and processes == native" || ko "x86-64 signals and processes"
chk64 /bin/bash -c 'ls /etc | sort -r | head -3; x=$(echo hallo | tr a-z A-Z); echo $x; (exit 3); echo sub=$?'
chk64 /bin/bash -c '{ for i in 1 2 3; do (echo job$i) & done; wait; } | sort; echo all done'
chk64 /bin/bash -c 'seq 1 20 | xargs -P 4 -n 5 echo | sort; find /etc/apt -name "*.list" -exec wc -l {} \; | sort'
printf '#!/bin/sh\necho script args: "$@"\nexit 5\n' > s64.sh; chmod +x s64.sh
chk64 /bin/bash -c './s64.sh a b; echo exit=$?'
[[ -x /usr/bin/python3 ]] && chk64 /usr/bin/python3 -c 'import subprocess, multiprocessing as m
def f(x): return x*x
if __name__=="__main__":
    print(subprocess.run(["sort"], input=b"b\na\n", capture_output=True).stdout)
    with m.Pool(3) as p: print(sum(p.map(f, range(200))))'
if command -v git >/dev/null; then rm -rf gitn gite
  n="$(bash -c 'git init -q gitn && cd gitn && echo x > f && git add f && git -c user.name=a -c user.email=a@b commit -qm m && git log --oneline | wc -l' 2>&1)"
  e="$(timeout 900 ./qrx-x64 /bin/bash -c 'git init -q gite && cd gite && echo x > f && git add f && git -c user.name=a -c user.email=a@b commit -qm m && git log --oneline | wc -l' 2>&1)"
  [[ "$n" == "$e" ]] && ok "x86-64 git init/add/commit/log" || ko "x86-64 git: $e"; fi
# Chromium (Playwright's chrome-headless-shell, when present): single-process and the normal
# multi-process mode (zygote, GPU, renderer, network service), screenshot == native
HS="$(ls /opt/pw-browsers/chromium_headless_shell-*/chrome-headless-shell-linux64/chrome-headless-shell.real 2>/dev/null | head -1)"
if [[ -n "$HS" ]]; then
  for mode in single multi; do
    extra=(); [[ $mode == single ]] && extra=(--single-process --disable-gpu)
    rm -f cr-n.png cr-e.png
    "$HS" --no-sandbox --headless "${extra[@]}" --screenshot="$WK/cr-n.png" --window-size=800,600 "file://$HERE/tests/x64/chromium-page.html" >/dev/null 2>&1
    timeout 900 ./qrx-x64 -e HOME=/tmp "$HS" --no-sandbox --headless "${extra[@]}" --screenshot="$WK/cr-e.png" --window-size=800,600 "file://$HERE/tests/x64/chromium-page.html" >/dev/null 2>&1
    [[ -s cr-e.png ]] && cmp -s cr-n.png cr-e.png && ok "x86-64 Chromium headless ($mode-process) screenshot == native" || ko "x86-64 Chromium headless ($mode-process)"
  done
else sk "x86-64 Chromium (no Playwright chrome-headless-shell)"; fi
[[ -x /usr/bin/python3 ]] && { [[ "$(python3 "$HERE/tests/x64/web.py")" == "$(timeout 900 ./qrx-x64 /usr/bin/python3 "$HERE/tests/x64/web.py")" ]] && ok "x86-64 python3 threaded http.server + urllib == native" || ko "x86-64 python3 http"; }

# 2. x87 differential test
gcc -m32 -static -O1 -mfpmath=387 -fno-pie -o fpu "$HERE/tests/fpu-diff.c" -lm
./fpu > fnat.txt && ./qrx-i386 ./fpu > femu.txt
if python3 "$HERE/tests/compare-fpu.py" fnat.txt femu.txt > fcmp.txt; then ok "x87 differential: $(tail -1 fcmp.txt)"; else ko "x87 differential"; head -20 fcmp.txt; fi

# 2b. a vectorised program (gcc -O3 -msse2 -mssse3 -mfpmath=sse) and glibc's SSE2/SSSE3 string functions
cat > vec.c <<'EOF2'
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#define N 4096
static float a[N], b[N], cc[N]; static double da[N], db[N]; static int32_t ia[N], ib[N]; static uint8_t u8a[N], u8b[N];
int main(void) {
  unsigned s = 12345; double acc = 0; int64_t iacc = 0; int i, r;
  for (i = 0; i < N; i++) { s = s * 1103515245u + 12345u; a[i] = (float)(s >> 8) / 65536.0f - 128.0f; s = s * 1103515245u + 12345u;
    b[i] = (float)(s >> 9) / 4096.0f + 0.5f; da[i] = a[i] * 1.0000001; db[i] = sqrt(fabs(b[i])); ia[i] = (int32_t)s; ib[i] = (int32_t)(s >> 3); u8a[i] = s >> 11; u8b[i] = s >> 19; }
  for (r = 0; r < 4; r++) {
    for (i = 0; i < N; i++) cc[i] = a[i] * b[i] + cc[i] * 0.5f - sqrtf(b[i]);
    for (i = 0; i < N; i++) { da[i] = da[i] * 0.999 + db[i] / (1.0 + fabs(da[i])); acc += da[i]; }
    for (i = 0; i < N; i++) { ia[i] = ia[i] * 3 + (ib[i] >> 2) - (ia[i] > ib[i] ? 7 : 1); iacc += ia[i]; }
    for (i = 0; i < N; i++) { u8a[i] = (uint8_t)((u8a[i] + u8b[i] + 1) >> 1); u8b[i] = u8a[i] > u8b[i] ? u8a[i] - u8b[i] : 0; }
    for (i = 0; i < N; i++) iacc += (int)lrintf(cc[i] * 3.0f) + (int)(cc[i]);
  }
  char *buf = malloc(1 << 18); memset(buf, 'q', (1 << 18) - 1); buf[(1 << 18) - 1] = 0;
  size_t tot = 0; for (r = 0; r < 10; r++) { memmove(buf + 1, buf, 100000); tot += strlen(buf + r) + (size_t)(strchr(buf, 0) - buf); }
  double f = 0; for (i = 0; i < N; i++) f += cc[i];
  printf("acc=%.10g iacc=%lld f=%.6f tot=%zu u8=%u %u %.17g\n", acc, (long long)iacc, f, tot, u8a[17], u8b[1000], exp(acc / 1e7));
  return 0;
}
EOF2
gcc -m32 -static -O3 -msse2 -mssse3 -mfpmath=sse -o vec32 vec.c -lm
gcc -static -O3 -mssse3 -o vec64 vec.c -lm
[[ "$(./vec64)" == "$(./qrx-x64 ./vec64)" ]] && ok "vectorised x86-64 program (SSE2/SSSE3) == native" || ko "vectorised x86-64 program"
# straight-line flow test (flags dead and consumed through setcc/cmovcc/jcc/adc/sbb, 8..64 bits, mul/div,
# shifts by CL, rotates) and rep movs/stos with overlaps and page crossings: with and without the block cache
flow_ok=1
for seed in 21 22; do
  python3 "$HERE/tests/gen-flow-test64.py" $seed 3000 > fl$seed.S && gcc -nostdlib -static -o fl$seed fl$seed.S || flow_ok=0
  n="$(./fl$seed | od -An -tx8)"
  [[ -n "$n" && "$n" == "$(./qrx-x64 ./fl$seed | od -An -tx8)" && "$n" == "$(QRX_X64_BLK=0 ./qrx-x64 ./fl$seed | od -An -tx8)" ]] || flow_ok=0
done
[[ $flow_ok == 1 ]] && ok "x86-64 flow test (2 seeds x 3000 ops) == native, with and without block cache" || ko "x86-64 flow test"
simd_ok=1
for seed in 31 32; do
  python3 "$HERE/tests/gen-sse-test64.py" $seed 3000 > sv$seed.S && gcc -nostdlib -static -o sv$seed sv$seed.S || simd_ok=0
  n="$(./sv$seed | od -An -tx8)"
  [[ -n "$n" && "$n" == "$(./qrx-x64 ./sv$seed | od -An -tx8)" && "$n" == "$(QRX_X64_BLK=0 ./qrx-x64 ./sv$seed | od -An -tx8)" ]] || simd_ok=0
done
[[ $simd_ok == 1 ]] && ok "x86-64 SSE test (moves, integer SIMD, shifts, shuffles; 2 seeds x 3000 ops) == native" || ko "x86-64 SSE test"
# the same with SSE floating point: arithmetic, min/max, compares, conversions, (u)comis and MXCSR rounding
# modes over numbers, infinities, NaNs and denormals
simd_ok=1
for seed in 41 42; do
  python3 "$HERE/tests/gen-sse-test64.py" $seed 3000 fp > sf$seed.S && gcc -nostdlib -static -o sf$seed sf$seed.S || simd_ok=0
  n="$(./sf$seed | od -An -tx8)"
  [[ -n "$n" && "$n" == "$(./qrx-x64 ./sf$seed | od -An -tx8)" && "$n" == "$(QRX_X64_BLK=0 ./qrx-x64 ./sf$seed | od -An -tx8)" ]] || simd_ok=0
done
[[ $simd_ok == 1 ]] && ok "x86-64 SSE floating point test (2 seeds x 3000 ops) == native" || ko "x86-64 SSE floating point test"
gcc -O1 -static -o repstr64 "$HERE/tests/x64/repstr.c"
n="$(./repstr64)"
[[ -n "$n" && "$n" == "$(./qrx-x64 ./repstr64)" && "$n" == "$(QRX_X64_BLK=0 ./qrx-x64 ./repstr64)" ]] && ok "x86-64 rep movs/stos (overlaps, page crossings, backwards) == native" || ko "x86-64 rep movs/stos"
gcc -O1 -static -o smc64 "$HERE/tests/x64/smc.c"
n="$(./smc64)"
[[ -n "$n" && "$n" == "$(./qrx-x64 ./smc64)" && "$n" == "$(QRX_X64_BLK=0 ./qrx-x64 ./smc64)" ]] && ok "x86-64 self-modifying code (300 rewrites) == native" || ko "x86-64 self-modifying code"
n="$(./vec32)"; e="$(./qrx-i386 ./vec32)"
[[ "$n" == "$e" ]] && ok "vectorised SSE2/SSSE3 i386 program == native" || ko "vectorised program: '$n' vs '$e'"
if command -v i686-w64-mingw32-gcc >/dev/null; then
  i686-w64-mingw32-gcc -O3 -msse2 -mssse3 -mfpmath=sse -o vecw.exe vec.c
  w="$(./qrx-win32 vecw.exe 2>/dev/null)"
  [[ "$w" == "$n" ]] && ok "vectorised SSE2/SSSE3 Win32 PE (MinGW) == native" || ko "vectorised Win32 PE: '$w' vs '$n'"
else sk "vectorised Win32 PE (no mingw)"; fi

# 3. static glibc program
cat > hello.c <<'EOF'
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
int main(int argc, char **argv) { double s = 0; int i; char *m = malloc(100000);
  for (i = 1; i < 1000; i++) s += sin(i) / i;
  memset(m, 'x', 99999); m[99999] = 0;
  printf("hello argc=%d s=%.12f len=%zu sqrt2=%.15f\n", argc, s, strlen(m), sqrt(2.0)); return 3; }
EOF
gcc -m32 -static -O2 -o hello32 hello.c -lm
n="$(./hello32 a b)"; nrc=$?; e="$(./qrx-i386 ./hello32 a b)"; erc=$?
[[ "$n" == "$e" && $nrc == $erc ]] && ok "static glibc i386 program (output + exit code $erc)" || ko "static glibc program: '$n'/$nrc vs '$e'/$erc"

# 4. BusyBox applets (native vs emulated)
if [[ -n "$BB" && -x "$BB" ]]; then
  while IFS= read -r l; do
    [[ -z "$l" || "$l" == \#* ]] && continue
    n="$("$BB" sh -c "$l" 2>&1)"; e="$(timeout 120 ./qrx-i386 "$BB" sh -c "$l" 2>&1)"
    [[ "$n" == "$e" ]] && ok "busybox: $l" || { ko "busybox: $l"; echo " native: ${n:0:200}"; echo " emu   : ${e:0:200}"; }
  done < "$HERE/tests/busybox-cmds.txt"
else sk "busybox tests (no i386 busybox given)"; fi

# 5. Win32
if [[ -n "$ROS" && -f "$ROS/calc.exe" ]]; then
  cp "$ROS/calc.exe" "$ROS/winmine.exe" .
  out="$(./qrx-win32 -s "$HERE/../apps-22.5.12/x86/calc-test.txt" calc.exe 2>/dev/null)"; rc=$?
  echo "$out" | grep EXPECT
  [[ $rc == 0 ]] && echo "$out" | grep -q "expect_fail=0" && ok "ReactOS calc.exe scripted test" || ko "ReactOS calc.exe scripted test"
  ./qrx-win32 -s "$HERE/../apps-22.5.12/x86/winmine-test.txt" winmine.exe >/dev/null 2>&1 && [[ -s winmine-game.ppm && -s winmine-menu.ppm ]] && ok "ReactOS winmine.exe (menu + game snapshots)" || ko "ReactOS winmine.exe"
else sk "ReactOS calc/winmine (no System32 dir given)"; fi
# card games: program-supplied DLL (cards.dll), ANSI APIs, pattern brushes, clip exclusion
if [[ -n "$ROS" && -f "$ROS/sol.exe" && -f "$ROS/cards.dll" ]]; then
  cp "$ROS/sol.exe" "$ROS/spider.exe" "$ROS/cards.dll" .
  CK="python3 -B $HERE/tests/check-cards.py"
  ./qrx-win32 -s "$HERE/../apps-22.5.12/x86/sol-test.txt" sol.exe >/dev/null 2>&1 && $CK felt sol-dealt.ppm && $CK differ sol-dealt.ppm sol-drag.ppm \
    && ok "ReactOS sol.exe (cards.dll, deal + drag)" || ko "ReactOS sol.exe"
  ./qrx-win32 -s "$HERE/../apps-22.5.12/x86/spider-test.txt" spider.exe >/dev/null 2>&1 && $CK felt spider-game.ppm && $CK differ spider-dialog.ppm spider-game.ppm \
    && ok "ReactOS spider.exe (dialog + deal)" || ko "ReactOS spider.exe"
else sk "ReactOS sol/spider (no System32 dir given)"; fi
if command -v i686-w64-mingw32-gcc >/dev/null; then
  i686-w64-mingw32-gcc -O2 -mwindows -o qrxclock.exe "$HERE/win32/apps/qrxclock.c" -lgdi32
  ./qrx-win32 -s "$HERE/../apps-22.5.12/x86/clock-test.txt" qrxclock.exe >/dev/null 2>&1 && [[ -s clock-analog.ppm && -s clock-digital.ppm && -s clock-info.ppm ]] && ok "QRXClock (MinGW PE) analog/digital/info snapshots" || ko "QRXClock"
else sk "QRXClock (no mingw)"; fi
if command -v i686-w64-mingw32-gcc >/dev/null; then
  i686-w64-mingw32-gcc -O2 -mwindows -o dxtest.exe "$HERE/win32/apps/dxtest.c" -lddraw -ldsound -ldinput -ldxguid
  rm -f dxtest.log dx-frame.ppm
  ./qrx-win32 -s "$HERE/../apps-22.5.12/x86/dx-test.txt" dxtest.exe 60 >/dev/null 2>&1
  grep -q "RESULT PASS" dxtest.log 2>/dev/null && [[ -s dx-frame.ppm ]] && ok "DirectX 3 test (DirectDraw 640x480x8 flip/palette/colour key/GetDC, DirectSound, DirectInput)" \
    || { ko "DirectX 3 test"; grep -E "FAIL|RESULT" dxtest.log 2>/dev/null; }
  # the run above drew straight into the (simulated, pitch 704) display buffers; the
  # copying path must show exactly the same frame
  mv dx-frame.ppm dx-frame-rtg.ppm; rm -f dxtest.log
  QRX_DX_RTG=0 ./qrx-win32 -s "$HERE/../apps-22.5.12/x86/dx-test.txt" dxtest.exe 60 >/dev/null 2>&1
  grep -q "RESULT PASS" dxtest.log 2>/dev/null && cmp -s dx-frame.ppm dx-frame-rtg.ppm \
    && ok "DirectDraw RTG direct (surfaces mapped onto display buffers) == copying path" || ko "DirectDraw RTG direct vs copy"
else sk "DirectX test (no mingw)"; sk "DirectDraw RTG direct (no mingw)"; fi

# qrx-win64: 64-bit Windows programs (MinGW x86-64) on the same HLE, through the x64 bridge
if command -v x86_64-w64-mingw32-gcc >/dev/null; then
  FT=""; [ -f /usr/include/freetype2/ft2build.h ] && FT="-DQRX_FREETYPE -I/usr/include/freetype2 -lfreetype"   # DirectWrite
  gcc "${CF[@]}" -Wno-unused-function -Wno-misleading-indentation -Wno-parentheses -o qrx-win64 "$HERE"/core/qrx86core.c "$HERE"/core/qrx64core.c \
      $(ls "$HERE"/win32/*.c | grep -v qrx_win32_main.c) "$HERE"/win64/qrx_win64.c "$HERE"/win64/authenticode.c "$WK/libqmath.a" $FT -lm && ok "build qrx-win64" || ko "build qrx-win64"
  cat > w64hello.c <<'EOC'
#include <windows.h>
#include <stdio.h>
static DWORD WINAPI th(LPVOID p) { InterlockedAdd((LONG *)p, 21); Sleep(5); return 0; }
int main(int argc, char **argv) {
    LONG v = 0; HANDLE h[2]; SYSTEM_INFO si; CRITICAL_SECTION cs; char b[64];
    InitializeCriticalSection(&cs); EnterCriticalSection(&cs); LeaveCriticalSection(&cs);
    h[0] = CreateThread(NULL, 0, th, &v, 0, NULL); h[1] = CreateThread(NULL, 0, th, &v, 0, NULL);
    WaitForMultipleObjects(2, h, TRUE, INFINITE);
    GetNativeSystemInfo(&si); snprintf(b, sizeof b, "%s|%d", argv[1], argc);
    printf("x64 threads=%ld arch=%u ptr=%zu args=%s f=%.3f ll=%lld\n", v, si.wProcessorArchitecture, sizeof(void *), b, 2.5, -1234567890123LL);
    return 7;
}
EOC
  x86_64-w64-mingw32-gcc -O2 -o w64hello.exe w64hello.c
  out="$(./qrx-win64 w64hello.exe eins 2>/dev/null)"; rc=$?
  [[ "$out" == "x64 threads=42 arch=9 ptr=8 args=eins|2 f=2.500 ll=-1234567890123" && $rc == 7 ]] && ok "qrx-win64: console program (threads, critical section, printf, exit code)" || ko "qrx-win64 console: '$out' rc=$rc"
  x86_64-w64-mingw32-gcc -O2 -mwindows -o qrxclock64.exe "$HERE/win32/apps/qrxclock.c" -lgdi32
  rm -f clock-analog.ppm clock-digital.ppm clock-info.ppm
  ./qrx-win64 -s "$HERE/../apps-22.5.12/x86/clock-test.txt" qrxclock64.exe >/dev/null 2>&1 && [[ -s clock-analog.ppm && -s clock-digital.ppm && -s clock-info.ppm ]] \
    && ok "qrx-win64: QRXClock x64 (window class, messages, paint, menu, timer, dialog)" || ko "qrx-win64 QRXClock"
  x86_64-w64-mingw32-gcc -O2 -o w64net.exe "$HERE/tests/x64/w64net.c" -lws2_32 -lmswsock -lcrypt32
  out="$(QRX_NET_PROXY=0 timeout 60 ./qrx-win64 w64net.exe 2>/dev/null)"; rc=$?
  [[ "$out" == "net=127" && $rc == 0 ]] && ok "qrx-win64: Winsock (host sockets, WSAEventSelect, getaddrinfo, RegisterWaitForSingleObject, AcceptEx/ConnectEx on a completion port, ROOT certificate store)" || ko "qrx-win64 Winsock: '$out' rc=$rc"
  # x64 SEH (__try/__except/__finally, RaiseException, cross-frame unwind): needs clang for __try
  if command -v clang >/dev/null; then
    if clang --target=x86_64-windows-gnu -fms-extensions -fuse-ld=lld -O2 -o seh64.exe "$HERE/tests/x64/seh.c" 2>/dev/null; then
      out="$(timeout 60 ./qrx-win64 seh64.exe 2>/dev/null)"
      exp=$'1 av code=c0000005 writeaddr=0\n2 div code=c0000094 r=-1\n3 raise code=e0004242 p0=1234\n4 finally_unwind fin=1 caught=1\n5 deep seq=3,2,1 caught=1\n6 nested seq=1,2,3\nDONE'
      [[ "$out" == "$exp" ]] && ok "qrx-win64: x64 SEH (__try/__except AV+div0+RaiseException, __finally unwind, deep cross-frame unwind, nested)" || ko "qrx-win64 SEH: '$out'"
    else sk "qrx-win64 SEH (clang cannot target x86_64-windows-gnu)"; fi
  else sk "qrx-win64 SEH (no clang)"; fi

  # WaitOnAddress / WakeByAddress (futex-style wait): immediate return, timeout, cross-thread wake
  if command -v clang >/dev/null; then
    if clang --target=x86_64-windows-gnu -fms-extensions -fuse-ld=lld -O2 -o woa64.exe "$HERE/tests/x64/woa.c" -lsynchronization 2>/dev/null; then
      out="$(timeout 60 ./qrx-win64 woa64.exe 2>/dev/null)"
      exp=$'1 immediate r=1\n2 timeout r=0 err=1460\n3 woken r=1 val=1\nDONE'
      [[ "$out" == "$exp" ]] && ok "qrx-win64: WaitOnAddress/WakeByAddress (immediate, timeout, cross-thread wake)" || ko "qrx-win64 WaitOnAddress: '$out'"
    else sk "qrx-win64 WaitOnAddress (clang cannot target x86_64-windows-gnu)"; fi
  else sk "qrx-win64 WaitOnAddress (no clang)"; fi

  # COM apartments: CoInitializeEx/RoInitialize fill TEB->ReservedForOle (Chromium CHECKs the flags)
  if command -v clang >/dev/null; then
    if clang --target=x86_64-windows-gnu -fms-extensions -fuse-ld=lld -O2 -o comapt64.exe "$HERE/tests/x64/comapt.c" -lole32 2>/dev/null; then
      out="$(timeout 60 ./qrx-win64 comapt64.exe 2>/dev/null)"
      exp=$'1 sta hr=0 apt=1\n2 mta hr=0 apt=2 again=80010106\n3 uninit apt=0\n4 ro hr=0 apt=2\nDONE'
      [[ "$out" == "$exp" ]] && ok "qrx-win64: COM apartments (STA/MTA in TEB OLE TLS, RPC_E_CHANGED_MODE, RoInitialize)" || ko "qrx-win64 COM apartments: '$out'"
    else sk "qrx-win64 COM apartments (clang cannot target x86_64-windows-gnu)"; fi
  else sk "qrx-win64 COM apartments (no clang)"; fi

  # RegisterWaitForSingleObject: a late UnregisterWaitEx of a fired once-only wait must not cancel a newer wait
  if command -v clang >/dev/null; then
    if clang --target=x86_64-windows-gnu -fms-extensions -fuse-ld=lld -O2 -o rwait64.exe "$HERE/tests/x64/rwait.c" 2>/dev/null; then
      out="$(timeout 60 ./qrx-win64 rwait64.exe 2>/dev/null)"
      exp=$'1 a reg=1 fired=1\n2 b reg=1 distinct=1\n3 b fired=1\nDONE'
      [[ "$out" == "$exp" ]] && ok "qrx-win64: RegisterWaitForSingleObject handles stay unique (late UnregisterWaitEx)" || ko "qrx-win64 RegisterWait: '$out'"
    else sk "qrx-win64 RegisterWait (clang cannot target x86_64-windows-gnu)"; fi
  else sk "qrx-win64 RegisterWait (no clang)"; fi
else sk "qrx-win64 (no x86_64-w64-mingw32-gcc)"; fi

echo "QRX-X86-HOST-TESTS pass=$pass fail=$fail skip=$skip"
[[ $fail == 0 ]]
