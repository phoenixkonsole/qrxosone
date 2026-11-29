# Paths of the FreeCAD build for QRX OS One 64 (m68k64-unknown-aros). Sourced by build.sh,
# package-appstore.sh and the per-package scripts. Every path can be set from outside.
#
# The compiler wrappers, POSIX additions and base libraries are the GIMP port's (tools/gimp): this
# file points them at FreeCAD's own staging root, so nothing is duplicated and GIMP's build stays as
# it is.
FC_TOOLS="${FC_TOOLS:-$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)}"
QRX_REPO="${QRX_REPO:-$(cd "$FC_TOOLS/../.." && pwd)}"
QRX_OPT="${QRX_OPT:-/opt/qrx-os-one}"
FC_WORK="${FC_WORK:-$QRX_OPT/freecad-work}"          # unpacked sources, build trees, host tools
FC_DESTDIR="${FC_DESTDIR:-$QRX_OPT/freecad-root}"    # staging root: $FC_DESTDIR$FC_PREFIX
# The app's name and App Store id: one place. PawCAD (c) 2026 by Pascal Papara, based on FreeCAD
# (branding.xml, Start,
# NOTICE and the archive take them from here: package-appstore.sh fills in @APP_ID@ and @APP_NAME@)
FC_APP_ID="${FC_APP_ID:-pawcad}"
FC_APP_NAME="${FC_APP_NAME:-PawCAD}"
FC_PREFIX="${FC_PREFIX:-/APPS/$FC_APP_ID}"            # the prefix on QRX OS One 64 (APPS:<id>)
FC_HOST="${FC_HOST:-$FC_WORK/host}"                  # programs for the build machine (Qt's moc, rcc, uic; Python)
FC_VERSION=1.1.3

# Performance: the 68100EC64's FPU for float and double (-mhard-float, sqrt inline), -O3 with
# inlining, no frame pointers, no stack protector, no semantic interposition. OCCT is double
# arithmetic through and through; with soft float every operation is a call of 50-200 instructions.
# (Frames over 32 KB are fine: the m68k64 backend reaches far frame objects through LEA64far since
# 2026-11-27, tools/armithlon/ec64-llvm/README.md; the -Wframe-larger-than guard of the VLC port is
# not needed with this compiler.)
FC_OPT_CFLAGS="${FC_OPT_CFLAGS:--O3 -fomit-frame-pointer -fno-stack-protector -fno-semantic-interposition -fno-math-errno -ffp-contract=fast}"

# our header fixes (qrx/include: limits.h with the right SSIZE_MAX) come after the GIMP port's
# (the wrapper's -isystem) and before the SDK
FC_OPT_CFLAGS="$FC_OPT_CFLAGS -isystem $FC_TOOLS/qrx/include -I$FC_TOOLS/qrx/include-c++"
# FreeType (built as in the GIMP port) needs bzip2 and libpng, Python's built-in _lzma liblzma;
# CMake's FindFreetype and FindPython do not say so,
# and the wrapper puts these after everything else on every program's link line (static libraries:
# only what is still missing is taken)
export QRX_EXTRA_LIBS="${QRX_EXTRA_LIBS:--lfreetype -lpng16 -lbz2 -llzma -lexpat -lz -lintl}"
# the GIMP port's wrappers read these
export GIMP_TOOLS="$QRX_REPO/tools/gimp"
export GIMP_WORK="$FC_WORK" GIMP_DESTDIR="$FC_DESTDIR" GIMP_PREFIX="$FC_PREFIX" GIMP_OPT_CFLAGS="$FC_OPT_CFLAGS"
. "$GIMP_TOOLS/env.sh"
FC_STAGE="$GIMP_STAGE"
export FC_APP_ID FC_APP_NAME FC_TOOLS FC_WORK FC_DESTDIR FC_PREFIX FC_STAGE FC_HOST FC_OPT_CFLAGS FC_VERSION
