# PyCXX (the C++ wrapper FreeCAD's modules are written with): headers and its few sources, which
# FreeCAD compiles into its Base library itself (FREECAD_USE_EXTERNAL_PYCXX, PYCXX_INCLUDE_DIR)
mkdir -p "$FC_STAGE/include/pycxx" "$FC_STAGE/share/pycxx"
cp -r "$S/CXX" "$FC_STAGE/include/pycxx/"
cp -r "$S/Src" "$FC_STAGE/share/pycxx/"
