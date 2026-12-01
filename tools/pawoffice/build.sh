#!/usr/bin/env bash
# Builds LibreOffice for QRX OS One 64 in the configured tree (configure.sh).
#   build.sh [make arguments]
# 1. make: the Linux build tools (cross-toolset), then everything for m68k64-unknown-aros as static
#    archives, linked into one program, soffice_bin (instdir/program/soffice.bin).
# 2. the RTTI table for the UNO bridge from those archives (mkrttitable.sh), and soffice_bin
#    linked again with it.
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
cd "$LO_SRC"
export PATH="$GIMP_TOOLS/cross:$QRX_OPT/linux-x86_64/tools:$PATH"
T="$LO_WORK/qrxlortti.o"
# what AROS's C library lacks (stack protector), and libraries the static libtiff/glib of the
# prefix need but their users do not name (liblzma, libintl, iconv)
C="$LO_WORK/libqrxlocompat.a"
m68k64-aros-cc -O2 -c "$LO_TOOLS/compat/qrxlocompat.c" -o "$LO_WORK/qrxlocompat.o"
rm -f "$C"; m68k64-aros-ar rcs "$C" "$LO_WORK/qrxlocompat.o"
EXTRA="$C -L$LO_STAGE/lib -llzma -lintl -liconv -lunwind"   # libqrxaroscompat's backtrace() needs libunwind
# One AROS segment per section: without these the program has 449,066 sections (COMDAT groups and
# one exception table per function) for LoadSeg to allocate and relocate; with them 19.
EXTRA="-Wl,--force-group-allocation -Wl,-T,$LO_TOOLS/merge-except.ld $EXTRA"
# the RTTI table only for the final link (below): in every other program, configure's tests
# included, its weak references would stay open
export QRX_EXTRA_LIBS="$EXTRA"
make "$@" || true
mapfile -t archives < <(find workdir/LinkTarget instdir/program -name '*.a' -type f | sort)
"$LO_TOOLS/mkrttitable.sh" "$T" "${archives[@]}"
export QRX_EXTRA_LIBS="$T $EXTRA"
rm -f instdir/program/soffice.bin
# first link: collect-aros names the weak symbols nothing defines; second link without them
if ! make Executable_soffice_bin > "$LO_WORK/link1.log" 2>&1; then
  LINKLOG="$LO_WORK/link1.log" "$LO_TOOLS/mkrttitable.sh" "$T" "${archives[@]}"
  make Executable_soffice_bin
fi
# no debug data, only the symbols the relocations need (as collect-aros does for its programs)
"$QRX_OPT/ec64-llvm-22.1.2/bin/llvm-objcopy" --strip-debug --strip-unneeded --remove-section=.llvm_addrsig \
  instdir/program/soffice.bin "$LO_WORK/soffice.bin"
echo "built: $LO_WORK/soffice.bin (from $LO_SRC/instdir/program/soffice.bin; package with package-appstore.sh)"
