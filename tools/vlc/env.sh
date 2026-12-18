# Environment for the VLC port (sourced by the build scripts).
# QRX_OPT:  the prebuilt toolchains unpacked by prebuilt-toolchains/unpack.sh (default /opt/qrx-os-one)
# VLC_WORK: work directory for sources, build trees and the staging sysroot (default /opt/src/qrxvlc)
QRX_OPT=${QRX_OPT:-/opt/qrx-os-one}
VLC_WORK=${VLC_WORK:-/opt/src/qrxvlc}
# QRX_LLVM_BIN: the m68k64 clang's bin directory; QRX_AROS64: the AROS 64 tree (native-m68k64);
# QRX_AROS64_TOOLS: its host tools (collect-aros). Defaults: the prebuilt toolchains.
LLVM=${QRX_LLVM_BIN:-$QRX_OPT/ec64-llvm-22.1.2/bin}
AROS64=${QRX_AROS64:-$QRX_OPT/native-m68k64}
SDK=$AROS64/AROS/Development
AROS64_TOOLS=${QRX_AROS64_TOOLS:-$AROS64/../linux-x86_64/tools}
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
# QRX_FPU=1: the 68100EC64's FPU (-mhard-float, m68k64 clang from 031f334 on; AROS 64 must save the FPU
# with each task, 4507ebe). Without it float and double are soft float.
if [ "${QRX_FPU:-0}" = 1 ]; then QRX_CFLAGS="$QRX_CFLAGS -mhard-float"; fi
# no --gc-sections: collect-aros links relocatable ELF and its check for undefined symbols
# no longer sees them with it (configure then finds every function)
QRX_LDFLAGS=""
export PATH="$TC:$AROS64_TOOLS:$PATH"

# Cross-compiler wrappers m68k64-aros-* (clang with target and the AROS 64 SDK as sysroot), and the
# fixed-up links of the prebuilt LLVM (its archive stores links relative to the wrong directory),
# and the linker path collect-aros has built in.
qrx_mk_toolchain() {
    mkdir -p "$TC"
    if [ -e "$LLVM/clang-22" ] && [ ! -e "$LLVM/clang" ]; then   # the prebuilt archive's broken links
        (cd "$LLVM" && for l in clang clang++ clang-cpp; do ln -sf clang-22 $l; done && ln -sf lld ld.lld &&
            ln -sf llvm-ar llvm-ranlib && ln -sf llvm-readobj llvm-readelf && ln -sf llvm-objcopy llvm-strip)
    fi
    # the directory differs between builds of collect-aros (/opt/qrx-os-one/aros64/tc/bin,
    # /opt/qrx-build/work/tc/bin, ...): read it from the binary itself
    local ca ldir
    ca=$(PATH="$AROS64_TOOLS:$PATH" command -v collect-aros || true)
    ldir=$( [ -n "$ca" ] && grep -ao '/[^[:space:][:cntrl:]]*/tc/bin//*ld\.lld' "$ca" | head -1 | sed 's,//*ld\.lld$,,')
    ldir=${ldir:-/opt/qrx-os-one/aros64/tc/bin}
    if [ ! -e "$ldir/ld.lld" ]; then
        mkdir -p "$(dirname "$ldir")" && ln -sfn "$LLVM" "$ldir"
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
