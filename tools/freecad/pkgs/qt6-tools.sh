# only QtUiTools (QUiLoader: FreeCAD builds its task panels from .ui files at run time); the
# tools themselves (Designer, Linguist, Assistant) are not for the target
cmake_build -DQT_HOST_PATH="$FC_HOST/qt6" -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_FLAGS_RELEASE=-DNDEBUG \
  -DCMAKE_PREFIX_PATH="$FC_STAGE" -DQt6_DIR="$FC_STAGE/lib/cmake/Qt6" -DBUILD_SHARED_LIBS=OFF \
  -DQT_BUILD_EXAMPLES=OFF -DQT_BUILD_TESTS=OFF -DQT_BUILD_TOOLS_WHEN_CROSSCOMPILING=OFF -DQT_QMAKE_TARGET_MKSPEC=aros-clang \
  -DFEATURE_assistant=OFF -DFEATURE_designer=OFF -DFEATURE_linguist=OFF -DFEATURE_pixeltool=OFF \
  -DFEATURE_qdbus=OFF -DFEATURE_qtdiag=OFF -DFEATURE_qtplugininfo=OFF -DFEATURE_qdoc=OFF -DFEATURE_clang=OFF \
  -DFEATURE_qtattributionsscanner=OFF -DFEATURE_distancefieldgenerator=OFF -DFEATURE_qev=OFF -DFEATURE_uitools=ON
