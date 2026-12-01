#!/usr/bin/env bash
# The C++ runtime for LibreOffice on QRX OS One 64: the libc++ with localization of the GIMP port
# (tools/armithlon/ec64-llvm/build-runtimes-loc.sh), plus std::random_device (Boost.UUID needs it).
# random_device uses arc4random_buf from libqrxaroscompat (the host's entropy through the board),
# runtimes/libcxx-22.1.2-aros-random.patch. The CMake build of build-runtimes-loc.sh is reused,
# only LIBCXX_ENABLE_RANDOM_DEVICE is switched on in it.
#   build-cxxrt.sh <llvm-project-22.1.2 source with llvm-22.1.2-core.patch>
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
SRC=${1:?usage: build-cxxrt.sh <llvm-project source>}
R="$(cd "$LO_TOOLS/../armithlon/ec64-llvm" && pwd)"      # this repository's toolchain scripts
W="$QRX_OPT/cxxrt-loc-build"
SDK="${QRX_SDK:-$QRX_OPT/native-m68k64/AROS/Development}"   # the AROS 64 SDK the program runs on
"$R/build-runtimes-loc.sh" "$QRX_OPT/ec64-llvm-22.1.2" "$SRC" "$SDK" "$W" "$QRX_CXXRT"
P="$LO_TOOLS/runtimes/libcxx-22.1.2-aros-random.patch"
patch -d "$SRC" -p1 -R -s -f --dry-run < "$P" >/dev/null 2>&1 || patch -d "$SRC" -p1 -s < "$P"
cmake -DLIBCXX_ENABLE_RANDOM_DEVICE=ON "$W" >/dev/null
ninja -C "$W"
ninja -C "$W" install >/dev/null
echo "libc++ with localization and random_device: $QRX_CXXRT"
