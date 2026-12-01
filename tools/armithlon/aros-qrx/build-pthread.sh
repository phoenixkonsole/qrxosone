#!/usr/bin/env bash
# Rebuilds only AROS 64's static pthread library (libpthread.a in the SDK) from compiler/pthread of AROS
# 5b5fd4c with the pthread part of aros-5b5fd4c-qrx-m68k64.patch, and puts it into an existing AROS 64
# tree (build-linux.sh's or the one of prebuilt-toolchains); does nothing when lib/libpthread.qrx already
# names this patch's pthread part. Programs link libpthread.a statically: a
# fix in it needs no new kernel or kickstart, only a relink of the programs.
#   build-pthread.sh AROS-SOURCE-ARCHIVE LLVM-BIN NATIVE-M68K64
#     AROS-SOURCE-ARCHIVE  upstream/aros-deadwood/source/deadwood-AROS-master-5b5fd4cfd4f0.tar.xz
#     LLVM-BIN             the m68k64 clang's bin directory (clang, llvm-ar)
#     NATIVE-M68K64        the AROS 64 tree (AROS/Development/lib/libpthread.a is replaced, the old one
#                          kept as libpthread.a.orig the first time)
# Flags as AROS' linklibs on this target: -O2, soft float (pthread has no float code), no common symbols.
set -Eeuo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ARC="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"; LLVM="$(cd "$2" && pwd)"; N="$(cd "$3" && pwd)"
SDK="$N/AROS/Development"
W="$(mktemp -d)"; trap 'rm -rf "$W"' EXIT
tar xJf "$ARC" -C "$W" --wildcards '*/compiler/pthread/*'
S="$(echo "$W"/deadwood-AROS-*)/compiler/pthread"
# the pthread part of the QRX patch
python3 -I - "$HERE/aros-5b5fd4c-qrx-m68k64.patch" "$W/pthread.patch" <<'EOF'
import re, sys
src = open(sys.argv[1], errors='surrogateescape').read()
parts = re.split(r'(?m)^(?=diff --git )', src)
open(sys.argv[2], 'w', errors='surrogateescape').write(''.join(p for p in parts if p.startswith('diff --git a/compiler/pthread/')))
EOF
# the marker names the pthread part of the patch it was built from: up to date, nothing to do
# (QRX_PTHREAD_FORCE=1 builds anyway); a newer patch (another fix) gives another hash
STAMP="qrx-pthread $(sha256sum "$W/pthread.patch" | cut -c1-16)"
if [ "${QRX_PTHREAD_FORCE:-0}" != 1 ] && [ "$(cat "$SDK/lib/libpthread.qrx" 2>/dev/null)" = "$STAMP" ]; then
  echo "libpthread.a: up to date ($STAMP)"; exit 0
fi
patch -s -p1 -d "$S/../.." < "$W/pthread.patch"
FUNCS=$(sed -n '/^PTHREADFUNCS :=/,/^$/p' "$S/mmakefile.src" | grep -oE 'pthread_[a-z_np]+')
cd "$S"
objs=()
for f in pthread sched semaphore $FUNCS; do
  "$LLVM/clang" --target=m68k64-unknown-aros --sysroot="$SDK" -O2 -fno-common -Wall -Wno-unused -I. -c "$f.c" -o "$W/$f.o"
  objs+=("$W/$f.o")
done
rm -f "$W/libpthread.a"
"$LLVM/llvm-ar" rcs "$W/libpthread.a" "${objs[@]}"
[ -f "$SDK/lib/libpthread.a.orig" ] || cp "$SDK/lib/libpthread.a" "$SDK/lib/libpthread.a.orig"
cp "$W/libpthread.a" "$SDK/lib/libpthread.a"
cp pthread.h sched.h semaphore.h "$SDK/include/" 2>/dev/null || true
# the marker: which pthread fixes this library has (the hash of the patch's pthread part)
echo "$STAMP" > "$SDK/lib/libpthread.qrx"
echo "libpthread.a: ${#objs[@]} objects -> $SDK/lib/libpthread.a"
