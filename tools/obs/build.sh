#!/usr/bin/env bash
# Builds PawCast (OBS Studio 32.2.2 with its Qt GUI) for QRX OS One 64 (m68k64-unknown-aros), in the
# order of PACKAGES, into $OBS_DESTDIR$OBS_PREFIX (/APPS/pawcast, APPS:pawcast on the target).
#
# Where a package comes from:
#   obs      tools/obs/sources.list, archives in upstream/obs-studio, pkgs/<pkg>.sh and patches/<pkg>/ here
#   vlc      FFmpeg 7.1.1: the KittyPlay port's archive (upstream/vlc) and AROS patch (tools/vlc/patches),
#            configured here for recording and streaming (pkgs/ffmpeg.sh)
#   freecad, gimp   built by tools/freecad/build.sh unchanged (Qt 6.8.3, nlohmann/json, the GL door
#            library; zlib, libpng, FreeType, ...), into PawCast's staging root
# Our own code is tools/obs/qrx/<name> for qrx-<name>. A stamp file skips packages that are done;
# build.sh -f PKG... rebuilds those.
#   build.sh [-f] [PKG...]
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
BASE1=(qrx-hostfp qrx-posix qrx-iconv qrx-intl)
BASE2=(zlib bzip2 xz-utils libpng1.6 freetype expat)       # before FreeType exists: no QRX_EXTRA_LIBS
BASE3=(qrx-qgl nlohmann-json3 host-qt6 qt6-base qt6-svg)
OWN=(ffmpeg simde uthash jansson x264 speexdsp mbedtls curl qrx-qgl3 obs-studio)
PACKAGES=("${BASE1[@]}" "${BASE2[@]}" "${BASE3[@]}" "${OWN[@]}")
force=0; [ "${1:-}" = -f ] && { force=1; shift; }
[ $# -gt 0 ] && PACKAGES=("$@")
mkdir -p "$OBS_WORK/src" "$OBS_WORK/build" "$OBS_WORK/stamps" "$OBS_STAGE/lib/pkgconfig"

origin() {   # origin PKG -> obs | vlc | freecad | gimp | own | ""
  case $1 in ffmpeg) echo vlc; return;; qrx-*) [ -f "$OBS_TOOLS/pkgs/$1.sh" ] && { echo own; return; };; esac
  if awk -v p="$1" '$1==p{f=1} END{exit !f}' "$OBS_TOOLS/sources.list"; then echo obs
  elif awk -v p="$1" '$1==p{f=1} END{exit !f}' "$QRX_REPO/tools/freecad/sources.list"; then echo freecad
  elif [ -f "$QRX_REPO/tools/freecad/pkgs/$1.sh" ] || [ -f "$QRX_REPO/tools/gimp/pkgs/$1.sh" ]; then echo freecad
  fi
}

# the cross files that tools/freecad/build.sh writes (CMake toolchain, meson cross file); our
# packages use them too
CROSS="$GIMP_TOOLS/cross"; CMAKE_TC="$OBS_WORK/m68k64-aros.cmake"; MESON_CROSS="$OBS_WORK/m68k64-aros.meson"
CROSS_PKG_CONFIG="$CROSS/m68k64-aros-pkg-config"
[ -f "$CMAKE_TC" ] || "$QRX_REPO/tools/freecad/build.sh" qrx-hostfp
cmake_build() {
  rm -rf "$B"; cmake -S "${CMAKE_SRC:-$S}" -B "$B" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$CMAKE_TC" \
     -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX="$OBS_PREFIX" -DCMAKE_INSTALL_LIBDIR=lib \
     -DPKG_CONFIG_EXECUTABLE="$CROSS_PKG_CONFIG" "$@"
  ninja -C "$B"; DESTDIR="$OBS_DESTDIR" ninja -C "$B" install
}
auto_build() {
  rm -rf "$B"; mkdir -p "$B"
  (cd "$B" && CC="$CROSS/m68k64-aros-cc" CXX="$CROSS/m68k64-aros-c++" AR="$CROSS/m68k64-aros-ar" \
     RANLIB="$CROSS/m68k64-aros-ranlib" CFLAGS="$OBS_OPT_CFLAGS" CXXFLAGS="$OBS_OPT_CFLAGS" \
     "$S/configure" --host=m68k-unknown-aros --build=x86_64-pc-linux-gnu --prefix="$OBS_PREFIX" \
       --disable-shared --enable-static "$@" && make -j"$(nproc)" && make install DESTDIR="$OBS_DESTDIR")
}
export CROSS CMAKE_TC MESON_CROSS CROSS_PKG_CONFIG
export -f cmake_build auto_build

