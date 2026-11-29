#!/usr/bin/env bash
# Packs the built LibreOffice for the QRX App Store (QRX OS One 64):
#   OUT/libreoffice-26.8.3.1-qrx64-<rev>.tar.xz with the folder libreoffice/
#     libreoffice/Start                 launcher (AmigaDOS script: stack, current directory)
#     libreoffice/program/soffice.bin   the program (ELF for AROS 64, from build.sh)
#     libreoffice/program/...           types.rdb, services.rdb, the configuration (instdir/program)
#     libreoffice/share/...             registry, filters, gallery, templates (instdir/share)
#     libreoffice/share/fonts/truetype  DejaVu (built from upstream/libreoffice/externals with fontforge)
#     libreoffice/presets, LICENSE ...  as in instdir
# Then prints size and SHA-256 for the catalog line (tools/armithlon/appstore/add-to-catalog.sh,
# with arch m68k64 as the 14th field).
#   package-appstore.sh OUT [rev]
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
OUT=$(mkdir -p "$1" && cd "$1" && pwd); REV=${2:-1}
I="$LO_SRC/instdir"
[ -s "$LO_WORK/soffice.bin" ] || { echo "no $LO_WORK/soffice.bin: run build.sh first"; exit 1; }
S=$(mktemp -d "$LO_WORK/pkg.XXXXXX"); trap 'rm -rf "$S"' EXIT
P="$S/libreoffice"
mkdir -p "$P"
# LibreOffice's own installation layout; no SDK, no debug data
rsync -a --exclude '*.debug' --exclude 'sdk' --exclude 'help' --exclude '*.a' --exclude '*-gdb.py' \
  --exclude soffice.bin "$I/" "$P/"
cp "$LO_WORK/soffice.bin" "$P/program/soffice.bin"            # stripped by build.sh
# fontconfig's configuration from the prefix (its paths are /APPS/libreoffice/...)
mkdir -p "$P/etc" "$P/share"
cp -a "$LO_STAGE/etc/fonts" "$P/etc/"
[ -d "$LO_STAGE/share/fontconfig" ] && cp -a "$LO_STAGE/share/fontconfig" "$P/share/"
# fonts: the 64-bit system has none; fontconfig finds share/fonts (see build-deps.sh, fontconfig)
F="$LO_WORK/dejavu"
if [ ! -f "$F/build/DejaVuSans.ttf" ]; then
  rm -rf "$F"; mkdir -p "$F"
  tar -xjf "$QRX_REPO/upstream/libreoffice/externals/fonts-dejavu_2.37.orig.tar.bz2" -C "$F" --strip-components=1
  make -C "$F" full-ttf >/dev/null
fi
mkdir -p "$P/share/fonts/truetype"
cp "$F"/build/DejaVu{Sans,Sans-Bold,Sans-Oblique,Sans-BoldOblique,Serif,Serif-Bold,Serif-Italic,Serif-BoldItalic,SansMono,SansMono-Bold}.ttf \
   "$P/share/fonts/truetype/"
cp "$F/LICENSE" "$P/share/fonts/truetype/DejaVu-LICENSE.txt"
# The launcher is not called "soffice": AROS names ignore case. More memory beyond 2 GB and a large
# stack, as Blender's; LibreOffice finds its installation from the program's path.
cat > "$P/Start" <<'EOF'
; LibreOffice 26.8.3.1 for QRX OS One 64, installed by the App Store
C:QRXMoreMemory >NIL:
Stack 16000000
CD APPS:libreoffice/program
APPS:libreoffice/program/soffice.bin --nologo
EOF
chmod 755 "$P/Start" "$P/program/soffice.bin"
A="$OUT/libreoffice-$LO_VERSION-qrx64-$REV.tar.xz"
tar --sort=name --owner=0 --group=0 --numeric-owner --mtime='2026-11-28 00:00Z' -C "$S" -cf - libreoffice \
  | xz -9e -T1 > "$A"
echo "archive:   $A"
echo "bytes:     $(wc -c < "$A")"
echo "installed: $(du -sb "$P" | cut -f1)"
echo "sha256:    $(sha256sum "$A" | cut -d' ' -f1)"
