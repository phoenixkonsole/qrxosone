# no GL for GTK on AROS 64: epoxy only so GTK links; its loaders find no library at run time
meson_build -Ddocs=false -Dglx=no -Degl=no -Dx11=false -Dtests=false
