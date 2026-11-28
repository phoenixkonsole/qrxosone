# the archive carries a generated config.h that would shadow configure's: take it out of the way
rm -f "$S/config.h"
auto_build --with-glib --disable-introspection --disable-gegl --disable-i18n --disable-openmp PKG_CONFIG="$CROSS_PKG_CONFIG"
