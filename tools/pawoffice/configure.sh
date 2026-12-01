#!/usr/bin/env bash
# Configures the patched LibreOffice tree ($LO_SRC, from prepare.sh) for QRX OS One 64 with the
# options in autogen.input.aros64. LibreOffice cross-builds in one tree: the build tools for the
# build machine (x86-64 Linux, host gcc) come first, then the program for m68k64-unknown-aros.
#   configure.sh [extra configure options]
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
[ -d "$LO_SRC" ] || { echo "no $LO_SRC: run prepare.sh first"; exit 1; }
[ -f "$LO_STAGE/lib/pkgconfig/cairo.pc" ] || { echo "no cairo in $LO_STAGE: run build-deps.sh first"; exit 1; }
mapfile -t opts < <(grep -v '^[[:space:]]*#' "$LO_TOOLS/autogen.input.aros64" | grep -v '^[[:space:]]*$')
export PATH="$GIMP_TOOLS/cross:$QRX_OPT/linux-x86_64/tools:$PATH"
export CC="$GIMP_TOOLS/cross/m68k64-aros-cc" CXX="$GIMP_TOOLS/cross/m68k64-aros-c++"
export AR="$GIMP_TOOLS/cross/m68k64-aros-ar" RANLIB="$GIMP_TOOLS/cross/m68k64-aros-ranlib"
export NM="$GIMP_TOOLS/cross/m68k64-aros-nm" OBJCOPY="$GIMP_TOOLS/cross/m68k64-aros-objcopy"
export STRIP="$GIMP_TOOLS/cross/m68k64-aros-strip"
# the prefix's .pc files with absolute paths, for pkg-config.sh
rm -rf "$LO_WORK/pkgconfig"; mkdir -p "$LO_WORK/pkgconfig"
for pc in "$LO_STAGE"/lib/pkgconfig/*.pc "$LO_STAGE"/share/pkgconfig/*.pc; do
  [ -f "$pc" ] && sed "s|$GIMP_PREFIX|$LO_STAGE|g" "$pc" > "$LO_WORK/pkgconfig/$(basename "$pc")"
done
export PKG_CONFIG="$LO_TOOLS/pkg-config.sh"
export CC_FOR_BUILD=gcc CXX_FOR_BUILD=g++
cd "$LO_SRC"
# PawOffice's own logo, About picture and splash (branding/)
./autogen.sh "${opts[@]}" --with-branding="$LO_TOOLS/branding" --with-external-tar="$LO_TARBALLS" --with-parallelism="$(nproc)" "$@"
