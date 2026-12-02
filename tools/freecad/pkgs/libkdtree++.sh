# libkdtree++ 0.7.5: headers only (FreeCAD's Mesh workbench; Debian's archive leaves FreeCAD's copy out)
mkdir -p "$FC_STAGE/include"
rm -rf "$FC_STAGE/include/kdtree++"; cp -r "$S/kdtree++" "$FC_STAGE/include/"
