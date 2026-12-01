# Paths of the PawOffice build for QRX OS One 64 (m68k64-unknown-aros): LibreOffice 26.8.3.1 under its own
# name (see README.md, "Name"). Sourced by the scripts here. Every path can be set from outside.
#
# The C/C++ cross wrappers and the libraries LibreOffice shares with GIMP (zlib, libpng, libjpeg,
# libtiff, libwebp, lcms2, expat, freetype, harfbuzz, fontconfig, pixman, cairo, glib, the POSIX
# layer qrx-posix, iconv, intl) come from the GIMP port (tools/gimp). They are not copied here:
# build-deps.sh builds them with tools/gimp/build.sh into LibreOffice's own prefix.
LO_TOOLS="${LO_TOOLS:-$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)}"
QRX_REPO="${QRX_REPO:-$(cd "$LO_TOOLS/../.." && pwd)}"
QRX_OPT="${QRX_OPT:-/opt/qrx-os-one}"                          # prebuilt-toolchains unpacked here
GIMP_TOOLS="${GIMP_TOOLS:-$QRX_REPO/tools/gimp}"                # cross wrappers, shared libraries
LO_VERSION=26.8.3.1
PO_PRODUCT="${PO_PRODUCT:-PawOffice}"                          # the name users see
PO_NAME="${PO_NAME:-pawoffice}"                                # APPS:pawoffice, the archive's name
LO_WORK="${LO_WORK:-$QRX_OPT/lo}"                              # unpacked source, build tree
LO_SRC="${LO_SRC:-$LO_WORK/libreoffice-$LO_VERSION}"
LO_TARBALLS="${LO_TARBALLS:-$LO_WORK/tarballs}"                # LibreOffice's external archives
# the libraries shared with GIMP: built by tools/gimp/build.sh with these settings
export QRX_CXXRT="${QRX_CXXRT:-$QRX_OPT/cxxrt-loc}"              # libc++ with localization
export GIMP_WORK="${LO_DEPS_WORK:-$QRX_OPT/lo-deps-work}"
export GIMP_DESTDIR="${LO_DESTDIR:-$QRX_OPT/lo-root}"
export GIMP_PREFIX="${LO_PREFIX:-/APPS/$PO_NAME}"               # APPS:pawoffice on QRX OS One 64
export GIMP_OPT_CFLAGS="${LO_OPT_CFLAGS:--O2}"
LO_STAGE="$GIMP_DESTDIR$GIMP_PREFIX"
export LO_TOOLS QRX_REPO QRX_OPT GIMP_TOOLS LO_VERSION PO_PRODUCT PO_NAME LO_WORK LO_SRC LO_TARBALLS LO_STAGE
