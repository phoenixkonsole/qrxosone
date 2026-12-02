# Paths of the Executor 2000 build for QRX OS One 64 (m68k64-unknown-aros). Sourced by build.sh.
# Reuses the GIMP port's cross wrappers (tools/gimp/cross) and the compilers of the branch
# prebuilt-toolchains unpacked in QRX_OPT (unpack.sh /opt/qrx-os-one).
EX_TOOLS="${EX_TOOLS:-$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)}"
QRX_REPO="${QRX_REPO:-$(cd "$EX_TOOLS/../.." && pwd)}"
QRX_OPT="${QRX_OPT:-/opt/qrx-os-one}"
export QRX_LLVM="${QRX_LLVM:-$QRX_OPT/ec64-llvm-22.1.2}"
export QRX_CXXRT="${QRX_CXXRT:-$QRX_OPT/ec64-llvm-22.1.2}"
export QRX_AROS64="${QRX_AROS64:-$QRX_OPT/native-m68k64}"
export QRX_SDK="${QRX_SDK:-$QRX_AROS64/AROS/Development}"
export QRX_HOSTTOOLS="${QRX_HOSTTOOLS:-$QRX_OPT/linux-x86_64/tools}"
export EX_WORK="${EX_WORK:-$QRX_OPT/executor-work}"          # sources, build dirs
export EX_STAGE="${EX_STAGE:-$EX_WORK/stage}"                  # cross-built libraries (Boost)
export GIMP_STAGE="$EX_STAGE"
export GIMP_OPT_CFLAGS="${EX_OPT_CFLAGS:--O2}"
. "$QRX_REPO/tools/gimp/env.sh"
