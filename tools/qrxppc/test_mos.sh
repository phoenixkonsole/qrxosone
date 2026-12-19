#!/bin/sh
# Host test of QRXMorphOS: build it, run the MorphOS test programs, compare.
#   ./test_mos.sh [work dir]
# The programs are rebuilt with clang/ld.lld (PowerPC target) when available,
# otherwise the prebuilt ones in mos-tests/bin are used.  Set WAYFARER to the
# path of a Wayfarer executable to also run its (real MorphOS) loader stub.
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
W=${1:-$(mktemp -d)}
mkdir -p "$W/T"
CC=${CC:-cc}
fail=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1" >&2; fail=$((fail + 1)); }

$CC -O2 -std=gnu99 -Wall -Wno-unused-parameter -I"$HERE" \
    "$HERE/qrx_mos.c" "$HERE/qrx_mos_exec.c" "$HERE/qrx_mos_dos.c" "$HERE/qrx_mos_libs.c" "$HERE/qrx_mos_gui.c" "$HERE/qrx_mos_mui.c" "$HERE/qrx_mos_native.c" "$HERE/qrx_mos_stubs.c" "$HERE/qrx_mos_sdl.c" "$HERE/qrx_mos_socket.c" "$HERE/qrx_mos_ahi.c" "$HERE/qrx_mos_math.c" "$HERE/qrx_mos_icon.c" "$HERE/qrx_mos_iffparse.c" "$HERE/qrx_mos_rexxbridge.c" "$HERE/qrx_mos_os3libs.c" "$HERE/qrx_mos_ixemul.c" "$HERE/qrx_mos_xad.c" "$HERE/qrx_mos_datatypes.c" "$HERE/qrx_vorbis.c" "$HERE/qrx_mos_fluid.c" "$HERE/qrx_mos_reggae.c" "$HERE/qrx_mod.c" "$HERE/qrx_ttf.c" "$HERE/qrx_mos_ttengine.c" "$HERE/qrx_os3_maggie.c" "$HERE/qrx_ppc_door.c" "$HERE/qrx_ppc_a64.c" \
    "$HERE/qrx_os3_bridge.c" "$HERE/qrx_os3_handler.c" "$HERE/qrx_os4_boopsi.c" "$HERE/qrx_os4_reaction.c" "$HERE/qrx_os4_gfx.c" "$HERE/qrx_os4_font.c" "$HERE/qrx_os4_png.c" "$HERE/qrx_os4_jpeg.c" "$HERE/qrx_os4_ilbm.c" "$HERE/qrx-mos.c" "$HERE/qrx_ppc.c" "$HERE/qrx_ppc_fpu.c" -lz -lm -o "$W/QRXMorphOS"
R="$W/QRXMorphOS"

P="$HERE/mos-tests/bin"
if command -v "${CLANG:-clang}" >/dev/null 2>&1 && command -v "${LLD:-ld.lld}" >/dev/null 2>&1 &&
   "$HERE/mos-tests/build.sh" "$W/mos" >/dev/null 2>&1; then
    P="$W/mos"
    echo "test programs rebuilt in $P"
else
    echo "using the prebuilt test programs in $P"
fi

out=$("$R" "$P/hello" eins "zwei drei")
case $out in
*"Hello from MorphOS PPC code on QRX!"*'eins "zwei drei"'*) ok "hello" ;;
*) bad "hello: $out" ;;
esac

if "$R" --assign "T=$W/T" "$P/apitest" > "$W/apitest.txt" 2>&1 &&
   grep -q "apitest: 0 failure(s)" "$W/apitest.txt"; then
    ok "apitest ($(grep -c '^PASS' "$W/apitest.txt") checks)"
else
    bad "apitest (see $W/apitest.txt)"
fi
# the exec calls the host answers behind the PowerPC door (qrx_mos_fast.h)
if cc -O2 -w -I"$HERE" "$HERE/test_mos_fast.c" -lm -o "$W/test_mos_fast" 2>/dev/null &&
   "$W/test_mos_fast" > "$W/fast.txt" 2>&1; then
    ok "fast calls ($(tail -1 "$W/fast.txt"))"
else
    bad "fast calls (see $W/fast.txt)"
