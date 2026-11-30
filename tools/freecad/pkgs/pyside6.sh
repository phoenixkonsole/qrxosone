# PySide6 6.8.3 (Qt for Python): libshiboken6 and the modules FreeCAD's Python workbenches use
# (QtCore, QtGui, QtWidgets, QtSvg, QtSvgWidgets, QtUiTools, QtPrintSupport, QtOpenGL,
# QtXml, QtConcurrent). Cross build with the host generator of host-shiboken6.
# Static like everything here: the modules become built-in modules of the PawCAD program
# (qrx/staticpy/mkinittab.py names them PySide6.QtCore, ..., shiboken6.Shiboken).
PYCFG=(-DPython_EXECUTABLE="$(command -v python3)" -DQFP_PYTHON_HOST_PATH="$(command -v python3)" -DPython_INCLUDE_DIR="$FC_STAGE/include/python3.13"
       -DPython_LIBRARY="$FC_STAGE/lib/libpython3.13.a" -DPython_SOABI=cpython-313
       -DPYTHON_EXTENSION_SUFFIX=.cpython-313 -DFORCE_LIMITED_API=no)
COMMON=(-G Ninja -DCMAKE_TOOLCHAIN_FILE="$CMAKE_TC" -DCMAKE_BUILD_TYPE=Release
        -DCMAKE_CXX_FLAGS_RELEASE=-DNDEBUG -DCMAKE_C_FLAGS_RELEASE=-DNDEBUG
        -DCMAKE_INSTALL_PREFIX="$FC_PREFIX" -DCMAKE_INSTALL_LIBDIR=lib
        -DQT_HOST_PATH="$FC_HOST/qt6" -DCMAKE_PREFIX_PATH="$FC_STAGE" -DQt6_DIR="$FC_STAGE/lib/cmake/Qt6"
        -DQFP_SHIBOKEN_HOST_PATH="$FC_HOST/shiboken6" -DQFP_NO_STRIP=ON -DBUILD_TESTS=OFF -DNUMPY_INCLUDE_DIR=)
rm -rf "$B"
cmake -S "$S/sources/shiboken6" -B "$B/shiboken6" "${COMMON[@]}" "${PYCFG[@]}" \
  -DSHIBOKEN_BUILD_TOOLS=OFF -DSHIBOKEN_BUILD_LIBS=ON
ninja -C "$B/shiboken6"; DESTDIR="$FC_DESTDIR" ninja -C "$B/shiboken6" install
cmake -S "$S/sources/pyside6" -B "$B/pyside6" "${COMMON[@]}" "${PYCFG[@]}" \
  -DShiboken6_DIR="$FC_STAGE/lib/cmake/Shiboken6" \
  "-DMODULES=Core;Gui;Widgets;Svg;SvgWidgets;UiTools;PrintSupport;OpenGL;OpenGLWidgets;Xml;Concurrent" \
  -DFORCE_LIMITED_API=no
ninja -C "$B/pyside6"; DESTDIR="$FC_DESTDIR" ninja -C "$B/pyside6" install
# QtUiTools' custom widget plugin (static here; QUiLoader finds it through Q_IMPORT_PLUGIN)
install -m644 "$B/pyside6/plugins/uitools/libuiplugin.a" "$FC_STAGE/lib/libpyside6uiplugin.a"
