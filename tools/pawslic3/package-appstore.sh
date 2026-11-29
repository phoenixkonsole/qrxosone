#!/usr/bin/env bash
# Packs the built PawSlic3 for the QRX App Store (QRX OS One 64):
#   package-appstore.sh OUTDIR [REVISION]
# writes OUTDIR/<id>-2.9.7-qrx64-<rev>.tar.xz holding <id>/ (installed as APPS:<id>; id and name in env.sh):
#   bin/<name>                    the program, everything linked in (stripped)
#   resources/                    PrusaSlicer's resources: profiles, shaders, icons, fonts, translations,
#                                 with PawSlic3's logo, icons and splash over Prusa's (appstore/branding)
#   lib/fonts                     DejaVu (Qt's fonts, from the GIMP port's fonts-dejavu-core)
#   share/ca-certificates         Mozilla's root certificates for curl
#   Start, NOTICE, LICENSES/
# Reproducible: the same build gives the same bytes. Prints size, installed size and SHA-256 for
# tools/armithlon/appstore/add-to-catalog.sh.
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
OUT=$(mkdir -p "${1:?usage: package-appstore.sh OUTDIR [REVISION]}" && cd "$1" && pwd); REV=${2:-1}
W="$PS_WORK/pkg"; rm -rf "$W"; mkdir -p "$W"
D="$W/$PS_APP_ID"
mkdir -p "$D/bin" "$D/lib/fonts" "$D/LICENSES" "$D/share"
# 1. program and resources
"$QRX_LLVM/bin/llvm-strip" --strip-debug -o "$D/bin/$PS_APP_NAME" "$PS_STAGE/bin/prusa-slicer"
rsync -a --exclude '*.ico' --exclude '*.icns' --exclude udev --exclude workflows "$PS_STAGE/resources/" "$D/resources/"
cp "$PS_TOOLS"/appstore/branding/icons/PrusaSlicer* "$PS_TOOLS"/appstore/branding/icons/splashscreen*.jpg "$D/resources/icons/"
cp -r "$PS_STAGE/share/ca-certificates" "$D/share/"
# 2. fonts for Qt (QT_QPA_FONTDIR in Start): DejaVu from the GIMP port's archive
mkdir -p "$W/dejavu" && (cd "$W/dejavu" && ar x "$QRX_REPO/upstream/gimp/fonts-dejavu-core_2.37-9_all.deb" && tar -xf data.tar.*)
cp "$W"/dejavu/usr/share/fonts/truetype/dejavu/*.ttf "$D/lib/fonts/"
# 3. start script, notice, icon, licences
fill() { sed -e "s|@APP_ID@|$PS_APP_ID|g" -e "s|@APP_NAME@|$PS_APP_NAME|g" "$1" > "$2"; }
fill "$PS_TOOLS/appstore/Start" "$D/Start"; fill "$PS_TOOLS/appstore/NOTICE" "$D/NOTICE"
cp "$PS_TOOLS/appstore/branding/icons/logo.png" "$D/logo.png"
S="$PS_WORK/src"
lic() { [ -f "$2" ] && cp "$2" "$D/LICENSES/$1" || echo "note: no licence file $2" >&2; }
lic PrusaSlicer-AGPL-3.0.txt "$S/slic3r-prusa/LICENSE"
lic wxWidgets.txt "$S/wxwidgets3.3/docs/licence.txt"
lic Qt-LGPL-3.0.txt "$S/qt6-base/LICENSES/LGPL-3.0-only.txt"; lic Qt-GPL-3.0.txt "$S/qt6-base/LICENSES/GPL-3.0-only.txt"
lic OpenCASCADE.txt "$S/opencascade/LICENSE_LGPL_21.txt"; lic OpenCASCADE-exception.txt "$S/opencascade/OCCT_LGPL_EXCEPTION.txt"
lic Boost.txt "$S/boost1.88/LICENSE_1_0.txt"; lic oneTBB.txt "$S/onetbb/LICENSE.txt"
lic CGAL-GPL.txt "$S/cgal/LICENSE.GPL"; lic CGAL-LGPL.txt "$S/cgal/LICENSE.LGPL"; lic CGAL.txt "$S/cgal/LICENSE"
lic GMP.txt "$S/gmp/COPYING.LESSERv3"; lic MPFR.txt "$S/mpfr4/COPYING.LESSER"
lic OpenVDB.txt "$S/openvdb/LICENSE"; lic Imath.txt "$S/imath/LICENSE.md"; lic NLopt.txt "$S/nlopt/COPYING"
lic Qhull.txt "$S/qhull/COPYING.txt"; lic Z3.txt "$S/z3/LICENSE.txt"; lic cereal.txt "$S/libcereal/LICENSE"
lic nanosvg.txt "$S/nanosvg/LICENSE.txt"; lic libbgcode.txt "$S/libbgcode/LICENSE"; lic heatshrink.txt "$S/heatshrink/LICENSE"
lic curl.txt "$S/curl/COPYING"; lic MbedTLS.txt "$S/mbedtls/LICENSE"; lic GLEW.txt "$S/glew/LICENSE.txt"
lic Eigen-MPL2.txt "$S/eigen3/COPYING.MPL2"; lic FreeType.txt "$S/freetype/LICENSE.TXT"; lic zlib.txt "$S/zlib/LICENSE"
lic libpng.txt "$S/libpng1.6/LICENSE"; lic libjpeg-turbo.txt "$S/libjpeg-turbo/LICENSE.md"; lic expat.txt "$S/expat/COPYING"
lic DejaVu.txt "$W/dejavu/usr/share/doc/fonts-dejavu-core/copyright"
lic Mozilla-CA.txt "$S/ca-certificates/usr/share/doc/ca-certificates/copyright"
chmod 755 "$D/Start" "$D/bin/$PS_APP_NAME"
# 4. the archive: fixed dates, owners and order
NAME=$PS_APP_ID-$PS_VERSION-qrx64-$REV
find "$D" -exec touch -h -d @1767225600 {} +
tar -C "$W" --sort=name --owner=0 --group=0 --numeric-owner --mtime=@1767225600 --format=gnu -cf - "$PS_APP_ID" | \
  xz -9 -T1 -c > "$OUT/$NAME.tar.xz"
echo "archive:   $OUT/$NAME.tar.xz"
echo "bytes:     $(wc -c < "$OUT/$NAME.tar.xz")"
echo "installed: $(du -sb "$D" | cut -f1)"
echo "sha256:    $(sha256sum "$OUT/$NAME.tar.xz" | cut -d' ' -f1)"
