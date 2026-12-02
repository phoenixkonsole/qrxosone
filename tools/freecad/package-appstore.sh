#!/usr/bin/env bash
# Packs the built FreeCAD for the QRX App Store (QRX OS One 64):
#   package-appstore.sh OUTDIR [REVISION]
# writes OUTDIR/<id>-1.1.3-qrx64-<rev>.tar.xz holding <id>/ (installed as APPS:<id>; id and name in env.sh):
#   bin/FreeCAD                   the program, every module and Python linked in (stripped);
#   bin/z88r                      the FEM solver Z88;
#                                 FreeCAD -c is the console mode, so FreeCADCmd is left out
#   Mod/, Ext/, share/, data/     FreeCAD's Python files, resources, materials, templates
#   Ext/PySide6, shiboken6, pivy, numpy  their Python half (their C modules are in bin/FreeCAD)
#   lib/python313.zip             the standard library, bytecode compiled on the build machine
#   lib/fonts                     DejaVu (Qt's fonts, from the GIMP port's fonts-dejavu-core)
#   Start, NOTICE, LICENSES/
# Reproducible: the same build gives the same bytes. Prints size, installed size and SHA-256 for
# tools/armithlon/appstore/add-to-catalog.sh.
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
OUT=$(mkdir -p "${1:?usage: package-appstore.sh OUTDIR [REVISION]}" && cd "$1" && pwd); REV=${2:-1}
W="$FC_WORK/pkg"; rm -rf "$W"; mkdir -p "$W"
D="$W/$FC_APP_ID"
mkdir -p "$D/bin" "$D/lib/fonts" "$D/LICENSES"
# 1. the tree: everything the programs read at run time, nothing for building against
rsync -a --exclude include --exclude '*.a' --exclude '*.la' --exclude '*.o' --exclude pkgconfig --exclude cmake \
      --exclude 'bin' --exclude 'libexec' --exclude 'mkspecs' --exclude 'modules' --exclude 'metatypes' \
      --exclude 'share/man' --exclude 'share/doc' --exclude 'share/aclocal' --exclude 'share/pycxx' \
      --exclude 'share/eigen3' --exclude 'doc' --exclude 'sbom' --exclude '*.so' \
      --exclude 'lib/python3.13' --exclude '*.prl' --exclude 'objects-*' --exclude 'lib/libpng' --exclude plugins --exclude 'share/PySide6' \
      "$FC_STAGE/" "$D/"
SP="$FC_STAGE/lib/python3.13/site-packages"
for p in PySide6 shiboken6 pivy numpy packaging; do
  [ -d "$SP/$p" ] && rsync -a --exclude '*.a' --exclude '*.pyi' --exclude 'py.typed' --exclude '__pycache__' --exclude 'tests' \
        --exclude '*.c' --exclude '*.h' --exclude '*.pxd' --exclude '*.pyx' "$SP/$p" "$D/Ext/"
