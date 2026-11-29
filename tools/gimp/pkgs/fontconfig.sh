# fonts: the app's own share/fonts only. Not /FONTS: without a FONTS: assign AROS's Unix paths make
# it the boot volume's root, and fontconfig scanned the whole system. Cache in T:
meson_build -Ddoc=disabled -Dnls=disabled -Dtests=disabled -Dtools=disabled -Dcache-build=disabled -Dxml-backend=expat \
  -Ddefault-fonts-dirs="$GIMP_PREFIX/share/fonts" -Dadditional-fonts-dirs=no \
  -Dcache-dir="/T/fontconfig" -Dtemplate-dir="$GIMP_PREFIX/share/fontconfig/conf.avail" \
  -Dbaseconfig-dir="$GIMP_PREFIX/etc/fonts"
