#!/usr/bin/env bash
# Builds PrusaSlicer 2.9.7 as PawSlic3 with its GUI for QRX OS One 64 (m68k64-unknown-aros), in the
# order of PACKAGES, into $PS_DESTDIR$PS_PREFIX (/APPS/pawslic3, APPS:pawslic3 on the target).
#
# Nothing of the PawCAD or GIMP ports is done twice: the packages of BASE are built by
# tools/freecad/build.sh (with their archives, patches and pkgs/<pkg>.sh, unchanged) into our own
# staging root. A package of our sources.list uses upstream/pawslic3, patches/<pkg>/*.patch and
# pkgs/<pkg>.sh; a package without sources.list entry here but with pkgs/<pkg>.sh (boost1.88,
# nlohmann-json3) takes the PawCAD archive and our build step. A stamp skips what is done.
#   build.sh [-f] [PKG...]
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
# 1st stage: libraries without the extra link libraries (they are not built yet)
BASE0=(qrx-hostfp qrx-posix qrx-iconv qrx-intl zlib bzip2 xz-utils libpng1.6 libjpeg-turbo freetype expat)
BASE=(qrx-qgl eigen3 host-qt6 qt6-base qt6-svg opencascade)
PACKAGES=(qrx-wscanf boost1.88 nlohmann-json3 onetbb mbedtls curl gmp mpfr4 cgal libcereal nlopt qhull glew heatshrink
          libbgcode nanosvg imath openvdb z3 wxwidgets3.3 ca-certificates slic3r-prusa)
force=0; [ "${1:-}" = -f ] && { force=1; shift; }
if [ $# -gt 0 ]; then PACKAGES=("$@"); else
  QRX_EXTRA_LIBS=" " "$FC_TOOLS/build.sh" "${BASE0[@]}"
  "$FC_TOOLS/build.sh" "${BASE[@]}"
fi
CROSS="$GIMP_TOOLS/cross"; CROSS_PKG_CONFIG="$CROSS/m68k64-aros-pkg-config"
CMAKE_TC="$PS_WORK/m68k64-aros.cmake"; MESON_CROSS="$PS_WORK/m68k64-aros.meson"   # written by tools/freecad/build.sh
[ -f "$CMAKE_TC" ] || "$FC_TOOLS/build.sh" qrx-hostfp
export CMAKE_TC MESON_CROSS
cmake_build() {
  rm -rf "$B"; cmake -S "${CMAKE_SRC:-$S}" -B "$B" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$CMAKE_TC" \
     -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX="$PS_PREFIX" -DCMAKE_INSTALL_LIBDIR=lib \
     -DPKG_CONFIG_EXECUTABLE="$CROSS_PKG_CONFIG" -DCMAKE_POLICY_VERSION_MINIMUM=3.5 "$@"
  ninja -C "$B"; DESTDIR="$PS_DESTDIR" ninja -C "$B" install
}
auto_build() {
  rm -rf "$B"; mkdir -p "$B"
  (cd "$B" && CC="$CROSS/m68k64-aros-cc" CXX="$CROSS/m68k64-aros-c++" AR="$CROSS/m68k64-aros-ar" \
     RANLIB="$CROSS/m68k64-aros-ranlib" CFLAGS="$FC_OPT_CFLAGS" CXXFLAGS="$FC_OPT_CFLAGS" \
     "$S/configure" --host=m68k-unknown-aros --build=x86_64-pc-linux-gnu --prefix="$PS_PREFIX" \
       --disable-shared --enable-static "$@" && make -j"$(nproc)" && make install DESTDIR="$PS_DESTDIR")
}
export -f cmake_build auto_build
mkdir -p "$PS_WORK/src" "$PS_WORK/build" "$PS_WORK/stamps"

unpack() {   # unpack ARCHIVE DIR: one top directory is stripped
  local a=$1 d=$2 top; rm -rf "$d"; mkdir -p "$d"
  top=$(tar -tf "$a" | sed 's|^\./||' | cut -d/ -f1 | sort -u | grep -v '^$')
  if [ "$(echo "$top" | wc -l)" = 1 ]; then tar -xf "$a" -C "$d" --strip-components=1; else tar -xf "$a" -C "$d"; fi
}
for pkg in "${PACKAGES[@]}"; do
  st="$PS_WORK/stamps/$pkg"
  if [ $force = 0 ] && [ -f "$st" ]; then continue; fi
  B="$PS_WORK/build/$pkg"; S="$PS_WORK/src/$pkg"
  if file=$(awk -v p="$pkg" '$1==p{print $3; f=1} END{exit !f}' "$PS_TOOLS/sources.list"); then
    dir=$(awk -v p="$pkg" '$1==p{print ($2=="repo") ? $4 : "pawslic3"}' "$PS_TOOLS/sources.list")
    case $file in
      *.deb) rm -rf "$S"; mkdir -p "$S"; (cd "$S" && ar x "$QRX_REPO/upstream/$dir/$file" && tar -xf data.tar.*);;
      *) unpack "$QRX_REPO/upstream/$dir/$file" "$S";;
    esac; from=$dir
  elif file=$(awk -v p="$pkg" '$1==p{print $3; f=1} END{exit !f}' "$FC_TOOLS/sources.list"); then
    unpack "$QRX_REPO/upstream/freecad/$file" "$S"; from=freecad
    # PawCAD's patch for this package, if there is one, then ours
    if [ -d "$FC_TOOLS/patches/$pkg" ]; then for p in "$FC_TOOLS/patches/$pkg"/*.patch; do [ -f "$p" ] && patch -d "$S" -p1 -s < "$p"; done; fi
  else S="$PS_TOOLS/qrx/${pkg#qrx-}"; from=own; fi
  if [ "$from" != own ] && [ -d "$PS_TOOLS/patches/$pkg" ]; then
    for p in "$PS_TOOLS/patches/$pkg"/*.patch; do [ -f "$p" ] && { echo "patch $(basename "$p")"; patch -d "$S" -p1 -s < "$p"; }; done
  fi
  echo "=== $pkg ($from, pawslic3/pkgs/$pkg.sh)"
  set +e; ( set -e; . "$PS_TOOLS/pkgs/$pkg.sh" ) > "$PS_WORK/build/$pkg.log" 2>&1; rc=$?; set -e
  [ $rc = 0 ] || { echo "FAILED: $pkg, see $PS_WORK/build/$pkg.log"; tail -30 "$PS_WORK/build/$pkg.log"; exit 1; }
  touch "$st"; qrx_ps_libs
done
echo "done: ${PACKAGES[*]}"
