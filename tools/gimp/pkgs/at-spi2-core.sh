# only ATK (GTK 3 needs it); no D-Bus accessibility bridge on AROS
meson_build -Datk_only=true -Dintrospection=disabled -Ddocs=false -Dx11=disabled -Duse_systemd=false
