# Paths of the ARES AV build (ClamAV 1.5.4 for QRX OS One 64, m68k64-unknown-aros). Sourced by the
# scripts in tools/aresav. Every path can be set from outside; the defaults are the prebuilt
# toolchains of the branch prebuilt-toolchains unpacked to /opt/qrx-os-one (unpack.sh).
ARES_TOOLS="${ARES_TOOLS:-$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)}"
QRX_REPO="${QRX_REPO:-$(cd "$ARES_TOOLS/../.." && pwd)}"
QRX_OPT="${QRX_OPT:-/opt/qrx-os-one}"
QRX_LLVM="${QRX_LLVM:-$QRX_OPT/ec64-llvm-22.1.2}"              # m68k64 clang with -mhard-float, lld, libc++, libqrxaroscompat
QRX_CXXRT="${QRX_CXXRT:-$QRX_LLVM}"                            # libc++ headers and libraries
QRX_AROS64="${QRX_AROS64:-$QRX_OPT/native-m68k64}"             # AROS 64 (aros-qrx/build-linux.sh, QRX_BUILD_PTHREAD=1)
QRX_SDK="${QRX_SDK:-$QRX_AROS64/AROS/Development}"
QRX_HOSTTOOLS="${QRX_HOSTTOOLS:-$QRX_AROS64/../linux-x86_64/tools}" # collect-aros
QRX_RUST="${QRX_RUST:-$QRX_OPT/rust-1.100.0-m68k64}"           # rustc and cargo with the m68k64 backend
CLAMAV_VERSION=1.5.4
OPENSSL_VERSION=3.5.5
ARES_VERSION="${ARES_VERSION:-1.0}"
ARES_WORK="${ARES_WORK:-/opt/src/qrxaresav}"                   # unpacked sources, build trees, staging root
CLAMAV_SRC="$ARES_WORK/src/clamav-$CLAMAV_VERSION"
OPENSSL_SRC="$ARES_WORK/src/openssl-$OPENSSL_VERSION"
ARES_OUT="${ARES_OUT:-$ARES_WORK/out}"                          # the finished system folder (SYS:ARES)

# The libraries of the GIMP port (zlib, bzip2, pcre2, libxml2, json-c) are built with its own package
# scripts (tools/gimp/build.sh) into this port's staging root; its cross wrappers (tools/gimp/cross)
# are the compilers here too. The prefix /SYS/ARES (SYS:ARES) is ARES AV's folder: the default paths
# compiled into OpenSSL and libclamav point there (a prefix on a volume that does not exist made AROS
# ask for that volume); everything is linked statically, nothing else of the staging root is installed.
export GIMP_WORK="$ARES_WORK/deps" GIMP_DESTDIR="$ARES_WORK/root" GIMP_PREFIX=/SYS/ARES
ARES_STAGE="$GIMP_DESTDIR$GIMP_PREFIX"

# Code generation for the 68100EC64 (LP64, big endian, SMP):
#  -O3, no frame pointer, no stack protector (it costs every function), no semantic interposition
#  (one static program). The scanner is integer code: hashing, pattern matching (Aho-Corasick,
#  Boyer-Moore), unpackers. -mhard-float only for the few float uses (heuristics, image fuzzy hash).
#  -Wframe-larger-than: frames over 32 KB are fine with this compiler (LEA64far), kept as a warning.
ARES_OPT_CFLAGS="${ARES_OPT_CFLAGS:--O3 -fomit-frame-pointer -fno-stack-protector -fno-semantic-interposition}"
export GIMP_OPT_CFLAGS="$ARES_OPT_CFLAGS"
export QRX_FPU_FLAGS="${QRX_FPU_FLAGS--mhard-float -fno-math-errno}"
# Rust: build-std for the custom target, panics unwind (libclamav_rust catches the panics of its
# parsers on malformed files), one codegen unit, opt-level 3.
ARES_RUST_TARGET_DIR="$ARES_WORK/rust-target"                  # the target spec with this machine's paths

export ARES_TOOLS QRX_REPO QRX_OPT QRX_LLVM QRX_CXXRT QRX_AROS64 QRX_SDK QRX_HOSTTOOLS QRX_RUST CLAMAV_VERSION \
  OPENSSL_VERSION ARES_VERSION ARES_WORK CLAMAV_SRC OPENSSL_SRC ARES_OUT ARES_STAGE ARES_OPT_CFLAGS ARES_RUST_TARGET_DIR
export PATH="$QRX_REPO/tools/gimp/cross:$QRX_HOSTTOOLS:$QRX_RUST/bin:$PATH"

# collect-aros looks for the linker (ld.lld, llvm-nm, ...) in a tc/bin directory whose path is built into
# it, and that path differs between toolchain builds (/opt/qrx-os-one/aros64/tc/bin, /opt/qrx-build/work/tc/bin):
# read it from collect-aros and link it to this LLVM's bin directory
ares_link_lld() {
  local d
  d=$(strings "$QRX_HOSTTOOLS/collect-aros" 2>/dev/null | grep -oE '^/[^ ]*/tc/bin' | head -1)
  [ -n "$d" ] || d=/opt/qrx-os-one/aros64/tc/bin
  # a real directory there (an AROS build's own toolchain) stays; only a missing one or a link is set
  if [ ! -e "$d" ] || { [ -L "$d" ] && [ "$(readlink -f "$d")" != "$(readlink -f "$QRX_LLVM/bin")" ]; }; then
    mkdir -p "$(dirname "$d")" && rm -f "$d" && ln -sfn "$QRX_LLVM/bin" "$d"
  fi
}
