# libE57Format 3.4.0 (point clouds, FreeCAD's Points and Import workbenches), static, on Xerces-C
cmake_build -DE57_BUILD_TEST=OFF -DE57_BUILD_SHARED=OFF -DE57FORMAT_SANITIZE_ALL=OFF -DE57_ENABLE_DIAGNOSTIC_OUTPUT=OFF \
  -DE57_RELEASE_LTO=OFF -DXercesC_INCLUDE_DIR="$FC_STAGE/include" -DXercesC_LIBRARY="$FC_STAGE/lib/libxerces-c.a"
