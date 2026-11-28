# librsvg 2.40, the last version in C: SVG for GIMP (icons, import); no tools, no gdk-pixbuf loader module
auto_build --disable-introspection --disable-vala --disable-gtk-doc --disable-tools --disable-pixbuf-loader \
  --disable-Bsymbolic PKG_CONFIG="$CROSS_PKG_CONFIG"
