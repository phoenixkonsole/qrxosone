# Qt 6.8.3 for the build machine: moc, rcc, uic and the other host tools the cross build of Qt and
# FreeCAD runs (QT_HOST_PATH), and qttools' host part. Only tools: no OpenGL, no D-Bus, no X11.
QB="$FC_WORK/src/host-qtbase"; rm -rf "$QB"; mkdir -p "$QB"
tar -xf "$QRX_REPO/upstream/freecad/qt6-base_6.8.3+dfsg.orig.tar.xz" -C "$QB" --strip-components=1
cmake -S "$QB" -B "$B/qtbase" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$FC_HOST/qt6" \
  -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF -DFEATURE_xcb=OFF -DINPUT_opengl=no -DFEATURE_dbus=OFF \
  -DFEATURE_sql=OFF -DFEATURE_printsupport=OFF -DFEATURE_glib=OFF -DFEATURE_icu=OFF -DFEATURE_vulkan=OFF \
  -DINPUT_openssl=no -DFEATURE_wayland=OFF
ninja -C "$B/qtbase" && ninja -C "$B/qtbase" install
QT="$FC_WORK/src/host-qttools"; rm -rf "$QT"; mkdir -p "$QT"
tar -xf "$QRX_REPO/upstream/freecad/qt6-tools_6.8.3.orig.tar.xz" -C "$QT" --strip-components=1
"$FC_HOST/qt6/bin/qt-configure-module" "$QT" -- -B "$B/qttools" -DFEATURE_assistant=OFF -DFEATURE_designer=OFF \
  -DFEATURE_linguist=ON -DFEATURE_pixeltool=OFF -DFEATURE_qdbus=OFF -DFEATURE_qtdiag=OFF -DFEATURE_qtplugininfo=OFF \
  -DFEATURE_clang=OFF -DFEATURE_qdoc=OFF -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF 2>/dev/null || \
  cmake -S "$QT" -B "$B/qttools" -G Ninja -DCMAKE_PREFIX_PATH="$FC_HOST/qt6" -DCMAKE_INSTALL_PREFIX="$FC_HOST/qt6" \
    -DFEATURE_assistant=OFF -DFEATURE_designer=OFF -DFEATURE_linguist=ON -DFEATURE_pixeltool=OFF -DFEATURE_qdbus=OFF \
    -DFEATURE_qtdiag=OFF -DFEATURE_qtplugininfo=OFF -DFEATURE_clang=OFF -DFEATURE_qdoc=OFF -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF
ninja -C "$B/qttools" && ninja -C "$B/qttools" install