unpack() {   # unpack ARCHIVE DIR: one top directory is stripped
  rm -rf "$2"; mkdir -p "$2"
  local top; top=$(tar -tf "$1" | sed 's|^\./||' | cut -d/ -f1 | sort -u | grep -v '^$')
  if [ "$(echo "$top" | wc -l)" = 1 ]; then tar -xf "$1" -C "$2" --strip-components=1; else tar -xf "$1" -C "$2"; fi
}

for pkg in "${PACKAGES[@]}"; do
  st="$OBS_WORK/stamps/$pkg"
  if [ $force = 0 ] && [ -f "$st" ]; then continue; fi
  o=$(origin "$pkg")
  case $o in
    freecad)
      # the FreeCAD/GIMP port's own step, unchanged, with its stamp in the same work tree
      [ $force = 1 ] && fl=-f || fl=
      extra=$QRX_EXTRA_LIBS; for b in "${BASE2[@]}"; do [ "$pkg" = "$b" ] && extra=" "; done
      QRX_EXTRA_LIBS="$extra" "$QRX_REPO/tools/freecad/build.sh" $fl "$pkg"
      continue;;
    obs) file=$(awk -v p="$pkg" '$1==p{print $3}' "$OBS_TOOLS/sources.list")
         S="$OBS_WORK/src/$pkg"; unpack "$QRX_REPO/upstream/obs-studio/$file" "$S";;
    vlc) file=$(awk '/ffmpeg_.*orig.tar.xz$/{print $2}' "$QRX_REPO/upstream/vlc/SHA256SUMS")
         (cd "$QRX_REPO/upstream/vlc" && grep "  $file\$" SHA256SUMS | sha256sum -c --quiet)
         S="$OBS_WORK/src/$pkg"; unpack "$QRX_REPO/upstream/vlc/$file" "$S"
         for p in "$QRX_REPO"/tools/vlc/patches/ffmpeg-*.patch; do echo "patch $(basename "$p") (KittyPlay)"; patch -d "$S" -p1 -s < "$p"; done;;
    own) S="$OBS_TOOLS/qrx/${pkg#qrx-}";;
    *) echo "unknown package $pkg"; exit 1;;
  esac
  if [ -d "$OBS_TOOLS/patches/$pkg" ] && [ "$o" != own ]; then
    for p in "$OBS_TOOLS/patches/$pkg"/*.patch; do [ -f "$p" ] && { echo "patch $(basename "$p")"; patch -d "$S" -p1 -s < "$p"; }; done
  fi
  B="$OBS_WORK/build/$pkg"
  echo "=== $pkg ($o, obs/pkgs/$pkg.sh)"
  set +e; ( set -e; . "$OBS_TOOLS/pkgs/$pkg.sh" ) > "$OBS_WORK/build/$pkg.log" 2>&1; rc=$?; set -e
  [ $rc = 0 ] || { echo "FAILED: $pkg, see $OBS_WORK/build/$pkg.log"; tail -30 "$OBS_WORK/build/$pkg.log"; exit 1; }
  touch "$st"
done
echo "done: ${PACKAGES[*]}"
