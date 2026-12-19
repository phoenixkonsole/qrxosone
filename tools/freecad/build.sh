#!/usr/bin/env bash
# Builds FreeCAD 1.1.3 with its GUI and everything it needs for QRX OS One 64 (m68k64-unknown-aros),
# in the order of PACKAGES, into $FC_DESTDIR$FC_PREFIX (/APPS/freecad, APPS:freecad on the target).
#
# A package is either FreeCAD's (tools/freecad/sources.list, archives in upstream/freecad) or one the
# GIMP port already has (tools/gimp/sources.list, upstream/gimp): those are built from GIMP's
# archive, patches and pkgs/<pkg>.sh, unchanged. Our own code is tools/freecad/qrx/<name> or
# tools/gimp/qrx/<name> for qrx-<name>. Steps: unpack, our patches/<pkg>/*.patch in name order,
# pkgs/<pkg>.sh; a stamp file skips packages that are done; build.sh -f PKG... rebuilds those.
#   build.sh [-f] [PKG...]
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
PACKAGES=(qrx-hostfp qrx-posix qrx-iconv qrx-intl zlib bzip2 xz-utils libpng1.6 freetype expat
          qrx-qgl python3.13 pycxx boost1.88 eigen3 fmtlib yaml-cpp xerces-c opencascade coin3
          host-qt6 host-shiboken6 qt6-base qt6-svg qt6-tools ms-gsl libe57format zipios++ libkdtree++ nlohmann-json3 pyside6 pybind11 lz4 utfcpp vtk9 netgen z88 hdf5 med-fichier pivy numpy python-packaging ondselsolver freecad)
force=0; [ "${1:-}" = -f ] && { force=1; shift; }
[ $# -gt 0 ] && PACKAGES=("$@")
mkdir -p "$FC_WORK/src" "$FC_WORK/build" "$FC_WORK/stamps" "$FC_STAGE/lib/pkgconfig" "$FC_HOST"

CROSS="$GIMP_TOOLS/cross"
CMAKE_TC="$FC_WORK/m68k64-aros.cmake"
cat > "$CMAKE_TC" <<EOM
list(APPEND CMAKE_MODULE_PATH $CROSS/cmake)
set(CMAKE_SYSTEM_NAME AROS)
set(CMAKE_SYSTEM_PROCESSOR m68k64)
set(CMAKE_C_COMPILER $CROSS/m68k64-aros-cc)
set(CMAKE_CXX_COMPILER $CROSS/m68k64-aros-c++)
set(CMAKE_AR $CROSS/m68k64-aros-ar)
set(CMAKE_RANLIB $CROSS/m68k64-aros-ranlib)
set(CMAKE_NM $CROSS/m68k64-aros-nm)
set(CMAKE_STRIP $CROSS/m68k64-aros-strip)
set(CMAKE_OBJCOPY $CROSS/m68k64-aros-objcopy)
set(CMAKE_FIND_ROOT_PATH $FC_STAGE $QRX_SDK)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_C_FLAGS_INIT "$FC_OPT_CFLAGS")
set(CMAKE_CXX_FLAGS_INIT "$FC_OPT_CFLAGS")
set(BUILD_SHARED_LIBS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE OFF)
set(CMAKE_CROSSCOMPILING_EMULATOR "")
EOM
MESON_CROSS="$FC_WORK/m68k64-aros.meson"
cat > "$MESON_CROSS" <<EOM
[binaries]
c = '$CROSS/m68k64-aros-cc'
cpp = '$CROSS/m68k64-aros-c++'
ar = '$CROSS/m68k64-aros-ar'
ranlib = '$CROSS/m68k64-aros-ranlib'
strip = '$CROSS/m68k64-aros-strip'
nm = '$CROSS/m68k64-aros-nm'
objcopy = '$CROSS/m68k64-aros-objcopy'
pkg-config = '$CROSS/m68k64-aros-pkg-config'
pkgconfig = '$CROSS/m68k64-aros-pkg-config'

[host_machine]
system = 'aros'
cpu_family = 'm68k64'
cpu = 'm68100ec64'
endian = 'big'

[properties]
needs_exe_wrapper = true
$(cat "$CROSS/meson-properties.ini")

[built-in options]
default_library = 'static'
c_args = ['$(echo $FC_OPT_CFLAGS | sed "s/ /', '/g")']
cpp_args = ['$(echo $FC_OPT_CFLAGS | sed "s/ /', '/g")']
EOM
export MESON_CROSS CMAKE_TC
CROSS_PKG_CONFIG="$CROSS/m68k64-aros-pkg-config"

