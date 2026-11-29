#!/bin/bash
# Packs the built player for the QRX App Store (QRX OS One 64): OUT/vlc-3.0.24-qrx-<rev>.tar.xz
# with the folder vlc/
#   vlc/Start            launcher (AmigaDOS script with the s bit: stack, then the program)
#   vlc/qrxvlc           the program (AROS 64 ELF, from build-vlc.sh, debug sections stripped)
#   vlc/README.txt       use, keys, where the source is
#   vlc/COPYING*.txt     the licences: VLC GPL-2.0-or-later (libVLC LGPL-2.1-or-later), FFmpeg LGPL-2.1-or-later
# VLC keeps its settings in APPS:vlc/config (made on first start). Then prints the size and SHA-256
# for the catalog (tools/armithlon/appstore/add-to-catalog.sh).
# usage: package-appstore.sh OUT [rev]
set -eu
. "$(dirname "$0")/env.sh"
qrx_mk_toolchain
OUT=$(mkdir -p "$1" && cd "$1" && pwd); REV=${2:-1}
P=$VLC_WORK/build/vlc/qrxvlc/qrxvlc
[ -s "$P" ] || { echo "no $P: run build-vlc.sh first"; exit 1; }
S=$(mktemp -d "$VLC_WORK/pkg.XXXXXX"); trap 'rm -rf "$S"' EXIT
D=$S/vlc; mkdir -p "$D"
m68k64-aros-strip --strip-debug -o "$D/qrxvlc" "$P"
# The launcher is not called "VLC": AROS names ignore case, it must not clash with the program.
cat > "$D/Start" <<'EOS'
; VLC media player for QRX OS One 64, installed by the App Store
Stack 1000000
APPS:vlc/qrxvlc
EOS
V=$VLC_WORK/src/vlc-$VLC_VERSION; F=$VLC_WORK/src/ffmpeg-$FFMPEG_VERSION
cp "$V/COPYING" "$D/COPYING-VLC-GPL-2.0.txt"
cp "$V/COPYING.LIB" "$D/COPYING-libVLC-LGPL-2.1.txt"
cp "$F/COPYING.LGPLv2.1" "$D/COPYING-FFmpeg-LGPL-2.1.txt"
cp "$VLC_HERE/README-package.txt" "$D/README.txt"
chmod 755 "$D/qrxvlc" "$D/Start"
A=$OUT/vlc-$VLC_VERSION-qrx-$REV.tar.xz
# reproducible: fixed order, owner and times
tar --sort=name --owner=0 --group=0 --numeric-owner --mtime='2026-11-28 00:00Z' -C "$S" -cf - vlc | xz -9e -T1 > "$A"
echo "archive:   $A"
echo "bytes:     $(wc -c < "$A")"
echo "installed: $(du -sb "$D" | cut -f1)"
echo "sha256:    $(sha256sum "$A" | cut -d' ' -f1)"
