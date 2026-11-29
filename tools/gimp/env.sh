# Paths of the GIMP build for QRX OS One 64 (m68k64-unknown-aros). Sourced by build.sh and the
# wrappers in cross/. Every path can be set from outside.
GIMP_TOOLS="${GIMP_TOOLS:-$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)}"
QRX_REPO="${QRX_REPO:-$(cd "$GIMP_TOOLS/../.." && pwd)}"
QRX_OPT="${QRX_OPT:-/opt/qrx-os-one}"                        # prebuilt-toolchains unpacked here
QRX_LLVM="${QRX_LLVM:-$QRX_OPT/ec64llvm-fpu/build}"          # m68k64 clang with -mhard-float (ec64-llvm/build.sh), lld
QRX_CXXRT="${QRX_CXXRT:-$QRX_OPT/cxxrt-loc}"                  # libc++ with localization (build-cxxrt.sh)
QRX_AROS64="${QRX_AROS64:-$QRX_OPT/aros64-work/build-qrx/bin/native-m68k64}"  # AROS 64 build (aros-qrx/build-linux.sh)
QRX_SDK="${QRX_SDK:-$QRX_AROS64/AROS/Development}"            # its SDK (sysroot)
QRX_HOSTTOOLS="${QRX_HOSTTOOLS:-$QRX_AROS64/../linux-x86_64/tools}" # collect-aros
GIMP_WORK="${GIMP_WORK:-$QRX_OPT/gimp-work}"                  # unpacked sources and build dirs
GIMP_DESTDIR="${GIMP_DESTDIR:-$QRX_OPT/gimp-root}"            # staging root: $GIMP_DESTDIR$GIMP_PREFIX
GIMP_PREFIX="${GIMP_PREFIX:-/APPS/gimp}"                      # the prefix on QRX OS One 64 (APPS:gimp)
GIMP_STAGE="$GIMP_DESTDIR$GIMP_PREFIX"
GIMP_OPT_CFLAGS="${GIMP_OPT_CFLAGS:--O2}"
QRX_FPU_FLAGS="${QRX_FPU_FLAGS--mhard-float -fno-math-errno}"   # the EC64 FPU (cross/m68k64-aros-cc), sqrt inline; empty: soft float
export QRX_FPU_FLAGS QRX_AROS64 GIMP_TOOLS QRX_REPO QRX_OPT QRX_LLVM QRX_CXXRT QRX_SDK QRX_HOSTTOOLS GIMP_WORK GIMP_DESTDIR GIMP_PREFIX GIMP_STAGE GIMP_OPT_CFLAGS
export PATH="$GIMP_TOOLS/cross:$QRX_HOSTTOOLS:$PATH"
