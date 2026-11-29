#!/usr/bin/env bash
# Writes patches/<pkg>/qrx-aros.patch: the difference between the unchanged archive and the working
# tree $FC_WORK/src/<pkg>, where the port is edited. New files are included.
#   mkpatch.sh PKG
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
pkg=${1:?usage: mkpatch.sh PKG}
file=$(awk -v p="$pkg" '$1==p{print $3}' "$FC_TOOLS/sources.list")
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
A="$QRX_REPO/upstream/freecad/$file"; mkdir -p "$T/a"
top=$(tar -tf "$A" | sed 's|^\./||' | cut -d/ -f1 | sort -u | grep -v '^$')
if [ "$(echo "$top" | wc -l)" = 1 ]; then tar -xf "$A" -C "$T/a" --strip-components=1; else tar -xf "$A" -C "$T/a"; fi
ln -s "$FC_WORK/src/$pkg" "$T/b"
mkdir -p "$FC_TOOLS/patches/$pkg"
# patches/<pkg>/mkpatch.exclude: names the build step adds to the tree (one diff -x pattern a line)
EX=(); [ -f "$FC_TOOLS/patches/$pkg/mkpatch.exclude" ] && while read -r x; do [ -n "$x" ] && EX+=(-x "$x"); done < "$FC_TOOLS/patches/$pkg/mkpatch.exclude"
(cd "$T" && diff -ruN --no-dereference -x '*.orig' -x '*.rej' -x '__pycache__' "${EX[@]}" a b/ ) | sed 's|^\(+++ b\)//|\1/|' > "$FC_TOOLS/patches/$pkg/qrx-aros.patch" || true
[ -s "$FC_TOOLS/patches/$pkg/qrx-aros.patch" ] || rm -f "$FC_TOOLS/patches/$pkg/qrx-aros.patch"
grep -c '^+++ ' "$FC_TOOLS/patches/$pkg/qrx-aros.patch" 2>/dev/null | sed 's/$/ files changed/'