fi
# the guest heap: random allocations and frees, everything merges again
if cc -O2 -w -I"$HERE" "$HERE/test_heap.c" "$HERE"/qrx_mos.c "$HERE"/qrx_mos_exec.c "$HERE"/qrx_mos_dos.c \
      "$HERE"/qrx_mos_libs.c "$HERE"/qrx_mos_gui.c "$HERE"/qrx_mos_mui.c "$HERE"/qrx_mos_native.c \
      "$HERE"/qrx_mos_stubs.c "$HERE"/qrx_mos_sdl.c "$HERE"/qrx_mos_socket.c "$HERE"/qrx_mos_ahi.c "$HERE"/qrx_mos_math.c "$HERE"/qrx_mos_icon.c "$HERE"/qrx_mos_iffparse.c "$HERE"/qrx_mos_rexxbridge.c "$HERE"/qrx_mos_os3libs.c "$HERE"/qrx_mos_ixemul.c "$HERE"/qrx_mos_xad.c "$HERE"/qrx_mos_datatypes.c "$HERE"/qrx_vorbis.c "$HERE"/qrx_mos_fluid.c "$HERE"/qrx_mos_reggae.c "$HERE"/qrx_mod.c "$HERE"/qrx_ttf.c "$HERE"/qrx_mos_ttengine.c "$HERE"/qrx_os3_maggie.c "$HERE"/qrx_ppc.c "$HERE"/qrx_ppc_fpu.c \
      "$HERE"/qrx_ppc_door.c "$HERE"/qrx_ppc_a64.c -lz -lm -o "$W/test_heap" 2>/dev/null && "$W/test_heap" > "$W/heap.txt" 2>&1; then
    ok "heap ($(cat "$W/heap.txt"))"
else
    bad "heap (see $W/heap.txt)"
fi
# sqlite's file pattern: 64-bit seeks past the end, SetFileSize64, read back
mkdir -p "$W/T"
if "$R" --assign "T=$W/T" "$P/files64" > "$W/files64.txt" 2>&1 &&
   grep -q "files64: 0 failure(s)" "$W/files64.txt"; then
    ok "files64 ($(grep -c '^PASS' "$W/files64.txt") checks)"
else
    bad "files64 (see $W/files64.txt)"
fi
# the same without a TCP stack: bsdsocket on in-process loopback sockets
if QRX_MOS_VSOCK=1 "$R" --assign "T=$W/T" "$P/apitest" > "$W/apitest-vsock.txt" 2>&1 &&
   grep -q "apitest: 0 failure(s)" "$W/apitest-vsock.txt"; then
    ok "apitest with in-process sockets (no TCP stack)"
else
    bad "apitest with in-process sockets (see $W/apitest-vsock.txt)"
fi

out=$("$R" "$P/args" report.txt COUNT=5 VERBOSE a b)
[ "$out" = "FILE=report.txt
COUNT=5
VERBOSE=yes
REST=a
REST=b" ] && ok "ReadArgs" || bad "ReadArgs: $out"

# a Workbench start: no CLI, the WBStartup message with the program's drawer and name
out=$("$R" --wb "$P/wbstart" 2>&1 || true)
case $out in
"wbstart: from the Workbench, 1 argument, wbstart in "*) ok "Workbench start (--wb)" ;;
*) bad "Workbench start: $out" ;;
esac
# icon.library on real .info files: PutDiskObject, GetDiskObject, FindToolType, MatchToolValue
if "$R" --assign "T=$W/T" "$P/icontest" > "$W/icontest.txt" 2>&1 &&
   grep -q "icontest: 0 failure(s)" "$W/icontest.txt"; then
    ok "icon.library ($(grep -c '^PASS' "$W/icontest.txt") checks)"
else
    bad "icon.library (see $W/icontest.txt)"
fi
out=$("$R" "$P/wbstart" 2>&1 || true)
case $out in *"started from a shell"*) ok "shell start without --wb" ;; *) bad "shell start: $out" ;; esac
if "$R" "$P/args" > "$W/args.txt" 2>&1; then bad "ReadArgs without FILE/A"
elif grep -q "required argument missing" "$W/args.txt"; then ok "ReadArgs /A error"
else bad "ReadArgs /A error text"; fi

"$R" "$P/compute" > "$W/compute.txt"
if [ -n "$(command -v "$CC")" ] &&
   $CC -O2 -ffp-contract=off -fno-builtin -DQRX_NATIVE "$HERE/mos-tests/compute.c" -lm -o "$W/compute-native" 2>/dev/null; then
    "$W/compute-native" > "$W/compute-native.txt"
    EXP="$W/compute-native.txt"
else
    EXP="$HERE/mos-tests/compute.expected"
fi
cmp -s "$W/compute.txt" "$EXP" && ok "CPU differential (compute.c, PPC vs native)" ||
    bad "compute differs: diff $EXP $W/compute.txt"

