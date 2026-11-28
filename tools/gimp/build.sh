#!/usr/bin/env bash
# Builds GIMP and everything it needs for QRX OS One 64 (m68k64-unknown-aros), in the order of
# PACKAGES. Each package: the archive from upstream/gimp (fetch.sh), unpacked to $GIMP_WORK/src,
# our patches from patches/<pkg>/ in name order, then the steps of pkgs/<pkg>.sh, installed to
# $GIMP_DESTDIR$GIMP_PREFIX. A stamp file skips packages that are done; build.sh -f PKG rebuilds one.
#   build.sh [-f] [PKG...]
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
PACKAGES=(zlib bzip2 xz-utils libpng1.6 libjpeg-turbo tiff lcms2 libwebp expat freetype pcre2 libffi qrx-iconv qrx-intl qrx-posix qrx-hostfp
          glib2.0 libxml2 json-c fribidi harfbuzz fontconfig pixman cairo pango1.0 gdk-pixbuf libepoxy
          at-spi2-core libcroco librsvg json-glib babl gegl libmypaint mypaint-brushes exiv2 gexiv2
          fonts-dejavu gtk+3.0 libarchive qrx-appstream-lite gimp)
force=0; [ "${1:-}" = -f ] && { force=1; shift; }
[ $# -gt 0 ] && PACKAGES=("$@")
mkdir -p "$GIMP_WORK/src" "$GIMP_WORK/build" "$GIMP_WORK/stamps" "$GIMP_STAGE/lib/pkgconfig"

# cross files with this machine's paths
MESON_CROSS="$GIMP_WORK/m68k64-aros.meson"
cat > "$MESON_CROSS" <<EOM
[binaries]
c = '$GIMP_TOOLS/cross/m68k64-aros-cc'
cpp = '$GIMP_TOOLS/cross/m68k64-aros-c++'
ar = '$GIMP_TOOLS/cross/m68k64-aros-ar'
ranlib = '$GIMP_TOOLS/cross/m68k64-aros-ranlib'
strip = '$GIMP_TOOLS/cross/m68k64-aros-strip'
nm = '$GIMP_TOOLS/cross/m68k64-aros-nm'
objcopy = '$GIMP_TOOLS/cross/m68k64-aros-objcopy'
pkg-config = '$GIMP_TOOLS/cross/m68k64-aros-pkg-config'
pkgconfig = '$GIMP_TOOLS/cross/m68k64-aros-pkg-config'

[host_machine]
system = 'aros'
cpu_family = 'm68k64'
cpu = 'm68100ec64'
endian = 'big'

[properties]
needs_exe_wrapper = true
$(cat "$GIMP_TOOLS/cross/meson-properties.ini")

[built-in options]
default_library = 'static'
c_args = ['$GIMP_OPT_CFLAGS']
cpp_args = ['$GIMP_OPT_CFLAGS']
EOM
CMAKE_TC="$GIMP_WORK/m68k64-aros.cmake"
cat > "$CMAKE_TC" <<EOM
list(APPEND CMAKE_MODULE_PATH $GIMP_TOOLS/cross/cmake)
set(CMAKE_SYSTEM_NAME AROS)
set(CMAKE_SYSTEM_PROCESSOR m68k64)
set(CMAKE_C_COMPILER $GIMP_TOOLS/cross/m68k64-aros-cc)
set(CMAKE_CXX_COMPILER $GIMP_TOOLS/cross/m68k64-aros-c++)
set(CMAKE_AR $GIMP_TOOLS/cross/m68k64-aros-ar)
set(CMAKE_RANLIB $GIMP_TOOLS/cross/m68k64-aros-ranlib)
set(CMAKE_FIND_ROOT_PATH $GIMP_STAGE $QRX_SDK)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_C_FLAGS_INIT "$GIMP_OPT_CFLAGS")
set(CMAKE_CXX_FLAGS_INIT "$GIMP_OPT_CFLAGS")
set(BUILD_SHARED_LIBS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE OFF)
EOM
export MESON_CROSS CMAKE_TC
# (no PKG_CONFIG in the environment: meson would use it for the build machine's tools too)
CROSS_PKG_CONFIG="$GIMP_TOOLS/cross/m68k64-aros-pkg-config"

