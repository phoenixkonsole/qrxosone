# pybind11 2.13.6: headers and CMake config only (CAM's area and PathSimulator modules use it)
rm -rf "$B"
cmake -S "$S" -B "$B" -G Ninja -DCMAKE_INSTALL_PREFIX="$FC_PREFIX" -DPYBIND11_TEST=OFF -DPYBIND11_NOPYTHON=ON
DESTDIR="$FC_DESTDIR" ninja -C "$B" install
