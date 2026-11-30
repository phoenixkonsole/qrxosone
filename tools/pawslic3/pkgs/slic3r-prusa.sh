# PrusaSlicer 2.9.7 as PawSlic3, with its GUI: wxWidgets 3.3 on Qt 6 (wxQt), the 3D scene and the
# G-code preview on the board's GL door (OpenGL 2.1, PrusaSlicer's GLSL 1.10 shaders), slicing on all
# cores (oneTBB). Static, -O3 with the FPU; STEP import through PawCAD's Open CASCADE. The name and
# the app key come from env.sh (PS_APP_NAME): version.inc gets them here, so the configuration
# directory is SYS:Home/.config/<name> and the window titles say PawSlic3. Every C++ file gets
# qrx/include/qrx_random_device.hpp first: std::random_device, which AROS 64's libc++ lacks.
# Linked as the LibreOffice port links soffice.bin: COMDAT groups and the .gcc_except_table.*
# sections merged (--force-group-allocation, tools/libreoffice/merge-except.ld), so AROS's LoadSeg
# loads 8 segments instead of 42,505.
sed -i "s|^set(SLIC3R_APP_NAME .*|set(SLIC3R_APP_NAME \"$PS_APP_NAME\")|; s|^set(SLIC3R_APP_KEY .*|set(SLIC3R_APP_KEY \"$PS_APP_NAME\")|; s|^set(SLIC3R_BUILD_ID .*|set(SLIC3R_BUILD_ID \"$PS_APP_NAME-\${SLIC3R_VERSION}+QRX64\")|" "$S/version.inc"
# OCCT 7.8.1 writes its imported targets with an escaped, never expanded ${OCCT_INSTALL_BIN_LETTER}
# (lib\${...}/libTKernel.a); PawCAD does not read them, we do: the letter is empty in this layout
sed -i 's|lib\\${OCCT_INSTALL_BIN_LETTER}/|lib/|g' "$PS_STAGE"/lib/cmake/opencascade/*Targets-*.cmake
cmake_build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS_RELEASE=-DNDEBUG -DCMAKE_CXX_FLAGS_RELEASE=-DNDEBUG \
  -DCMAKE_CXX_FLAGS="$FC_OPT_CFLAGS -include $PS_TOOLS/qrx/include/qrx_random_device.hpp" \
  -DCMAKE_EXE_LINKER_FLAGS="-Wl,--force-group-allocation -Wl,-T,$QRX_REPO/tools/libreoffice/merge-except.ld" \
  -DSLIC3R_STATIC=OFF -DSLIC3R_GUI=ON -DSLIC3R_PCH=OFF -DSLIC3R_BUILD_TESTS=OFF -DSLIC3R_BUILD_SANDBOXES=OFF \
  -DSLIC3R_FHS=OFF -DSLIC3R_ENABLE_FORMAT_STEP=ON -DSLIC3R_DESKTOP_INTEGRATION=OFF -DSLIC3R_ASAN=OFF \
  -DQT_HOST_PATH="$FC_HOST/qt6" -DQt6_DIR="$PS_STAGE/lib/cmake/Qt6" -DCMAKE_PREFIX_PATH="$PS_STAGE" \
  -DwxWidgets_CONFIG_EXECUTABLE="$PS_STAGE/bin/wx-config" -DwxWidgets_CONFIG_OPTIONS="--prefix=$PS_STAGE;--static=yes" \
  -DBoost_USE_STATIC_LIBS=ON -DBoost_NO_BOOST_CMAKE=OFF -DGLEW_USE_STATIC_LIBS=ON -DTBB_STATIC=ON \
  -DOPENVDB_USE_STATIC_LIBS=ON -DUSE_BLOSC=OFF -DOPENVDB_FIND_MODULE_PATH="$PS_STAGE/lib/cmake/OpenVDB" \
  -DOpenGL_GL_PREFERENCE=LEGACY -DOPENGL_INCLUDE_DIR="$PS_STAGE/include" -DOPENGL_gl_LIBRARY="$PS_STAGE/lib/libGL.a" \
  -DOPENGL_glu_LIBRARY="$PS_STAGE/lib/libGLU.a" -DGLEW_INCLUDE_DIR="$PS_STAGE/include" -DGLEW_LIBRARY="$PS_STAGE/lib/libGLEW.a" \
  -DPNG_PNG_INCLUDE_DIR="$PS_STAGE/include" -DPNG_LIBRARY="$PS_STAGE/lib/libpng16.a" \
  -DJPEG_INCLUDE_DIR="$PS_STAGE/include" -DJPEG_LIBRARY="$PS_STAGE/lib/libjpeg.a" -DZLIB_ROOT="$PS_STAGE" \
  -DEXPAT_INCLUDE_DIR="$PS_STAGE/include" -DEXPAT_LIBRARY="$PS_STAGE/lib/libexpat.a" \
  -DCURL_INCLUDE_DIR="$PS_STAGE/include" -DCURL_LIBRARY="$PS_STAGE/lib/libcurl.a" \
  -DOpenCASCADE_DIR="$PS_STAGE/lib/cmake/opencascade" -DCGAL_DIR="$PS_STAGE/lib/cmake/CGAL" \
  -DGMP_INCLUDE_DIR="$PS_STAGE/include" -DGMP_LIBRARIES="$PS_STAGE/lib/libgmp.a" \
  -DMPFR_INCLUDE_DIR="$PS_STAGE/include" -DMPFR_LIBRARIES="$PS_STAGE/lib/libmpfr.a" \
  -DIconv_INCLUDE_DIR="$GIMP_TOOLS/qrx/include" -DIconv_LIBRARY="$PS_STAGE/lib/libiconv.a" -DIconv_IS_BUILT_IN=OFF