out=$("$R" "$P/threads" 2>&1)
case $out in
*"counter 800 (expected 800), most holders at once 1, overlap yes"*"nested wait in a hook: signal and message arrived"*"semaphore in a hook: waited for its holder"*"threads: 0 failure(s)"*)
    ok "multitasking (CreateNewProc, semaphore, ports, Delay, a Wait inside a hook)" ;;
*) bad "threads: $out" ;;
esac

out=$("$R" "$P/gui" 2>&1) && rc=0 || rc=$?
case $out in
*"no public screen (no display on this host)"*) [ $rc -eq 5 ] && ok "intuition without a display: clean failure" ||
    bad "gui exit code $rc" ;;
*"gui: 0 failure(s)"*) ok "gui (a display is present)" ;;
*) bad "gui: $out" ;;
esac

if "$R" "$P/libtest" > "$W/libtest.txt" 2>&1 && grep -q "libtest: 0 failure(s)" "$W/libtest.txt"; then
    ok "native MorphOS PPC library from a file ($(grep -c '^PASS' "$W/libtest.txt") checks)"
else
    bad "libtest (see $W/libtest.txt)"
fi

# powersdl's audio helpers, powersdl_image and powersdl_ttf (mos-tests/sdltest.c) on files made
# here: a PNG with alpha, a 24-bit BMP, a WAVE file, and a TrueType font from the host
FONT=${QRX_TEST_TTF:-/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf}
if [ -f "$P/sdltest" ] && [ -f "$FONT" ]; then
    cp "$FONT" "$W/T/sdl.ttf"
    python3 -I - "$W/T" <<'PYEOF'
import struct, sys, zlib
d = sys.argv[1]
def chunk(t, b): return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xFFFFFFFF)
rows = [b"\0" + bytes([255, 0, 0, 255, 0, 255, 0, 128, 0, 0, 255, 255])] * 2
png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", 3, 2, 8, 6, 0, 0, 0)) + \
      chunk(b"IDAT", zlib.compress(b"".join(rows))) + chunk(b"IEND", b"")
open(d + "/sdl.png", "wb").write(png)
# 2x2, bottom-up: the last row in the file is the top one (blue, white)
px = bytes([0, 0, 0, 0, 255, 0]) + b"\0\0" + bytes([255, 0, 0, 255, 255, 255]) + b"\0\0"
bmp = b"BM" + struct.pack("<IHHI", 54 + len(px), 0, 0, 54) + struct.pack("<IiiHHIIiiII", 40, 2, 2, 1, 24, 0, len(px), 0, 0, 0, 0) + px
open(d + "/sdl.bmp", "wb").write(bmp)
pcm = struct.pack("<200h", *[(i * 10000) % 30000 for i in range(200)])
wav = b"RIFF" + struct.pack("<I", 36 + len(pcm)) + b"WAVEfmt " + struct.pack("<IHHIIHH", 16, 1, 1, 22050, 44100, 2, 16) + \
      b"data" + struct.pack("<I", len(pcm)) + pcm
open(d + "/sdl.wav", "wb").write(wav)
PYEOF
    if "$R" --assign "T=$W/T" "$P/sdltest" > "$W/sdltest.txt" 2>&1 && grep -q "sdltest: 0 failure(s)" "$W/sdltest.txt"; then
        ok "powersdl audio, powersdl_image, powersdl_ttf ($(grep -c '^PASS' "$W/sdltest.txt") checks)"
    else
        bad "sdltest (see $W/sdltest.txt)"
    fi
fi

if "$R" "$HERE/mos-tests/compute.c" > "$W/notelf.txt" 2>&1; then bad "non-ELF accepted"
else ok "non-ELF refused"; fi

if [ -n "${WAYFARER:-}" ]; then
    "$R" "$WAYFARER" > "$W/wayfarer.txt" 2>&1 || true
    grep -q "Wayfarer requires MorphOS 3.21+ to run" "$W/wayfarer.txt" &&
        grep -q "encrypted" "$W/wayfarer.txt" &&
        ok "Wayfarer loader stub (real MorphOS binary)" || bad "Wayfarer (see $W/wayfarer.txt)"
fi

# library vectors against an AROS SDK's .fd files, when one is at hand
if [ -n "${QRX_AROS_FD:-}" ]; then
    python3 -I "$HERE/check_mos_lvos.py" "$QRX_AROS_FD" > "$W/lvos.txt" 2>&1 &&
        ok "library vectors match the .fd files ($(tail -1 "$W/lvos.txt"))" ||
        bad "library vectors (see $W/lvos.txt)"
fi

echo "$fail failure(s)"
[ $fail -eq 0 ]
