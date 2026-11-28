# Environment for the VLC port (sourced by the build scripts).
# QRX_OPT:  the prebuilt toolchains unpacked by prebuilt-toolchains/unpack.sh (default /opt/qrx-os-one)
# VLC_WORK: work directory for sources, build trees and the staging sysroot (default /opt/src/qrxvlc)
QRX_OPT=${QRX_OPT:-/opt/qrx-os-one}
VLC_WORK=${VLC_WORK:-/opt/src/qrxvlc}
LLVM=$QRX_OPT/ec64-llvm-22.1.2/bin
SDK=$QRX_OPT/native-m68k64/AROS/Development
TC=$VLC_WORK/tc/bin
PREFIX=$VLC_WORK/sysroot
VLC_HERE=$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)
VLC_REPO=$(cd "$VLC_HERE/../.." && pwd)
VLC_VERSION=3.0.24
FFMPEG_VERSION=7.1.1
# Performance flags for the 68100EC64: no FPU (soft float), LP64, big endian.
#  -O3 and inlining, no frame pointers, no stack protector, no semantic interposition,
#  -ffast-math lets clang drop errno and NaN handling around the soft-float calls.
# -Wframe-larger-than=32000 as an error: the m68k64 backend addresses the stack frame with 16-bit
#  displacements, a frame above 32 KB is silently miscompiled (offsets wrap to negative);
#  such functions are patched (patches/), the error keeps new ones from slipping through.
QRX_CFLAGS="-O3 -fomit-frame-pointer -fno-stack-protector -fno-semantic-interposition -Wframe-larger-than=32000 -Werror=frame-larger-than"
QRX_FASTMATH="-ffast-math -fno-math-errno"
# no --gc-sections: collect-aros links relocatable ELF and its check for undefined symbols
# no longer sees them with it (configure then finds every function)
QRX_LDFLAGS=""
export PATH="$TC:$QRX_OPT/linux-x86_64/tools:$PATH"

# Cross-compiler wrappers m68k64-aros-* (clang with target and the AROS 64 SDK as sysroot), and the
# fixed-up links of the prebuilt LLVM (its archive stores links relative to the wrong directory),
# and the linker path collect-aros has built in (/opt/qrx-os-one/aros64/tc/bin).
qrx_mk_toolchain() {
    mkdir -p "$TC"
    (cd "$LLVM" && for l in clang clang++ clang-cpp; do ln -sf clang-22 $l; done && ln -sf lld ld.lld &&
        ln -sf llvm-ar llvm-ranlib && ln -sf llvm-readobj llvm-readelf && ln -sf llvm-objcopy llvm-strip)
    if [ ! -e /opt/qrx-os-one/aros64/tc/bin/ld.lld ]; then
        mkdir -p /opt/qrx-os-one/aros64/tc && ln -sfn "$LLVM" /opt/qrx-os-one/aros64/tc/bin
    fi
    for c in clang clang++; do
        printf '#!/bin/sh\nexec %s/%s --target=m68k64-unknown-aros --sysroot=%s -isystem %s/include -Wno-unused-command-line-argument "$@"\n' \
            "$LLVM" "$c" "$SDK" "$PREFIX" > "$TC/m68k64-aros-$c"
        chmod +x "$TC/m68k64-aros-$c"
    done
    ln -sf m68k64-aros-clang "$TC/m68k64-aros-gcc"; ln -sf m68k64-aros-clang++ "$TC/m68k64-aros-g++"
    for t in ar ranlib nm strip objdump readelf objcopy; do ln -sf "$LLVM/llvm-$t" "$TC/m68k64-aros-$t"; done
    printf '#!/bin/sh\nexport PKG_CONFIG_LIBDIR=%s/lib/pkgconfig PKG_CONFIG_SYSROOT_DIR=\nexec pkg-config --static "$@"\n' \
        "$PREFIX" > "$TC/m68k64-aros-pkg-config"
    chmod +x "$TC/m68k64-aros-pkg-config"
    # POSIX header overrides for the SDK (see sdk-overrides.py), in the staging sysroot
    python3 -I "$VLC_HERE/sdk-overrides.py" "$SDK/include" "$PREFIX/include" >/dev/null
}
