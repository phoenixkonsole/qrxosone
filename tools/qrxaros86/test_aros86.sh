#!/bin/sh
# Host test of QRXAROS86: build it, run the AROS i386, x86_64 and AArch64 test programs, compare.
#   ./test_aros86.sh [work dir]
# The test programs are rebuilt with clang/ld.lld when available, else tests/bin is used.
set -eu
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
X86="$HERE/../../qrx-os-one/qrx-amiga68k-live-v0.20.3.7.4.6.6.22.5.11-amiga-launcher-jit-selftest/x86-runtime-22.5.12"
W=${1:-$(mktemp -d)}
mkdir -p "$W"
fail=0
ok() { echo "ok   $1"; }
bad() { echo "FAIL $1" >&2; fail=$((fail + 1)); }
[ -f "$W/libqmath.a" ] || bash "$X86/qmath/build-qmath.sh" "${CC:-cc}" ar "$W" -O2 >/dev/null
${CC:-cc} -O2 -std=gnu11 -w -I"$HERE" -I"$X86/core" "$HERE"/qrx_aros86.c "$HERE"/qrx_aros86_exec.c "$HERE"/qrx_aros86_dos.c \
    "$HERE"/qrx_aros86_crt.c "$HERE"/qrx_aros86_gui.c "$HERE"/qrx_aros86_dev.c "$HERE"/qrx_aros86_net.c "$HERE"/qrx_aros86_mui.c "$HERE"/qrx_aros86_task.c "$HERE"/qrx_aros86_iff.c "$HERE"/qrx_aros86_rexx.c "$HERE"/qrx_aros86_z.c "$HERE"/qrx-aros86.c "$HERE"/qrxa64core.c "$HERE"/qrxarmcore.c "$X86/core/qrx86core.c" "$X86/core/qrx64core.c" "$W/libqmath.a" -lz -lm -o "$W/QRXAROS86"
P="$HERE/tests/bin"
if command -v "${CLANG:-clang}" >/dev/null 2>&1 && command -v "${LLD:-ld.lld}" >/dev/null 2>&1 &&
   "$HERE/tests/build.sh" "$W/t" >/dev/null 2>&1; then P="$W/t"; fi
for a in i386 x86_64 aarch64; do
    out=$("$W/QRXAROS86" "$P/hello.$a" NAME=world COUNT=7 VERBOSE 2>&1 || true)
    case $out in
    *"Hello from AROS x86 code"*"args: NAME=world COUNT=7 VERBOSE=yes"*"hello: 0 failure(s)"*) ok "hello ($a: exec, dos, RawDoFmt, files, ReadArgs)" ;;
    *) bad "hello $a: $out" ;;
    esac
    out=$("$W/QRXAROS86" "$P/hello.$a" COUNT=3 2>&1 || true)
    case $out in *"args: error 116"*) ok "ReadArgs /A missing ($a)" ;; *) bad "ReadArgs /A $a: $out" ;; esac
    out=$("$W/QRXAROS86" "$P/iff.$a" 2>&1 || true)
    case $out in *"iff: 0 failure(s)"*) ok "iffparse: clipboard and file ($a)" ;; *) bad "iff $a: $out" ;; esac
done
out=$("$W/QRXAROS86" "$HERE/qrx_aros86.c" 2>&1 || true)
case $out in *"not an ELF program"*) ok "non-ELF refused" ;; *) bad "non-ELF: $out" ;; esac
echo "$fail failure(s)"
exit $((fail != 0))
