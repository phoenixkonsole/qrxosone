#!/bin/bash
# Quesa (QuickDraw 3D, BSD-3) as a static library with an offscreen OpenGL context, phase 1 of
# QuickDraw 3D for classic Mac programs under Executor 2000 on QRX OS One 64.
#   build.sh [step...]     steps: src linux m68k64 test-linux test-m68k64 (default: src linux m68k64 test-linux)
# QD3D_WORK (default /opt/qrx-os-one/qd3d-work): the patched Quesa tree, build-linux/, build-m68k64/, out/
# QUESA_SRC (default /home/user/quesa-src, else a clone of QUESA_URL): a Quesa checkout that has
# QUESA_COMMIT; it is cloned into $QD3D_WORK/quesa, checked out at QUESA_COMMIT and patched there,
# the checkout itself is not touched.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
QRX_REPO=${QRX_REPO:-$(cd "$HERE/../.." && pwd)}
QD3D_WORK=${QD3D_WORK:-/opt/qrx-os-one/qd3d-work}
QUESA_SRC=${QUESA_SRC:-/home/user/quesa-src}
QUESA_URL=${QUESA_URL:-https://github.com/jwwalker/Quesa.git}
QUESA_COMMIT=${QUESA_COMMIT:-a7dccbffb150a7590b5dea035f256d07c3c201de}
Q=$QD3D_WORK/quesa

src() {
  mkdir -p "$QD3D_WORK"
  if [ ! -d "$Q/.git" ]; then
    if [ -d "$QUESA_SRC/.git" ]; then git clone -q "$QUESA_SRC" "$Q"; else git clone -q "$QUESA_URL" "$Q"; fi
  fi
  git -C "$Q" fetch -q origin 2>/dev/null || true
  git -C "$Q" checkout -q -f "$QUESA_COMMIT"
  git -C "$Q" clean -q -fdx
  for p in "$HERE"/patches/*.patch; do git -C "$Q" apply "$p"; echo "applied $(basename "$p")"; done
}

linux() {
  cmake -S "$HERE" -B "$QD3D_WORK/build-linux" -G Ninja -DCMAKE_BUILD_TYPE=Release -DQUESA_DIR="$Q"
  ninja -C "$QD3D_WORK/build-linux"
  echo "ok: $QD3D_WORK/build-linux/libquesa.a, qd3d_test"
}

m68k64() {
  # the compilers and cross wrappers of the Executor port (tools/executor/env.sh -> tools/gimp/cross)
  . "$QRX_REPO/tools/executor/env.sh"
  local CROSS="$QRX_REPO/tools/gimp/cross" TC="$QD3D_WORK/m68k64-aros.cmake"
  cat > "$TC" <<EOM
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
set(CMAKE_FIND_ROOT_PATH $QRX_SDK)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(CMAKE_C_FLAGS_INIT "-O2")
set(CMAKE_CXX_FLAGS_INIT "-O2")
set(BUILD_SHARED_LIBS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE OFF)
EOM
  cmake -S "$HERE" -B "$QD3D_WORK/build-m68k64" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$TC" \
    -DCMAKE_BUILD_TYPE=Release -DQUESA_DIR="$Q" -DQGL_DIR="$QRX_REPO/tools/qrxgl68k/guest"
  ninja -C "$QD3D_WORK/build-m68k64"
  echo "ok: $QD3D_WORK/build-m68k64/libquesa.a, libqrxgl3.a, qd3d_test (AROS ELF)"
}

test_linux() {
  mkdir -p "$QD3D_WORK/out"
  "$QD3D_WORK/build-linux/qd3d_test" "$QD3D_WORK/out/linux.ppm"
}

test_m68k64() {
  mkdir -p "$QD3D_WORK/out"
  "$HERE/test/run-guest.sh" "$QD3D_WORK/build-m68k64/qd3d_test" "$QD3D_WORK/out/m68k64.ppm"
}

[ $# -eq 0 ] && set -- src linux m68k64 test-linux
for s in "$@"; do
  case $s in
    src) src;; linux) linux;; m68k64) m68k64;;
    test-linux) test_linux;; test-m68k64) test_m68k64;;
    *) echo "unknown step $s" >&2; exit 2;;
  esac
done
