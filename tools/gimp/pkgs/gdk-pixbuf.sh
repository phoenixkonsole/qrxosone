# all loaders built in (no modules on AROS)
meson_build -Dpng=enabled -Dtiff=enabled -Djpeg=enabled -Dgif=enabled -Dglycin=disabled -Dothers=enabled \
  -Dbuiltin_loaders=all -Dgtk_doc=false -Ddocumentation=false -Dintrospection=disabled -Dman=false -Drelocatable=false \
  -Dtests=false -Dinstalled_tests=false -Dgio_sniffing=false -Dthumbnailer=disabled
