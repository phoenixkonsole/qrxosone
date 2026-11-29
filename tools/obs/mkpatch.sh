#!/usr/bin/env bash
# Writes patches/<pkg>/qrx-aros.patch: the difference between the unchanged archive (upstream/obs-studio,
# or upstream/vlc for ffmpeg; the KittyPlay patch is applied first and not repeated) and the edited tree
# $OBS_EDIT/<pkg> (default $OBS_WORK/src/<pkg>). Edit there, run mkpatch.sh <pkg>, then build.sh -f <pkg>
# (which unpacks again into $OBS_WORK/src and applies the patch). Our new files are not in the patch:
# they live in tools/obs/qrx and are copied in by pkgs/<pkg>.sh (files listed in qrx/<pkg>.files are skipped).
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
pkg=${1:?usage: mkpatch.sh PKG}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
if [ "$pkg" = ffmpeg ]; then
  file=$(awk '/ffmpeg_.*orig.tar.xz$/{print $2}' "$QRX_REPO/upstream/vlc/SHA256SUMS")
  mkdir "$T/a"; tar -xf "$QRX_REPO/upstream/vlc/$file" -C "$T/a" --strip-components=1
  for p in "$QRX_REPO"/tools/vlc/patches/ffmpeg-*.patch; do patch -d "$T/a" -p1 -s < "$p"; done
else
  file=$(awk -v p="$pkg" '$1==p{print $3}' "$OBS_TOOLS/sources.list")
  mkdir "$T/a"; tar -xf "$QRX_REPO/upstream/obs-studio/$file" -C "$T/a" --strip-components=1
fi
mkdir -p "$OBS_TOOLS/patches/$pkg"
out="$OBS_TOOLS/patches/$pkg/qrx-aros.patch"
(cd "$T" && ln -s "${OBS_EDIT:-$OBS_WORK/src}/$pkg" b && diff -ruN --no-dereference -x '*.orig' -x '*.rej' -x '__pycache__' -x .git a b/ || true) \
  | sed -e 's|^--- a/|--- a/|' -e 's|^+++ b//|+++ b/|' > "$out"
echo "$out: $(grep -c '^+++ ' "$out") files"
