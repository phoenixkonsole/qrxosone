# GTK 3 with the AROS backend: the backend's sources are ours (qrx/gdk-aros), copied into the
# tree here; patches/gtk+3.0 only hooks it into the build.
rm -rf "$S/gdk/aros"; cp -R "$GIMP_TOOLS/qrx/gdk-aros" "$S/gdk/aros"
meson_build -Dx11_backend=false -Dwayland_backend=false -Dbroadway_backend=false -Dquartz_backend=false \
  -Dwin32_backend=false -Daros_backend=true -Dxinerama=no -Dcloudproviders=false -Dprofiler=false \
  -Dprint_backends=file -Dcolord=no -Dgtk_doc=false -Dman=false -Dintrospection=false -Ddemos=false \
  -Dexamples=false -Dtests=false -Dinstalled_tests=false -Dbuiltin_immodules=yes
