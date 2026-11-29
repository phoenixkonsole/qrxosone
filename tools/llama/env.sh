# Paths of the llama.cpp build for QRX OS One 64 (m68k64-unknown-aros), sourced by the scripts in
# tools/llama and the wrappers in cross/. Every path can be set from outside. The defaults are those of
# the GIMP port (tools/gimp/env.sh), so one prepared machine serves both.
LLAMA_TOOLS="${LLAMA_TOOLS:-$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)}"
QRX_REPO="${QRX_REPO:-$(cd "$LLAMA_TOOLS/../.." && pwd)}"
QRX_OPT="${QRX_OPT:-/opt/qrx-os-one}"                        # prebuilt-toolchains unpacked here
QRX_LLVM="${QRX_LLVM:-$QRX_OPT/ec64llvm-fpu/build}"          # m68k64 clang with -mhard-float (ec64-llvm/build.sh), lld
QRX_CXXRT="${QRX_CXXRT:-$QRX_OPT/cxxrt-loc}"                  # libc++ with localization (ec64-llvm/build-runtimes-loc.sh)
QRX_AROS64="${QRX_AROS64:-$QRX_OPT/aros64-work/build-qrx/bin/native-m68k64}"  # AROS 64 (aros-qrx/build-linux.sh)
QRX_SDK="${QRX_SDK:-$QRX_AROS64/AROS/Development}"            # its SDK, the sysroot
QRX_HOSTTOOLS="${QRX_HOSTTOOLS:-$QRX_AROS64/../linux-x86_64/tools}" # collect-aros
LLAMA_VERSION=b12843
LLAMA_WORK="${LLAMA_WORK:-$QRX_OPT/llama-work}"               # unpacked source, build tree
LLAMA_SRC="$LLAMA_WORK/src/llama.cpp-$LLAMA_VERSION"
LLAMA_BUILD="$LLAMA_WORK/build"
LLAMA_OUT="${LLAMA_OUT:-$LLAMA_WORK/out}"                     # the finished programs (SYS:Aura layout)
# Code generation for the 68100EC64:
#  -mhard-float: float and double in the long mode FPU; -fno-math-errno: sqrtf inline (fdsqrt)
#  -O3, no frame pointer, no stack protector, no semantic interposition (one static program)
#  -ffp-contract=off: there is no fused multiply-add, contraction would only call fma()
#  -Wframe-larger-than=32000 as an error: frames above 32 KB are miscompiled by the m68k64 backend
#   (16-bit stack displacements, see tools/vlc/README.md), such a function must not slip through
QRX_FPU_FLAGS="${QRX_FPU_FLAGS--mhard-float -fno-math-errno}"
LLAMA_OPT_CFLAGS="${LLAMA_OPT_CFLAGS:--O3 -fomit-frame-pointer -fno-stack-protector -fno-semantic-interposition -ffp-contract=off -Wframe-larger-than=32000 -Werror=frame-larger-than}"
export LLAMA_TOOLS QRX_REPO QRX_OPT QRX_LLVM QRX_CXXRT QRX_AROS64 QRX_SDK QRX_HOSTTOOLS LLAMA_VERSION LLAMA_WORK \
  LLAMA_SRC LLAMA_BUILD LLAMA_OUT QRX_FPU_FLAGS LLAMA_OPT_CFLAGS
export PATH="$LLAMA_TOOLS/cross:$QRX_HOSTTOOLS:$PATH"
