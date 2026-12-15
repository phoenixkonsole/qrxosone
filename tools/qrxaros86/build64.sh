#!/bin/sh
# Build QRXAROS86 for QRX OS One 64 (m68k64 AROS).
#   ./build64.sh <m68k64 clang (tc/bin/clang)> <AROS 64 bin dir with native-m68k64> <output dir>
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
X86="$HERE/../../qrx-os-one/qrx-amiga68k-live-v0.20.3.7.4.6.6.22.5.11-amiga-launcher-jit-selftest/x86-runtime-22.5.12"
CLANG=${1:?m68k64 clang}; B=${2:?AROS bin dir}; OUT=${3:?output dir}
mkdir -p "$OUT"
export PATH="$B/linux-x86_64/tools:$B/darwin-aarch64/tools:$PATH"
printf '#!/bin/sh\nexec "%s" --sysroot "%s" "$@"\n' "$CLANG" "$B/native-m68k64/AROS/Development" > "$OUT/cc64"
chmod +x "$OUT/cc64"
[ -f "$OUT/libqmath.a" ] || bash "$X86/qmath/build-qmath.sh" "$OUT/cc64" "$(dirname "$CLANG")/llvm-ar" "$OUT" -O2 >/dev/null
"$OUT/cc64" -O2 -std=gnu11 -w -I"$HERE" -I"$X86/core" "$HERE"/qrx_aros86.c "$HERE"/qrx_aros86_exec.c "$HERE"/qrx_aros86_dos.c \
    "$HERE"/qrx_aros86_crt.c "$HERE"/qrx_aros86_gui.c "$HERE"/qrx_aros86_dev.c "$HERE"/qrx_aros86_net.c "$HERE"/qrx_aros86_mui.c "$HERE"/qrx_aros86_task.c "$HERE"/qrx_aros86_iff.c "$HERE"/qrx_aros86_rexx.c "$HERE"/qrx_aros86_z.c "$HERE"/qrx-aros86.c "$HERE"/qrxa64core.c "$HERE"/qrxarmcore.c "$X86/core/qrx86core.c" "$X86/core/qrx64core.c" "$OUT/libqmath.a" "$B/native-m68k64/AROS/Development/lib/libz.static.a" -o "$OUT/QRXAROS86"
echo "ok: $OUT/QRXAROS86"
