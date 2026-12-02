# PyCXX (the C++ wrapper FreeCAD's modules are written with): headers and its few sources, which
# FreeCAD compiles into its Base library itself (PYCXX_INCLUDE_DIRS, PYCXX_SOURCE_DIR). The sources
# include each other as "Src/Python3/...", so Src sits next to CXX.
mkdir -p "$FC_STAGE/include/pycxx"
rm -rf "$FC_STAGE/include/pycxx/CXX" "$FC_STAGE/include/pycxx/Src"
cp -r "$S/CXX" "$S/Src" "$FC_STAGE/include/pycxx/"
