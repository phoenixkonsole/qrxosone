#!/bin/bash
# Builds tests/cxxloc.cpp against the C++ runtime of build-runtimes-loc.sh and runs it in the
# QRX OS One 64 guest twice: with AROS paths, and linked with nixmain.o (Unix paths).
# Usage: run-cxxloc.sh <llvm build> <AROS Development dir> <runtime prefix>
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
B="$1"; SDK="$2"; P="$3"
[ -x "$B/bin/clang++" ] && [ -d "$SDK/lib" ] && [ -f "$P/lib/libc++.a" ] || {
    echo "usage: $0 <llvm build> <AROS Development> <runtime prefix>"; exit 2; }
T=$(mktemp -d)
CXX=("$B/bin/clang++" --target=m68k64-unknown-aros --sysroot="$SDK" -nostdinc++ -isystem "$P/include/c++/v1"
     -L"$P/lib" -O2 -std=c++17)
export PATH="$B/../linux-x86_64/tools:/opt/qrx-os-one/linux-x86_64/tools:$PATH"
"${CXX[@]}" "$HERE/cxxloc.cpp" -o "$T/cxxloc" -lqrxaroscompat
"${CXX[@]}" -DQRX_NIX "$HERE/cxxloc.cpp" "$SDK/lib/nixmain.o" -o "$T/cxxloc-nix" -lqrxaroscompat
echo "== AROS paths"; bash "$HERE/../../rust/tests/run-guest.sh" "$T/cxxloc" 60
echo "== nixmain.o"; bash "$HERE/../../rust/tests/run-guest.sh" "$T/cxxloc-nix" 60
rm -rf "$T"
