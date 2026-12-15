# Environment for the Code - OSS port (sourced by the build scripts).
# QRX_OPT:   the prebuilt toolchains unpacked by prebuilt-toolchains/unpack.sh (default /opt/qrx-os-one)
# CODE_WORK: work directory for the source tree, node, the web build and the package (default /opt/src/qrxcode)
QRX_OPT=${QRX_OPT:-/opt/qrx-os-one}
CODE_WORK=${CODE_WORK:-/opt/src/qrxcode}
LLVM=$QRX_OPT/ec64-llvm-22.1.2/bin
SDK=$QRX_OPT/native-m68k64/AROS/Development
CODE_HERE=$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)
CODE_REPO=$(cd "$CODE_HERE/../.." && pwd)
CODE_VERSION=1.148.0
NODE_VERSION=24.22.1            # .nvmrc of Code - OSS 1.148.0
# The 68100EC64 (m68k64, big endian, LP64), with the hardware FPU of the current board.
# -O3, no frame pointer, no stack protector (it costs every function call on the emulated core),
# and frames below 32 KB: the m68k64 backend addresses the frame with 16-bit displacements.
QRX_CFLAGS="-O3 -fomit-frame-pointer -fno-stack-protector -fno-semantic-interposition -mhard-float -Wframe-larger-than=32000 -Werror=frame-larger-than"
# sockets go to libqrxaroscompat (the board's host door), not to bsdsocket.library
QRX_DEFS="-DBSDSOCKET_NOLIBDEFINES -D__BSDSOCKET_NOLIBBASE__"

# the prebuilt LLVM's archive stores its links relative to the wrong directory, and collect-aros
# has a fixed linker path built in (as in tools/vlc/env.sh)
qrx_fix_llvm() {
    (cd "$LLVM" && for l in clang clang++ clang-cpp; do ln -sf clang-22 $l; done && ln -sf lld ld.lld &&
        ln -sf llvm-ar llvm-ranlib && ln -sf llvm-readobj llvm-readelf && ln -sf llvm-objcopy llvm-strip)
    # the linker directory collect-aros has built in differs between AROS 64 builds
    # (/opt/qrx-os-one/aros64/tc/bin, /opt/qrx-build/work/tc/bin): read it from the program
    local d
    for d in $(strings "$QRX_OPT/linux-x86_64/tools/collect-aros" | grep -oE '^/[^ ]*/tc/bin' | sort -u); do
        if [ ! -e "$d/ld.lld" ]; then
            mkdir -p "$(dirname "$d")" && ln -sfn "$LLVM" "$d"
        fi
    done
    export PATH="$QRX_OPT/linux-x86_64/tools:$PATH"
}
QRX_CC="$LLVM/clang --target=m68k64-unknown-aros --sysroot=$SDK"
