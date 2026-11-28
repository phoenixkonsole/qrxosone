#!/bin/bash
# Packs ThunderRaven for AROS (Thunderbird 153.8.0's source with the QRX patches, for QRX OS One 64)
# as a QRX App Store archive:
#   package-appstore.sh <obj-mail dir> <output dir> <revision>
# writes <output dir>/thunderraven-153.8.0-qrx64-<revision>.tar.xz holding thunderraven/:
#   ThunderRaven   Gecko's thunderraven program, without debug sections (llvm-strip --strip-debug)
#   omni.ja, application.ini, platform.ini                           package-mail.py
#   Start          the launcher (Execute script): PIPE:, the fonts, the environment, the profile
#   logo.png, ThunderRaven.info, Start.info   the logo, the icons as AROS PNG icons
#   Fonts/TrueType Bitstream Vera and Open Sans from the AROS source (Gecko reads FONTS:TrueType)
#   NOTICE         licences, trademarks and where the source is
# The archive is reproducible: the same input gives the same bytes and the same SHA-256.
# QRX_LLVM_STRIP: llvm-strip of the m68k64 LLVM; QRX_AROS_SRC: the AROS source (for the fonts).
set -euo pipefail
OBJ="${1:?usage: package-appstore.sh OBJ-MAIL OUT REVISION}"; OUT="${2:?}"; REV="${3:?}"
HERE="$(cd "$(dirname "$0")" && pwd)"
STRIP=${QRX_LLVM_STRIP:-/opt/qrx-os-one/ec64llvm/build/bin/llvm-strip}
AROSSRC=${QRX_AROS_SRC:-/opt/qrx-os-one/aros64/src}
VER=153.8.0
NAME=thunderraven-$VER-qrx64-$REV
D=thunderraven
W="$OUT/$NAME.work"
rm -rf "${W:?}"; mkdir -p "$W"
python3 -I "$HERE/package-mail.py" "$OBJ/dist/bin" "$W/$D"
"$STRIP" --strip-debug -o "$W/$D/ThunderRaven" "$W/$D/thunderraven"
rm -f "${W:?}/${D:?}/thunderraven"
mkdir -p "$W/$D/Fonts/TrueType"
cp "$AROSSRC"/workbench/fonts/truetype/bitstream/*.ttf "$AROSSRC"/workbench/fonts/truetype/opensans/*.ttf \
   "$W/$D/Fonts/TrueType/"
cp "$HERE/appstore/Start" "$HERE/appstore/NOTICE" "$W/$D/"
python3 "$HERE/../spidermonkey/branding/make-logo.py" "$W/logo" "$HERE/branding/thunderraven-logo-source.png" \
    thunderraven ThunderRaven 0.69 >/dev/null
cp "$W/logo/thunderraven-full-128.png" "$W/$D/logo.png"
cp "$W/logo/thunderraven-64.png" "$W/$D/ThunderRaven.info"
cp "$W/logo/thunderraven-64.png" "$W/$D/Start.info"
rm -rf "${W:?}/logo"
# fixed dates, owners and order: the same bytes on every build
find "$W/$D" -exec touch -h -d @1767225600 {} +
tar -C "$W" --sort=name --owner=0 --group=0 --numeric-owner --mtime=@1767225600 --format=gnu \
    -cf - "$D" | xz -9 -T1 -c > "$OUT/$NAME.tar.xz"
echo "installed bytes: $(du -sb "$W/$D" | cut -f1)"
rm -rf "${W:?}"
ls -l "$OUT/$NAME.tar.xz"; sha256sum "$OUT/$NAME.tar.xz"
