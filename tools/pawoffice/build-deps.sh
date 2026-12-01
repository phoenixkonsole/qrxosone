#!/usr/bin/env bash
# Builds the libraries LibreOffice shares with the GIMP port for QRX OS One 64, with GIMP's own
# recipes (tools/gimp/build.sh, its patches and archives in upstream/gimp), into LibreOffice's
# prefix ($LO_STAGE = $LO_DESTDIR/APPS/libreoffice). Nothing of it is copied into this port.
#
# Needs: prebuilt-toolchains unpacked in $QRX_OPT, libc++ with localization in $QRX_CXXRT
# (tools/armithlon/ec64-llvm/build-runtimes-loc.sh) and libqrxaroscompat from
# tools/armithlon/rust/compat/build-compat.sh (qrx_spawn, pipes, poll).
#   build-deps.sh [-f] [PKG...]
set -Eeuo pipefail
. "$(dirname "$0")/env.sh"
[ -x "$GIMP_TOOLS/build.sh" ] || { echo "no $GIMP_TOOLS/build.sh: set GIMP_TOOLS to the GIMP port (tools/gimp)"; exit 1; }
PKGS=(zlib bzip2 xz-utils libpng1.6 libjpeg-turbo tiff lcms2 libwebp expat freetype pcre2 libffi
      qrx-iconv qrx-intl qrx-posix glib2.0 libxml2 harfbuzz fontconfig pixman cairo)
args=(); [ "${1:-}" = -f ] && { args=(-f); shift; }
[ $# -gt 0 ] && PKGS=("$@")
# GIMP's env.sh takes the archives from its repository's upstream/gimp
export QRX_REPO="$(cd "$GIMP_TOOLS/../.." && pwd)"
exec "$GIMP_TOOLS/build.sh" "${args[@]}" "${PKGS[@]}"
