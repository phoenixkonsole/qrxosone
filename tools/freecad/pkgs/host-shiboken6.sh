# shiboken6's generator for the build machine: reads Qt's headers with libclang (host package
# libclang-18-dev) and writes the C++ sources of PySide6's modules. Built against the host Qt
# (host-qt6); the cross build of pyside6 finds it through QFP_SHIBOKEN_HOST_PATH.
HS="$FC_WORK/src/host-pyside6"; rm -rf "$HS"; mkdir -p "$HS"
tar -xf "$QRX_REPO/upstream/freecad/pyside6_6.8.3.orig.tar.xz" -C "$HS" --strip-components=1
rm -rf "$B"
LLVM_INSTALL_DIR=/usr/lib/llvm-18 cmake -S "$HS/sources/shiboken6" -B "$B" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$FC_HOST/shiboken6" \
  -DCMAKE_PREFIX_PATH="$FC_HOST/qt6" -DSHIBOKEN_BUILD_TOOLS=ON -DSHIBOKEN_BUILD_LIBS=OFF \
  -DBUILD_TESTS=OFF -DPython_EXECUTABLE="$(command -v python3)"
ninja -C "$B" && ninja -C "$B" install
