# fonts: the app's own share/fonts plus the system's FONTS: (Unix path /FONTS); cache in the user's dir
meson_build -Ddoc=disabled -Dnls=disabled -Dtests=disabled -Dtools=disabled -Dcache-build=disabled -Dxml-backend=expat \
  -Ddefault-fonts-dirs="$GIMP_PREFIX/share/fonts" -Dadditional-fonts-dirs="/FONTS" \
  -Dcache-dir="/T/fontconfig" -Dtemplate-dir="$GIMP_PREFIX/share/fontconfig/conf.avail" \
  -Dbaseconfig-dir="$GIMP_PREFIX/etc/fonts"
