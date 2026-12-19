# Environment of the PawHub port (GitHub Desktop 3.7.1 for QRX OS One 64), sourced by the scripts.
# QRX_OPT:     the prebuilt toolchains unpacked by prebuilt-toolchains/unpack.sh (default /opt/qrx-os-one;
#              PawHub 1.0 Rev 2 is built with prebuilt-toolchains 5684e57)
# PAWHUB_WORK: work directory: unpacked sources, build trees, the package (default /opt/src/pawhub)
# The product name lives in one place: PAWHUB_NAME (and branding/product.json for the UI).
QRX_OPT=${QRX_OPT:-/opt/qrx-os-one}
PAWHUB_WORK=${PAWHUB_WORK:-/opt/src/pawhub}
PAWHUB_HERE=$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)
PAWHUB_REPO=$(cd "$PAWHUB_HERE/../.." && pwd)
PAWHUB_NAME=PawHub
PAWHUB_ID=pawhub
PAWHUB_VERSION=1.0
DESKTOP_VERSION=3.7.1
LIBGIT2_VERSION=1.9.7
MBEDTLS_VERSION=3.6.8
NODE_VERSION=24.22.2            # .nvmrc of GitHub Desktop 3.7.1 (build host only)
QRX_LLVM=${QRX_LLVM:-$QRX_OPT/ec64-llvm-22.1.2}
QRX_SDK=${QRX_SDK:-$QRX_OPT/native-m68k64/AROS/Development}
# Code generation for the 68100EC64 (m68k64, big endian, LP64, hardware FPU):
# -O3, no frame pointer, no stack protector (each costs every call on the emulated core),
# no semantic interposition (one static program), frames below 32 KB (16-bit frame displacements,
# as in the Code - OSS and VLC ports).
QRX_CFLAGS=${QRX_CFLAGS:-"-O3 -fomit-frame-pointer -fno-stack-protector -fno-semantic-interposition -mhard-float -fno-math-errno -Wframe-larger-than=32000"}
export QRX_OPT QRX_LLVM QRX_SDK QRX_CFLAGS PAWHUB_WORK PAWHUB_HERE PAWHUB_REPO

# the prebuilt LLVM's archive stores its links relative to the wrong directory, and collect-aros
# has /opt/qrx-os-one/aros64/tc/bin built in as the linker path (as in tools/code-oss/env.sh)
qrx_fix_llvm() {
    (cd "$QRX_LLVM/bin" && for l in clang clang++ clang-cpp; do ln -sf clang-22 $l; done && ln -sf lld ld.lld &&
        ln -sf llvm-ar llvm-ranlib && ln -sf llvm-readobj llvm-readelf && ln -sf llvm-objcopy llvm-strip)
    # the linker path built into collect-aros: /opt/qrx-os-one/aros64/tc/bin (toolchains up to
    # f5fa148) or /opt/qrx-build/work/tc/bin (from 5684e57 on)
    for d in /opt/qrx-os-one/aros64/tc /opt/qrx-build/work/tc; do
        if [ ! -e "$d/bin/ld.lld" ]; then mkdir -p "$d" && ln -sfn "$QRX_LLVM/bin" "$d/bin"; fi
    done
    export PATH="$QRX_OPT/linux-x86_64/tools:$PATH"
}
