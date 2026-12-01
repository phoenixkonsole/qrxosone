# pivy 0.6.10: Coin3D for Python (SWIG), which Draft, BIM and FEM use in the GUI. Only pivy.coin (no
# SoQt: FreeCAD has its own viewer). Static like everything here: pivy._coin becomes a built-in module
# of the program (qrx/staticpy/mkinittab.py), its Python files go to Ext/pivy (package-appstore.sh).
# install_helpers.py writes the "swigified" Coin headers into the source tree (as upstream does).
rm -rf "$B"
cmake -S "$S" -B "$B" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$CMAKE_TC" -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS_RELEASE=-DNDEBUG -DCMAKE_INSTALL_PREFIX="$FC_PREFIX" \
  -DCMAKE_PREFIX_PATH="$FC_STAGE" -DCoin_DIR="$(dirname "$(find "$FC_STAGE" -name 'coin-config.cmake' -o -name 'CoinConfig.cmake' | head -1)")" \
  -DCMAKE_DISABLE_FIND_PACKAGE_SoQt=ON -DDISABLE_SWIG_WARNINGS=ON \
  -DPython_EXECUTABLE="$(command -v python3)" -DPython_INCLUDE_DIR="$FC_STAGE/include/python3.13" \
  -DPython_LIBRARY="$FC_STAGE/lib/libpython3.13.a" -DPIVY_Python_SITEARCH="$FC_PREFIX/lib/python3.13/site-packages"
ninja -C "$B"
DESTDIR="$FC_DESTDIR" ninja -C "$B" install
# the module's archive (CMake makes the SWIG module a static library here) next to its package
a=$(find "$B" -name '*_coin*.a' | head -1)
install -m644 "$a" "$FC_STAGE/lib/python3.13/site-packages/pivy/_coin.cpython-313.a"
rm -f "$FC_STAGE/lib/python3.13/site-packages/pivy/_coin.a"
