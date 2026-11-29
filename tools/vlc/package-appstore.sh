#!/bin/bash
# Packs KittyPlay (VLC media player 3.0.24 for QRX OS One 64) for the QRX App Store:
# OUT/kittyplay-1.0-qrx-<rev>.tar.xz with the folder kittyplay/
#   kittyplay/Start         launcher (AmigaDOS script with the s bit: stack, then the program)
#   kittyplay/Start.info    its icon: the KittyPlay emblem as an AROS PNG icon (branding/make-branding.py)
#   kittyplay/logo.png      the emblem, 128 x 128, as the other App Store packages have
#   kittyplay/KittyPlay     the program (AROS 64 ELF, from build-vlc.sh, debug sections stripped)
#   kittyplay/README.txt    use, keys, where the source is
#   kittyplay/COPYING*.txt  the licences: VLC GPL-2.0-or-later (libVLC LGPL-2.1-or-later), FFmpeg LGPL-2.1-or-later
# KittyPlay keeps its settings in APPS:kittyplay/config (made on first start). Then prints the size and
# SHA-256 for the catalog (tools/armithlon/appstore/add-to-catalog.sh).
# usage: package-appstore.sh OUT [rev]
set -eu
. "$(dirname "$0")/env.sh"
qrx_mk_toolchain
OUT=$(mkdir -p "$1" && cd "$1" && pwd); REV=${2:-1}
P=$VLC_WORK/build/vlc/qrxvlc/qrxvlc
[ -s "$P" ] || { echo "no $P: run build-vlc.sh first"; exit 1; }
S=$(mktemp -d "$VLC_WORK/pkg.XXXXXX"); trap 'rm -rf "$S"' EXIT
D=$S/kittyplay; mkdir -p "$D"
m68k64-aros-strip --strip-debug -o "$D/KittyPlay" "$P"
cat > "$D/Start" <<'EOS'
; KittyPlay for QRX OS One 64, installed by the App Store
Stack 1000000
APPS:kittyplay/KittyPlay
EOS
python3 -I "$VLC_HERE/branding/make-branding.py" "$S/brand" >/dev/null
cp "$S/brand/Start.info" "$S/brand/logo.png" "$D/"
V=$VLC_WORK/src/vlc-$VLC_VERSION; F=$VLC_WORK/src/ffmpeg-$FFMPEG_VERSION
cp "$V/COPYING" "$D/COPYING-VLC-GPL-2.0.txt"
cp "$V/COPYING.LIB" "$D/COPYING-libVLC-LGPL-2.1.txt"
cp "$F/COPYING.LGPLv2.1" "$D/COPYING-FFmpeg-LGPL-2.1.txt"
cp "$VLC_HERE/README-package.txt" "$D/README.txt"
chmod 755 "$D/KittyPlay" "$D/Start"
A=$OUT/kittyplay-1.0-qrx-$REV.tar.xz
# reproducible: fixed order, owner and times
tar --sort=name --owner=0 --group=0 --numeric-owner --mtime='2026-11-28 00:00Z' -C "$S" -cf - kittyplay | xz -9e -T1 > "$A"
echo "archive:   $A"
echo "bytes:     $(wc -c < "$A")"
echo "installed: $(du -sb "$D" | cut -f1)"
echo "sha256:    $(sha256sum "$A" | cut -d' ' -f1)"
