#!/bin/bash
# Unpacks VLC and FFmpeg from upstream/vlc (the unchanged release archives, checked against
# upstream/vlc/SHA256SUMS) into $VLC_WORK/src and applies the QRX patches from patches/.
# Without the archives in the repository it downloads them first (same files, same checksums).
set -eu
. "$(dirname "$0")/env.sh"
U=$VLC_REPO/upstream/vlc
mkdir -p "$VLC_WORK/src" "$VLC_WORK/dl"
for f in vlc_$VLC_VERSION.orig.tar.xz ffmpeg_$FFMPEG_VERSION.orig.tar.xz; do
  if [ -f "$U/$f" ]; then cp "$U/$f" "$VLC_WORK/dl/"; else
    case $f in vlc*) p=v/vlc ;; *) p=f/ffmpeg ;; esac
    curl -fL -o "$VLC_WORK/dl/$f" "http://archive.ubuntu.com/ubuntu/pool/universe/$p/$f"
  fi
done
(cd "$VLC_WORK/dl" && grep -E "vlc_$VLC_VERSION|ffmpeg_$FFMPEG_VERSION" "$U/SHA256SUMS" | grep -v '\.asc' | sha256sum -c)
cd "$VLC_WORK/src"
rm -rf vlc-$VLC_VERSION ffmpeg-$FFMPEG_VERSION
tar xf "$VLC_WORK/dl/vlc_$VLC_VERSION.orig.tar.xz"
tar xf "$VLC_WORK/dl/ffmpeg_$FFMPEG_VERSION.orig.tar.xz"
for p in "$VLC_HERE"/patches/ffmpeg-*.patch; do [ -f "$p" ] && patch -p1 -d ffmpeg-$FFMPEG_VERSION < "$p"; done
for p in "$VLC_HERE"/patches/vlc-*.patch; do [ -f "$p" ] && patch -p1 -d vlc-$VLC_VERSION < "$p"; done
# our own files (src/core/aros, src/modules/qrx) go into the tree in build-vlc.sh
echo "sources ready in $VLC_WORK/src"
