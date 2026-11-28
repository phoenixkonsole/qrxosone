#!/usr/bin/env bash
# Writes patches/<pkg>/qrx-aros.patch: the difference between the unchanged archive and the working
# tree $GIMP_WORK/src/<pkg>, where the port is edited. New files are included.
#   mkpatch.sh PKG
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
pkg=${1:?usage: mkpatch.sh PKG}
file=$(awk -v p="$pkg" '$1==p{print $3}' "$GIMP_TOOLS/sources.list")
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mkdir -p "$T/a" && tar -xf "$QRX_REPO/upstream/gimp/$file" -C "$T/a" --strip-components=1
ln -s "$GIMP_WORK/src/$pkg" "$T/b"
mkdir -p "$GIMP_TOOLS/patches/$pkg"
# patches/<pkg>/mkpatch.exclude: names the build step adds to the tree (one diff -x pattern a line)
EX=(); [ -f "$GIMP_TOOLS/patches/$pkg/mkpatch.exclude" ] && while read -r x; do [ -n "$x" ] && EX+=(-x "$x"); done < "$GIMP_TOOLS/patches/$pkg/mkpatch.exclude"
(cd "$T" && diff -ruN --no-dereference -x '*.orig' -x '*.rej' -x '__pycache__' "${EX[@]}" a b/ ) | sed 's|^\(+++ b\)//|\1/|' > "$GIMP_TOOLS/patches/$pkg/qrx-aros.patch" || true
[ -s "$GIMP_TOOLS/patches/$pkg/qrx-aros.patch" ] || rm -f "$GIMP_TOOLS/patches/$pkg/qrx-aros.patch"
grep -c '^+++ ' "$GIMP_TOOLS/patches/$pkg/qrx-aros.patch" 2>/dev/null | sed 's/$/ files changed/'