# helpers for pkgs/*.sh (as in tools/gimp/build.sh)
meson_build() {
  rm -rf "$B"; meson setup "$B" "$S" --cross-file "$MESON_CROSS" --prefix="$FC_PREFIX" \
     --libdir=lib --buildtype=plain --wrap-mode=nodownload -Db_staticpic=true -Ddefault_library=static "$@"
  ninja -C "$B"; DESTDIR="$FC_DESTDIR" ninja -C "$B" install
}
cmake_build() {
  rm -rf "$B"; cmake -S "${CMAKE_SRC:-$S}" -B "$B" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$CMAKE_TC" \
     -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX="$FC_PREFIX" -DCMAKE_INSTALL_LIBDIR=lib \
     -DPKG_CONFIG_EXECUTABLE="$CROSS_PKG_CONFIG" "$@"
  ninja -C "$B"; DESTDIR="$FC_DESTDIR" ninja -C "$B" install
}
auto_build() {
  rm -rf "$B"; mkdir -p "$B"
  (cd "$B" && CC="$CROSS/m68k64-aros-cc" CXX="$CROSS/m68k64-aros-c++" AR="$CROSS/m68k64-aros-ar" \
     RANLIB="$CROSS/m68k64-aros-ranlib" CFLAGS="$FC_OPT_CFLAGS" CXXFLAGS="$FC_OPT_CFLAGS" \
     "$S/configure" --host=m68k-unknown-aros --build=x86_64-pc-linux-gnu --prefix="$FC_PREFIX" \
       --disable-shared --enable-static "$@" && make -j"$(nproc)" && make install DESTDIR="$FC_DESTDIR")
}
export -f meson_build cmake_build auto_build

# where a package comes from: FreeCAD's list, else GIMP's
origin() {   # origin PKG -> "freecad" | "gimp" | ""
  if awk -v p="$1" '$1==p{f=1} END{exit !f}' "$FC_TOOLS/sources.list"; then echo freecad
  elif awk -v p="$1" '$1==p{f=1} END{exit !f}' "$GIMP_TOOLS/sources.list"; then echo gimp; fi
}

for pkg in "${PACKAGES[@]}"; do
  st="$FC_WORK/stamps/$pkg"
  if [ $force = 0 ] && [ -f "$st" ]; then continue; fi
  B="$FC_WORK/build/$pkg"
  o=$(origin "$pkg")
  case $o in
    freecad) TOOLS=$FC_TOOLS; ARCH="$QRX_REPO/upstream/freecad";;
    gimp)    TOOLS=$GIMP_TOOLS; ARCH="$QRX_REPO/upstream/gimp";;
    *)       TOOLS=$FC_TOOLS; [ -f "$FC_TOOLS/pkgs/$pkg.sh" ] || TOOLS=$GIMP_TOOLS; ARCH=;;
  esac
  if [ -n "$o" ]; then
    file=$(awk -v p="$pkg" '$1==p{print $3}' "$TOOLS/sources.list")
    S="$FC_WORK/src/$pkg"; rm -rf "$S"; mkdir -p "$S"
    case $file in
      *.deb) (cd "$S" && ar x "$ARCH/$file" && tar -xf data.tar.*);;
      *) # one top directory (most archives) or the tree itself (FreeCAD's)
         top=$(tar -tf "$ARCH/$file" | sed 's|^\./||' | cut -d/ -f1 | sort -u | grep -v '^$')
         if [ "$(echo "$top" | wc -l)" = 1 ]; then tar -xf "$ARCH/$file" -C "$S" --strip-components=1
         else tar -xf "$ARCH/$file" -C "$S"; fi;;
    esac
  else
    # our own code (qrx-<name>), or a step without sources (host-*)
    S="$TOOLS/qrx/${pkg#qrx-}"; [ -d "$S" ] || S="$FC_TOOLS/qrx/${pkg#qrx-}"
  fi
  if [ -n "$o" ] && [ -d "$TOOLS/patches/$pkg" ]; then
    for p in "$TOOLS/patches/$pkg"/*.patch; do [ -f "$p" ] && { echo "patch $(basename "$p")"; patch -d "$S" -p1 -s < "$p"; }; done
  fi
  echo "=== $pkg ($o${o:+, }$(basename "$TOOLS")/pkgs/$pkg.sh)"
  set +e; ( set -e; . "$TOOLS/pkgs/$pkg.sh" ) > "$FC_WORK/build/$pkg.log" 2>&1; rc=$?; set -e
  [ $rc = 0 ] || { echo "FAILED: $pkg, see $FC_WORK/build/$pkg.log"; tail -30 "$FC_WORK/build/$pkg.log"; exit 1; }
  touch "$st"
done
echo "done: ${PACKAGES[*]}"
