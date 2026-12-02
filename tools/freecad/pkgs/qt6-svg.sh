# QtSvg and QtSvgWidgets (FreeCAD's icons and TechDraw), against the static Qt in the staging root
cmake_build -DQT_HOST_PATH="$FC_HOST/qt6" -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE=-DNDEBUG \
  -DCMAKE_PREFIX_PATH="$FC_STAGE" -DQt6_DIR="$FC_STAGE/lib/cmake/Qt6" -DBUILD_SHARED_LIBS=OFF \
  -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF -DQT_QMAKE_TARGET_MKSPEC=aros-clang
