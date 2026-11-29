#!/usr/bin/env bash
# Writes patches/<pkg>/qrx-aros.patch: the difference between the unchanged archive (for a PawCAD
# archive: with PawCAD's patch applied, which stays PawCAD's) and the working tree $PS_WORK/src/<pkg>,
# where the port is edited. New files are included.
#   mkpatch.sh PKG
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
pkg=${1:?usage: mkpatch.sh PKG}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; mkdir -p "$T/a"
if file=$(awk -v p="$pkg" '$1==p{print $3; f=1} END{exit !f}' "$PS_TOOLS/sources.list"); then
  A="$QRX_REPO/upstream/$(awk -v p="$pkg" '$1==p{print ($2=="repo") ? $4 : "pawslic3"}' "$PS_TOOLS/sources.list")/$file"; base=
else file=$(awk -v p="$pkg" '$1==p{print $3}' "$FC_TOOLS/sources.list"); A="$QRX_REPO/upstream/freecad/$file"; base="$FC_TOOLS/patches/$pkg"; fi
top=$(tar -tf "$A" | sed 's|^\./||' | cut -d/ -f1 | sort -u | grep -v '^$')
if [ "$(echo "$top" | wc -l)" = 1 ]; then tar -xf "$A" -C "$T/a" --strip-components=1; else tar -xf "$A" -C "$T/a"; fi
if [ -n "$base" ] && [ -d "$base" ]; then for p in "$base"/*.patch; do [ -f "$p" ] && patch -d "$T/a" -p1 -s < "$p"; done; fi
# patches of others that we take unchanged (e.g. NN-debian-*.patch from Debian's package) come
# before ours: qrx-aros.patch is the difference to the tree with them applied
for p in "$PS_TOOLS/patches/$pkg"/*.patch; do
  [ -f "$p" ] && [ "$(basename "$p")" != qrx-aros.patch ] && patch -d "$T/a" -p1 -s < "$p"
done
ln -s "$PS_WORK/src/$pkg" "$T/b"
mkdir -p "$PS_TOOLS/patches/$pkg"
EX=(); [ -f "$PS_TOOLS/patches/$pkg/mkpatch.exclude" ] && while read -r x; do [ -n "$x" ] && EX+=(-x "$x"); done < "$PS_TOOLS/patches/$pkg/mkpatch.exclude"
(cd "$T" && diff -ruN --no-dereference -x '*.orig' -x '*.rej' -x '__pycache__' "${EX[@]}" a b/ ) | sed 's|^\(+++ b\)//|\1/|' > "$PS_TOOLS/patches/$pkg/qrx-aros.patch" || true
[ -s "$PS_TOOLS/patches/$pkg/qrx-aros.patch" ] || rm -f "$PS_TOOLS/patches/$pkg/qrx-aros.patch"
grep -c '^+++ ' "$PS_TOOLS/patches/$pkg/qrx-aros.patch" 2>/dev/null | sed 's/$/ files changed/'