# helpers for pkgs/*.sh
meson_build() {   # meson_build [options...]
  rm -rf "$B"; meson setup "$B" "$S" --cross-file "$MESON_CROSS" --prefix="$GIMP_PREFIX" \
     --libdir=lib --buildtype=plain --wrap-mode=nodownload -Db_staticpic=true -Ddefault_library=static "$@"
  ninja -C "$B"; DESTDIR="$GIMP_DESTDIR" ninja -C "$B" install
}
cmake_build() {   # cmake_build [options...]
  rm -rf "$B"; cmake -S "${CMAKE_SRC:-$S}" -B "$B" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$CMAKE_TC" \
     -DCMAKE_BUILD_TYPE=None -DCMAKE_INSTALL_PREFIX="$GIMP_PREFIX" -DCMAKE_INSTALL_LIBDIR=lib \
     -DPKG_CONFIG_EXECUTABLE="$CROSS_PKG_CONFIG" "$@"
  ninja -C "$B"; DESTDIR="$GIMP_DESTDIR" ninja -C "$B" install
}
auto_build() {    # auto_build [configure options...]
  rm -rf "$B"; mkdir -p "$B"
  (cd "$B" && CC="$GIMP_TOOLS/cross/m68k64-aros-cc" CXX="$GIMP_TOOLS/cross/m68k64-aros-c++" \
     AR="$GIMP_TOOLS/cross/m68k64-aros-ar" RANLIB="$GIMP_TOOLS/cross/m68k64-aros-ranlib" \
     CFLAGS="$GIMP_OPT_CFLAGS" CXXFLAGS="$GIMP_OPT_CFLAGS" \
     "$S/configure" --host=m68k-unknown-aros --build=x86_64-pc-linux-gnu --prefix="$GIMP_PREFIX" \
       --disable-shared --enable-static "$@" && make -j"$(nproc)" && make install DESTDIR="$GIMP_DESTDIR")
}
fix_pc() {        # pkg-config files: no -lpthread/-ldl/-lrt duplicates needed; keep as is (wrapper filters)
  :
}

for pkg in "${PACKAGES[@]}"; do
  st="$GIMP_WORK/stamps/$pkg"
  if [ $force = 0 ] && [ -f "$st" ]; then continue; fi
  file=$(awk -v p="$pkg" '$1==p{print $3}' "$GIMP_TOOLS/sources.list")
  B="$GIMP_WORK/build/$pkg"
  if [ -z "$file" ]; then   # our own code in qrx/<name without qrx->
    S="$GIMP_TOOLS/qrx/${pkg#qrx-}"; [ -d "$S" ] || { echo "no source for $pkg"; exit 1; }
  else
    S="$GIMP_WORK/src/$pkg"; rm -rf "$S"; mkdir -p "$S"
    case $file in
      *.deb) (cd "$S" && ar x "$QRX_REPO/upstream/gimp/$file" && tar -xf data.tar.*);;   # a binary package (fonts)
      *) tar -xf "$QRX_REPO/upstream/gimp/$file" -C "$S" --strip-components=1;;
    esac
  fi
  if [ -d "$GIMP_TOOLS/patches/$pkg" ]; then
    for p in "$GIMP_TOOLS/patches/$pkg"/*.patch; do [ -f "$p" ] && { echo "patch $(basename "$p")"; patch -d "$S" -p1 -s < "$p"; }; done
  fi
  echo "=== $pkg"
  set +e; ( set -e; . "$GIMP_TOOLS/pkgs/$pkg.sh" ) > "$GIMP_WORK/build/$pkg.log" 2>&1; rc=$?; set -e
  [ $rc = 0 ] || { echo "FAILED: $pkg, see $GIMP_WORK/build/$pkg.log"; tail -30 "$GIMP_WORK/build/$pkg.log"; exit 1; }
  touch "$st"
done
echo "done: ${PACKAGES[*]}"
