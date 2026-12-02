# The toolchain for ThunderRaven, as for ThunderCat (../spidermonkey/configure-browser.sh): m68k64
# clang with the AROS 64 sysroot, rustc 1.100.0 with the m68k64-unknown-aros target. Sourced by
# configure-mail.sh and make-mail.sh. QRX_OPT moves the whole tree (default /opt/qrx-os-one).
O=${QRX_OPT:-/opt/qrx-os-one}
REPO=${QRX_REPO:-$(cd "$(dirname "$0")/../../.." && pwd)}
R=${QRX_RUSTC_SRC:-$O/rust/rustc-1.100.0-src}
SYSROOT=${QRX_AROS_DEV:-$O/aros64/build-qrx/bin/native-m68k64/AROS/Development}
CLANG=${QRX_CLANG:-$O/aros64/tc/bin/clang}
export MOZCONFIG=${MOZCONFIG:-$REPO/tools/armithlon/thunderraven/mozconfig-mail}
export MOZBUILD_STATE_PATH=$O/gecko/mozbuild-state
export CC="$CLANG --sysroot=$SYSROOT" CXX="$CLANG++ --sysroot=$SYSROOT" HOST_CC=gcc HOST_CXX=g++
export RUSTC=${QRX_RUSTC:-$R/build/host/stage1/bin/rustc} CARGO=${QRX_CARGO:-$R/build/x86_64-unknown-linux-gnu/stage0/bin/cargo}
export RUSTC_BOOTSTRAP=1 QRX_NO_TESTS=1
export RUST_TARGET_PATH=$REPO/tools/armithlon/rust RUSTFLAGS=-Zunstable-options
export PATH="$O/gecko/tools/bin:$O/aros64/build-qrx/bin/linux-x86_64/tools:$O/ec64llvm/build/bin:$PATH"
