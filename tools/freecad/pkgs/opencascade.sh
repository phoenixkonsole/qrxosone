# Open CASCADE Technology 7.8.1, static: the modelling, data exchange (STEP, IGES, STL, glTF, OBJ)
# and application framework (OCAF/XCAF) FreeCAD needs. Visualization only for its non-GL parts
# (TKService/TKV3d for XCAF's colours and fonts); no TKOpenGl, no Draw, no Tcl/Tk.
# (OCCT installs a flags file named after the build type: Release, with our flags from the toolchain file)
cmake_build -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS_RELEASE=-DNDEBUG -DCMAKE_CXX_FLAGS_RELEASE=-DNDEBUG -DBUILD_LIBRARY_TYPE=Static -DBUILD_MODULE_Draw=OFF -DBUILD_MODULE_Visualization=ON \
  -DBUILD_MODULE_ApplicationFramework=ON -DBUILD_MODULE_DataExchange=ON -DBUILD_MODULE_ModelingAlgorithms=ON \
  -DBUILD_MODULE_ModelingData=ON -DBUILD_MODULE_FoundationClasses=ON -DBUILD_MODULE_DETools=OFF \
  -DBUILD_DOC_Overview=OFF -DBUILD_SAMPLES_QT=OFF -DBUILD_Inspector=OFF -DBUILD_ADDITIONAL_TOOLKITS="" \
  -DUSE_TK=OFF -DUSE_TCL=OFF -DUSE_FREETYPE=ON -DUSE_OPENGL=OFF -DUSE_GLES2=OFF -DUSE_D3D=OFF -DUSE_VTK=OFF \
  -DUSE_TBB=OFF -DUSE_FREEIMAGE=OFF -DUSE_FFMPEG=OFF -DUSE_OPENVR=OFF -DUSE_RAPIDJSON=OFF -DUSE_DRACO=OFF \
  -DUSE_XLIB=OFF -DUSE_MMGR_TYPE=NATIVE -DBUILD_RELEASE_DISABLE_EXCEPTIONS=ON -DBUILD_ENABLE_FPE_SIGNAL_HANDLER=OFF \
  -DBUILD_USE_PCH=OFF -DINSTALL_DIR_LAYOUT=Unix -DINSTALL_DIR_INCLUDE=include/opencascade \
  -D3RDPARTY_FREETYPE_DIR="$FC_STAGE" -D3RDPARTY_FREETYPE_INCLUDE_DIR_freetype2="$FC_STAGE/include/freetype2" \
  -D3RDPARTY_FREETYPE_INCLUDE_DIR_ft2build="$FC_STAGE/include/freetype2" \
  -D3RDPARTY_FREETYPE_LIBRARY="$FC_STAGE/lib/libfreetype.a"
# OCCT 7.8's installed CMake package leaves ${OCCT_INSTALL_BIN_LETTER} unexpanded in the library paths
# (Netgen and VTK-free users of find_package(OpenCASCADE) fail on it)
sed -i 's|\${OCCT_INSTALL_BIN_LETTER}||g' "$FC_STAGE"/lib/cmake/opencascade/*.cmake
