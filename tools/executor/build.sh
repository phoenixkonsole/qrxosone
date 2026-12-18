#!/usr/bin/env bash
# Executor 2000 (classic Mac OS 68k/PPC applications without a ROM) for QRX OS One 64.
#
#   tools/executor/build.sh [all|host|boost|cross]      (default: all)
#
# 1. host:  Executor 2000 at the pinned commit, built natively (headless + SDL2 when there):
#           the build-time generators (syngen, powergenerator, map_to_c, mk*table) for the cross
#           build, and a Linux reference to compare apps with (tools/executor/exshot.py).
# 2. boost: Boost 1.88 (upstream/freecad, with tools/freecad/patches/boost1.88) for m68k64:
#           filesystem, program_options, json and the header-only libraries.
# 3. cross: Executor for m68k64-unknown-aros with patches/*.patch, the Intuition front end
#           (front-end-aros/) and the compat header (qrx/qrx_executor_compat.h).
# Result: $EX_WORK/executor/build-m68k64/executor -> System64/C/Executor (see README.md).
#
# Needs: the compilers of the branch prebuilt-toolchains in /opt/qrx-os-one (unpack.sh), cmake,
# ninja, bison, ruby, perl, host Boost (filesystem, program_options, json) and network for GitHub.
set -Eeuo pipefail
. "$(cd "$(dirname "$0")" && pwd)/env.sh"

EX_URL=${EX_URL:-https://github.com/autc04/executor.git}
EX_COMMIT=9b40476bdfb99de27f0682ca3e2393d8230136b9      # 2026-11-22
SYN68K_COMMIT=1dd14ff23f73995441c5e1037def14158bfb0487
POWERCORE_COMMIT=e3ac568aff6cae1378b06b1664746f2f3b53eebd
SRC="$EX_WORK/executor"
HOSTB="$EX_WORK/build-host"
step=${1:-all}

fetch() {
  if [ ! -d "$SRC/.git" ]; then
    git clone "$EX_URL" "$SRC"
  fi
  git -C "$SRC" checkout -q "$EX_COMMIT"
  git -C "$SRC" submodule update --init --recursive
  [ "$(git -C "$SRC/syn68k" rev-parse HEAD)" = "$SYN68K_COMMIT" ] || echo "note: syn68k is not at $SYN68K_COMMIT" >&2
  [ "$(git -C "$SRC/PowerCore" rev-parse HEAD)" = "$POWERCORE_COMMIT" ] || echo "note: PowerCore is not at $POWERCORE_COMMIT" >&2
}

patch_src() {
  if [ ! -f "$SRC/.qrx-patched" ]; then
    git -C "$SRC" apply "$EX_TOOLS/patches/executor-aros.patch"
    git -C "$SRC/syn68k" apply "$EX_TOOLS/patches/syn68k-aros.patch"
    git -C "$SRC/PowerCore" apply "$EX_TOOLS/patches/powercore-aros.patch"
    git -C "$SRC/multiversal" apply "$EX_TOOLS/patches/multiversal-qrx.patch"
    touch "$SRC/.qrx-patched"
  fi
  ln -sfn "$EX_TOOLS/front-end-aros" "$SRC/src/config/front-ends/aros"
  ln -sfn "$EX_TOOLS/src-extra/qrx_ppclibs.cpp" "$SRC/src/qrx_ppclibs.cpp"
  ln -sfn "$EX_TOOLS/src-extra/qrx_quicktime.cpp" "$SRC/src/qrx_quicktime.cpp"
  ln -sfn "$EX_TOOLS/src-extra/qrx_ppcdoor.cpp" "$SRC/src/qrx_ppcdoor.cpp"
  ln -sfn "$EX_TOOLS/../qrxppc/qrx_ppc_door.h" "$SRC/src/qrx_ppc_door.h"
  ln -sfn "$EX_TOOLS/src-extra/qrx_sprockets.cpp" "$SRC/src/qrx_sprockets.cpp"
  ln -sfn "$EX_TOOLS/src-extra/qrx_sound.cpp" "$SRC/src/sound/qrx_sound.cpp"
  ln -sfn "$EX_TOOLS/qd3d" "$SRC/src/qrx_qd3d"
}

host() {
  # the patches only add AROS branches and the host-tool switch: the native build is unchanged
  cmake -S "$SRC" -B "$HOSTB" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DFRONT_ENDS=headless;sdl2"
  ninja -C "$HOSTB" executor syngen powergenerator map_to_c mkseedtables mkultable mksspairtable
}

boost() {
  local B="$EX_WORK/boost"
  if [ ! -d "$B" ]; then
    mkdir -p "$B"
    tar -xf "$QRX_REPO/upstream/freecad/boost1.88_1.88.0.orig.tar.xz" -C "$B" --strip-components=1
    patch -d "$B" -p1 < "$QRX_REPO/tools/freecad/patches/boost1.88/qrx-aros.patch"
  fi
  toolchain
  cmake -S "$B" -B "$B/build-m68k64" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$EX_WORK/m68k64-aros.cmake" \
    -DCMAKE_INSTALL_PREFIX="$EX_STAGE" -DCMAKE_BUILD_TYPE=Release \
    -DBOOST_INCLUDE_LIBRARIES="program_options;filesystem;json" -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTING=OFF \
    -DBOOST_INSTALL_LAYOUT=system "-DCMAKE_CXX_FLAGS=-include $EX_TOOLS/qrx/qrx_executor_compat.h"
  ninja -C "$B/build-m68k64" install
  # all header-only libraries (asio, json's dependencies, ...), as tools/freecad/pkgs/boost1.88.sh does
  for inc in "$B"/libs/*/include "$B"/libs/numeric/*/include; do
    [ -d "$inc/boost" ] && cp -r --update=none "$inc/boost/." "$EX_STAGE/include/boost/"
  done
}

toolchain() {
  local CROSS="$GIMP_TOOLS/cross"
  mkdir -p "$EX_WORK"
  cat > "$EX_WORK/m68k64-aros.cmake" <<EOM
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
set(CMAKE_FIND_ROOT_PATH $EX_STAGE $QRX_SDK)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_C_FLAGS_INIT "-O2")
set(CMAKE_CXX_FLAGS_INIT "-O2")
set(BUILD_SHARED_LIBS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE OFF)
EOM
}

cross() {
  toolchain
  local F="-include $EX_TOOLS/qrx/qrx_executor_compat.h"
  cmake -S "$SRC" -B "$SRC/build-m68k64" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$EX_WORK/m68k64-aros.cmake" \
    -DCMAKE_BUILD_TYPE=Release "-DFRONT_ENDS=aros;headless" -DEXECUTOR_HOST_TOOLS="$HOSTB" \
    -DBoost_DIR="$EX_STAGE/lib/cmake/Boost-1.88.0" -DCMAKE_PREFIX_PATH="$EX_STAGE" \
    "-DCMAKE_CXX_FLAGS=$F" "-DCMAKE_C_FLAGS=$F"
  ninja -C "$SRC/build-m68k64" executor
  echo "ok: $SRC/build-m68k64/executor"
}

case $step in
  all)   fetch; patch_src; host; boost; cross;;
  host)  fetch; patch_src; host;;
  boost) boost;;
  cross) patch_src; cross;;
  *) echo "usage: $0 [all|host|boost|cross]" >&2; exit 2;;
esac
