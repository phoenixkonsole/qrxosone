# Paths of the PawCast build (OBS Studio 32.2.2 for QRX OS One 64, m68k64-unknown-aros). Sourced by
# build.sh, package-appstore.sh and pkgs/*.sh. Every path can be set from outside.
#
# Nothing is duplicated: the compiler wrappers, POSIX additions and base libraries are the GIMP
# port's (tools/gimp), Qt 6.8.3, nlohmann/json and the GL door library are the FreeCAD port's
# (tools/freecad), FFmpeg 7.1.1 is the archive and AROS patch of the VLC port (tools/vlc). This file
# only points them at PawCast's own staging root.
OBS_TOOLS="${OBS_TOOLS:-$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)}"
QRX_REPO="${QRX_REPO:-$(cd "$OBS_TOOLS/../.." && pwd)}"
QRX_OPT="${QRX_OPT:-/opt/qrx-os-one}"
# the layout of the prebuilt-toolchains branch (unpack.sh /opt/qrx-os-one): FPU-capable m68k64 LLVM
# with the C++ runtime, AROS 64 with pthreads, FPU save and CAS atomics
[ -d "$QRX_OPT/ec64-llvm-22.1.2" ] && : "${QRX_LLVM:=$QRX_OPT/ec64-llvm-22.1.2}" "${QRX_CXXRT:=$QRX_OPT/ec64-llvm-22.1.2}"
[ -d "$QRX_OPT/native-m68k64" ] && : "${QRX_AROS64:=$QRX_OPT/native-m68k64}" "${QRX_HOSTTOOLS:=$QRX_OPT/linux-x86_64/tools}"
export QRX_LLVM QRX_CXXRT QRX_AROS64 QRX_HOSTTOOLS

# The app's name and App Store id, in one place (README: "Name und Marke")
OBS_APP_ID="${OBS_APP_ID:-pawcast}"
OBS_APP_NAME="${OBS_APP_NAME:-PawCast}"
OBS_APP_VERSION="${OBS_APP_VERSION:-1.0}"
OBS_VERSION=32.2.2
OBS_WORK="${OBS_WORK:-$QRX_OPT/obs-work}"          # unpacked sources, build trees, host tools
OBS_DESTDIR="${OBS_DESTDIR:-$QRX_OPT/obs-root}"    # staging root: $OBS_DESTDIR$OBS_PREFIX
OBS_PREFIX="${OBS_PREFIX:-/APPS/$OBS_APP_ID}"       # APPS:pawcast on the target

# Performance: -O3, the 68100EC64's FPU (-mhard-float through the GIMP wrapper), no frame pointer, no
# stack protector, no semantic interposition, no errno from libm, contracted multiply-add.
OBS_OPT_CFLAGS="${OBS_OPT_CFLAGS:--O3 -fomit-frame-pointer -fno-stack-protector -fno-semantic-interposition -fno-math-errno -ffp-contract=fast}"
# The m68k64 backend of prebuilt-toolchains (LLVM 22.1.2, 2026-11-29) lets MachineLICM hoist DIVS.Q/DIVU.Q
# out of the block that guards them (no hasSideEffects): Qt's qGeomCalc divided by a count of 0 when
# OBS's main window was laid out. Fixed in tools/armithlon/ec64-llvm (10ccb6b); until
# the toolchain is rebuilt with it, every library of PawCast is compiled without MachineLICM.
OBS_OPT_CFLAGS="$OBS_OPT_CFLAGS ${OBS_LICM_WORKAROUND--mllvm -disable-machine-licm}"

# The FreeCAD port's environment does the rest (GIMP wrappers, staging root, qrx/include)
export FC_WORK="$OBS_WORK" FC_DESTDIR="$OBS_DESTDIR" FC_PREFIX="$OBS_PREFIX" FC_APP_ID="$OBS_APP_ID" \
       FC_APP_NAME="$OBS_APP_NAME" FC_OPT_CFLAGS="$OBS_OPT_CFLAGS"
. "$QRX_REPO/tools/freecad/env.sh"
OBS_STAGE="$FC_STAGE"
OBS_HOST="$FC_HOST"
export OBS_TOOLS OBS_APP_ID OBS_APP_NAME OBS_APP_VERSION OBS_VERSION OBS_WORK OBS_DESTDIR OBS_PREFIX OBS_STAGE OBS_HOST OBS_OPT_CFLAGS