done
"$QRX_LLVM/bin/llvm-strip" --strip-debug -o "$D/bin/FreeCAD" "$FC_STAGE/bin/FreeCAD"
# the FEM solver Z88 (pkgs/z88.sh), started by FEM through subprocess (_qrxproc)
[ -f "$FC_STAGE/bin/z88r" ] && "$QRX_LLVM/bin/llvm-strip" --strip-debug -o "$D/bin/z88r" "$FC_STAGE/bin/z88r"
# 2. fonts for Qt (QT_QPA_FONTDIR in Start): DejaVu from the GIMP port's archive
mkdir -p "$W/dejavu" && (cd "$W/dejavu" && ar x "$QRX_REPO/upstream/gimp/fonts-dejavu-core_2.37-9_all.deb" && tar -xf data.tar.*)
cp "$W"/dejavu/usr/share/fonts/truetype/dejavu/*.ttf "$D/lib/fonts/"
# 3. start script, notice, licences
fill() { sed -e "s|@APP_ID@|$FC_APP_ID|g" -e "s|@APP_NAME@|$FC_APP_NAME|g" "$1" > "$2"; }
fill "$FC_TOOLS/appstore/Start" "$D/Start"; fill "$FC_TOOLS/appstore/NOTICE" "$D/NOTICE"
# the name, window title, splash screen and icons (FreeCAD reads bin/branding.xml at start)
fill "$FC_TOOLS/appstore/branding/branding.xml" "$D/bin/branding.xml"
mkdir -p "$D/share/$FC_APP_ID"
cp "$FC_TOOLS"/appstore/branding/{splash,icon,logo-small}.png "$D/share/$FC_APP_ID/"
S="$FC_WORK/src"
lic() { [ -f "$2" ] && cp "$2" "$D/LICENSES/$1"; }
lic FreeCAD.txt "$S/freecad/LICENSE"
lic OpenCASCADE.txt "$S/opencascade/LICENSE_LGPL_21.txt"; lic OpenCASCADE-exception.txt "$S/opencascade/OCCT_LGPL_EXCEPTION.txt"
lic Qt-LGPL-3.0.txt "$S/qt6-base/LICENSES/LGPL-3.0-only.txt"; lic Qt-GPL-3.0.txt "$S/qt6-base/LICENSES/GPL-3.0-only.txt"
lic Coin3D.txt "$S/coin3/COPYING"; lic Python.txt "$S/python3.13/LICENSE"; lic PyCXX.txt "$S/pycxx/COPYRIGHT"
lic Boost.txt "$S/boost1.88/LICENSE_1_0.txt"; lic Xerces-C.txt "$S/xerces-c/LICENSE"; lic Xerces-C-NOTICE.txt "$S/xerces-c/NOTICE"
lic Eigen-MPL2.txt "$S/eigen3/COPYING.MPL2"; lic fmt.txt "$S/fmtlib/LICENSE"; lic yaml-cpp.txt "$S/yaml-cpp/LICENSE"
lic FreeType.txt "$S/freetype/LICENSE.TXT"; lic zlib.txt "$S/zlib/LICENSE"; lic libpng.txt "$S/libpng1.6/LICENSE"
lic libjpeg-turbo.txt "$S/libjpeg-turbo/LICENSE.md"; lic expat.txt "$S/expat/COPYING"; lic bzip2.txt "$S/bzip2/LICENSE"
lic zipios++.txt "$S/zipios++/COPYING"; lic libE57Format.txt "$S/libe57format/LICENSE.md"; lic Microsoft-GSL.txt "$S/ms-gsl/LICENSE"
lic PySide6-LGPL-3.0.txt "$S/pyside6/LICENSES/LGPL-3.0-only.txt"; lic Shiboken6-GPL-3.0.txt "$S/pyside6/LICENSES/GPL-3.0-only.txt"
lic VTK.txt "$S/vtk9/Copyright.txt"; lic Netgen-LGPL-2.1.txt "$S/netgen/LICENSE"; lic HDF5.txt "$S/hdf5/COPYING"
lic med-fichier-LGPL-3.0.txt "$S/med-fichier/COPYING.LESSER"; lic Z88OS-GPL-2.0.txt "$S/z88/LICENSE"
lic lz4.txt "$S/lz4/LICENSE"; lic utf8cpp.txt "$S/utfcpp/LICENSE"; lic pybind11.txt "$S/pybind11/LICENSE"
lic pivy.txt "$S/pivy/LICENSE"; lic NumPy.txt "$S/numpy/LICENSE.txt"; lic NumPy-bundled.txt "$S/numpy/LICENSES_bundled.txt"
lic packaging-Apache-2.0.txt "$S/python-packaging/LICENSE.APACHE"; lic packaging-BSD.txt "$S/python-packaging/LICENSE.BSD"
lic DejaVu.txt "$W/dejavu/usr/share/doc/fonts-dejavu-core/copyright"
chmod 755 "$D/Start" "$D"/bin/FreeCAD "$D"/bin/z88r 2>/dev/null || chmod 755 "$D/Start" "$D/bin/FreeCAD"
# 4. the archive: fixed dates, owners and order
NAME=$FC_APP_ID-$FC_VERSION-qrx64-$REV
find "$D" -exec touch -h -d @1767225600 {} +
tar -C "$W" --sort=name --owner=0 --group=0 --numeric-owner --mtime=@1767225600 --format=gnu -cf - "$FC_APP_ID" | \
  xz -9 -T1 -c > "$OUT/$NAME.tar.xz"
echo "archive:   $OUT/$NAME.tar.xz"
echo "bytes:     $(wc -c < "$OUT/$NAME.tar.xz")"
echo "installed: $(du -sb "$D" | cut -f1)"
echo "sha256:    $(sha256sum "$OUT/$NAME.tar.xz" | cut -d' ' -f1)"
