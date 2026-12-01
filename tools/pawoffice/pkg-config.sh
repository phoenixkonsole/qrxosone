#!/usr/bin/env bash
# pkg-config for the m68k64 build of LibreOffice: the shared libraries of the prefix ($LO_STAGE,
# built by build-deps.sh) plus LibreOffice's own internal libraries, which its makefiles pass in
# PKG_CONFIG_PATH (e.g. graphite for harfbuzz). The GIMP port's wrapper only sees its prefix (with
# a sysroot); here the prefix's .pc files are copied once with absolute paths (configure.sh), so
# both kinds work side by side. Static, as everything on AROS.
. "$(dirname "$0")/env.sh"
export PKG_CONFIG_LIBDIR="$LO_WORK/pkgconfig"
unset PKG_CONFIG_SYSROOT_DIR
exec pkg-config --static "$@"
