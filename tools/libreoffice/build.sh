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
T="$LO_WORK/qrxlortti.a"
[ -f "$T" ] && export QRX_EXTRA_LIBS="$T"
make "$@"
mapfile -t archives < <(find workdir/LinkTarget -name '*.a' -type f | sort)
"$LO_TOOLS/mkrttitable.sh" "$T" "${archives[@]}"
export QRX_EXTRA_LIBS="$T"
rm -f "$(find workdir/LinkTarget/Executable -name 'soffice_bin*' -type f | head -1)" 2>/dev/null || true
make Executable_soffice_bin
echo "built: $LO_SRC/instdir/program/soffice.bin (package with package-appstore.sh)"
