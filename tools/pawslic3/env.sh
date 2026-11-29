# Paths of the PawSlic3 build for QRX OS One 64 (m68k64-unknown-aros). Sourced by build.sh,
# package-appstore.sh and the per-package scripts. Every path can be set from outside.
#
# PawSlic3 stands on the PawCAD port (tools/freecad), which stands on the GIMP port (tools/gimp):
# compiler wrappers, POSIX additions, base libraries, OpenGL door, Qt 6 with its AROS platform
# plugin, Eigen and Open CASCADE come from there unchanged. This file only points them at
# PawSlic3's own staging root and app id.
PS_TOOLS="${PS_TOOLS:-$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)}"
QRX_REPO="${QRX_REPO:-$(cd "$PS_TOOLS/../.." && pwd)}"
QRX_OPT="${QRX_OPT:-/opt/qrx-os-one}"
# The app's name and App Store id: one place. PawSlic3 (c) 2026 by Pascal Papara, based on PrusaSlicer
PS_APP_ID="${PS_APP_ID:-pawslic3}"
PS_APP_NAME="${PS_APP_NAME:-PawSlic3}"
PS_VERSION=2.9.7
export FC_WORK="${PS_WORK:-$QRX_OPT/pawslic3-work}"
export FC_DESTDIR="${PS_DESTDIR:-$QRX_OPT/pawslic3-root}"
export FC_APP_ID="$PS_APP_ID" FC_APP_NAME="$PS_APP_NAME"
export FC_PREFIX="/APPS/$PS_APP_ID"
export FC_TOOLS="$QRX_REPO/tools/freecad"
. "$FC_TOOLS/env.sh"
PS_WORK="$FC_WORK"; PS_DESTDIR="$FC_DESTDIR"; PS_PREFIX="$FC_PREFIX"; PS_STAGE="$FC_STAGE"
# our header fixes (qrx/include) before PawCAD's and the GIMP port's
FC_OPT_CFLAGS="$FC_OPT_CFLAGS -isystem $PS_TOOLS/qrx/include"
GIMP_OPT_CFLAGS="$FC_OPT_CFLAGS"
export PS_TOOLS PS_APP_ID PS_APP_NAME PS_VERSION PS_WORK PS_DESTDIR PS_PREFIX PS_STAGE FC_OPT_CFLAGS GIMP_OPT_CFLAGS
